#include "providers/WindowsHidTransport.h"

#ifdef Q_OS_WIN

#include <QSet>

#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <hidclass.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

namespace bw {

namespace {

bool hidDebugEnabled() {
    const QByteArray v = qgetenv("BW_DEBUG");
    return !v.isEmpty() && v != "0";
}

QByteArray hexPreview(std::span<const uint8_t> data, size_t maxBytes = 24) {
    QByteArray out;
    const size_t n = std::min(data.size(), maxBytes);
    out.reserve(static_cast<qsizetype>(n * 3 + 4));
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) {
            out.append(' ');
        }
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%02x", data[i]);
        out.append(buf);
    }
    if (data.size() > maxBytes) {
        out.append(" ...");
    }
    return out;
}

int winErrorToErrno(DWORD err) {
    switch (err) {
    case ERROR_SUCCESS:
        return 0;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        return EACCES;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_DEVICE_NOT_CONNECTED:
    case ERROR_DEV_NOT_EXIST:
    case ERROR_GEN_FAILURE:
    case ERROR_NO_SUCH_DEVICE:
    case ERROR_BAD_COMMAND:
        return ENODEV;
    case ERROR_INVALID_HANDLE:
        return EBADF;
    case ERROR_INVALID_PARAMETER:
    case ERROR_INVALID_USER_BUFFER:
    case ERROR_INSUFFICIENT_BUFFER:
        return EINVAL;
    case ERROR_IO_DEVICE:
    case ERROR_CRC:
    case ERROR_OPERATION_ABORTED:
    default:
        return EIO;
    }
}

void collectReportIds(PHIDP_PREPARSED_DATA preparsed,
                      HIDP_REPORT_TYPE reportType,
                      USHORT numButtonCaps,
                      USHORT numValueCaps,
                      QSet<uint8_t> &reportIds,
                      QSet<uint16_t> &usagePages) {
    if (numButtonCaps > 0) {
        USHORT len = numButtonCaps;
        std::vector<HIDP_BUTTON_CAPS> btnCaps(len);
        if (HidP_GetButtonCaps(reportType, btnCaps.data(), &len, preparsed) == HIDP_STATUS_SUCCESS) {
            for (USHORT i = 0; i < len; ++i) {
                if (btnCaps[i].ReportID != 0) {
                    reportIds.insert(static_cast<uint8_t>(btnCaps[i].ReportID));
                }
                if (btnCaps[i].UsagePage != 0) {
                    usagePages.insert(static_cast<uint16_t>(btnCaps[i].UsagePage));
                }
            }
        }
    }
    if (numValueCaps > 0) {
        USHORT len = numValueCaps;
        std::vector<HIDP_VALUE_CAPS> valCaps(len);
        if (HidP_GetValueCaps(reportType, valCaps.data(), &len, preparsed) == HIDP_STATUS_SUCCESS) {
            for (USHORT i = 0; i < len; ++i) {
                if (valCaps[i].ReportID != 0) {
                    reportIds.insert(static_cast<uint8_t>(valCaps[i].ReportID));
                }
                if (valCaps[i].UsagePage != 0) {
                    usagePages.insert(static_cast<uint16_t>(valCaps[i].UsagePage));
                }
            }
        }
    }
}

QByteArray synthesizeDescriptorFromHandle(HANDLE h, HIDP_CAPS *capsOut = nullptr) {
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (!HidD_GetPreparsedData(h, &preparsed) || !preparsed) {
        return {};
    }

    HIDP_CAPS caps{};
    QSet<uint16_t> usagePages;
    QSet<uint8_t> reportIds;

    if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS) {
        if (capsOut) {
            *capsOut = caps;
        }
        if (caps.UsagePage != 0) {
            usagePages.insert(static_cast<uint16_t>(caps.UsagePage));
        }

        if (caps.NumberLinkCollectionNodes > 0) {
            ULONG lcLen = caps.NumberLinkCollectionNodes;
            std::vector<HIDP_LINK_COLLECTION_NODE> nodes(lcLen);
            if (HidP_GetLinkCollectionNodes(nodes.data(), &lcLen, preparsed) == HIDP_STATUS_SUCCESS) {
                for (ULONG i = 0; i < lcLen; ++i) {
                    if (nodes[i].LinkUsagePage != 0) {
                        usagePages.insert(static_cast<uint16_t>(nodes[i].LinkUsagePage));
                    }
                }
            }
        }

        collectReportIds(preparsed, HidP_Input, caps.NumberInputButtonCaps, caps.NumberInputValueCaps,
                         reportIds, usagePages);
        collectReportIds(preparsed, HidP_Output, caps.NumberOutputButtonCaps, caps.NumberOutputValueCaps,
                         reportIds, usagePages);
        collectReportIds(preparsed, HidP_Feature, caps.NumberFeatureButtonCaps, caps.NumberFeatureValueCaps,
                         reportIds, usagePages);
    }

    HidD_FreePreparsedData(preparsed);

    QList<uint16_t> pageList(usagePages.begin(), usagePages.end());
    QList<uint8_t> idList(reportIds.begin(), reportIds.end());
    std::sort(pageList.begin(), pageList.end());
    std::sort(idList.begin(), idList.end());
    return IHidTransport::buildSyntheticDescriptor(pageList, idList);
}

QString readHidStringName(HANDLE h) {
    wchar_t prodBuf[256]{};
    wchar_t mfgBuf[256]{};
    QString product;
    QString manufacturer;
    if (HidD_GetProductString(h, prodBuf, sizeof(prodBuf))) {
        prodBuf[255] = L'\0';
        product = QString::fromWCharArray(prodBuf).trimmed();
    }
    if (HidD_GetManufacturerString(h, mfgBuf, sizeof(mfgBuf))) {
        mfgBuf[255] = L'\0';
        manufacturer = QString::fromWCharArray(mfgBuf).trimmed();
    }
    if (!product.isEmpty()) {
        if (!manufacturer.isEmpty() && !product.startsWith(manufacturer, Qt::CaseInsensitive)) {
            return manufacturer + QLatin1Char(' ') + product;
        }
        return product;
    }
    return manufacturer;
}

class Win32HidHandle : public IHidHandle {
public:
    Win32HidHandle(HANDLE handle,
                   QString devPath,
                   USHORT inputReportLen,
                   USHORT outputReportLen,
                   USHORT featureReportLen,
                   bool featureOnly)
        : m_handle(handle),
          m_devPath(std::move(devPath)),
          m_inputReportLen(inputReportLen),
          m_outputReportLen(outputReportLen),
          m_featureReportLen(featureReportLen),
          m_featureOnly(featureOnly) {
        m_readEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (m_inputReportLen > 0) {
            m_readBuf.resize(m_inputReportLen, 0);
        }
    }

    ~Win32HidHandle() override {
        if (m_handle != INVALID_HANDLE_VALUE) {
            if (m_readPending) {
                CancelIoEx(m_handle, &m_readOl);
                DWORD ignored = 0;
                GetOverlappedResult(m_handle, &m_readOl, &ignored, TRUE);
                m_readPending = false;
            }
            CloseHandle(m_handle);
            m_handle = INVALID_HANDLE_VALUE;
        }
        if (m_readEvent) {
            CloseHandle(m_readEvent);
            m_readEvent = nullptr;
        }
        if (m_ioEvent) {
            CloseHandle(m_ioEvent);
            m_ioEvent = nullptr;
        }
    }

    int writeReport(std::span<const uint8_t> data) override {
        if (m_handle == INVALID_HANDLE_VALUE) {
            return -EBADF;
        }
        if (m_featureOnly) {
            return -EACCES;
        }
        if (data.empty()) {
            return -EINVAL;
        }

        const size_t sendLen = (m_outputReportLen > 0) ? static_cast<size_t>(m_outputReportLen) : data.size();
        std::vector<uint8_t> buf(sendLen, 0);
        std::memcpy(buf.data(), data.data(), std::min(data.size(), sendLen));

        OVERLAPPED ol{};
        ol.hEvent = m_ioEvent;
        ResetEvent(m_ioEvent);

        DWORD written = 0;
        BOOL ok = WriteFile(m_handle, buf.data(), static_cast<DWORD>(buf.size()), &written, &ol);
        DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && err == ERROR_IO_PENDING) {
            const DWORD waitRes = WaitForSingleObject(m_ioEvent, 1000);
            if (waitRes == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(m_handle, &ol, &written, FALSE);
                err = ok ? ERROR_SUCCESS : GetLastError();
            } else {
                CancelIoEx(m_handle, &ol);
                DWORD ignored = 0;
                GetOverlappedResult(m_handle, &ol, &ignored, TRUE);
                err = ERROR_TIMEOUT;
            }
        }

        if (hidDebugEnabled()) {
            std::fprintf(stderr, "[hid] write %s (%zuB->%zuB) -> %s (err=%lu) | %s\n",
                         m_devPath.toUtf8().constData(), data.size(), buf.size(),
                         ok ? "ok" : "FAIL", static_cast<unsigned long>(err),
                         hexPreview(data).constData());
        }
        if (!ok) {
            return -winErrorToErrno(err);
        }
        return static_cast<int>(written);
    }

    int readReport(std::span<uint8_t> out, int timeoutMs) override {
        if (m_handle == INVALID_HANDLE_VALUE) {
            return -EBADF;
        }
        if (m_featureOnly) {
            return -EACCES;
        }
        if (m_inputReportLen == 0 || out.empty()) {
            return -EINVAL;
        }

        DWORD bytesRead = 0;
        if (!m_readPending) {
            std::fill(m_readBuf.begin(), m_readBuf.end(), uint8_t{0});
            std::memset(&m_readOl, 0, sizeof(m_readOl));
            m_readOl.hEvent = m_readEvent;
            ResetEvent(m_readEvent);

            const BOOL ok = ReadFile(m_handle, m_readBuf.data(),
                                     static_cast<DWORD>(m_readBuf.size()),
                                     &bytesRead, &m_readOl);
            if (!ok) {
                const DWORD err = GetLastError();
                if (err != ERROR_IO_PENDING) {
                    if (hidDebugEnabled()) {
                        std::fprintf(stderr, "[hid] read %s failed (err=%lu)\n",
                                     m_devPath.toUtf8().constData(), static_cast<unsigned long>(err));
                    }
                    return -winErrorToErrno(err);
                }
                m_readPending = true;
            }
        }

        if (m_readPending) {
            const DWORD waitMs = (timeoutMs < 0) ? INFINITE : static_cast<DWORD>(timeoutMs);
            const DWORD waitRes = WaitForSingleObject(m_readEvent, waitMs);
            if (waitRes == WAIT_TIMEOUT) {
                return 0;
            }
            if (waitRes != WAIT_OBJECT_0) {
                CancelIoEx(m_handle, &m_readOl);
                DWORD ignored = 0;
                GetOverlappedResult(m_handle, &m_readOl, &ignored, TRUE);
                m_readPending = false;
                return -EIO;
            }
            const BOOL ok = GetOverlappedResult(m_handle, &m_readOl, &bytesRead, FALSE);
            m_readPending = false;
            if (!ok) {
                const DWORD err = GetLastError();
                if (hidDebugEnabled()) {
                    std::fprintf(stderr, "[hid] read %s overlapped failed (err=%lu)\n",
                                 m_devPath.toUtf8().constData(), static_cast<unsigned long>(err));
                }
                return -winErrorToErrno(err);
            }
        }

        if (bytesRead == 0) {
            return 0;
        }

        // Match Linux hidraw & hidapi framing: strip leading 0x00 Report ID byte for unnumbered reports
        const uint8_t *src = m_readBuf.data();
        size_t avail = static_cast<size_t>(bytesRead);
        if (src[0] == 0x00) {
            ++src;
            --avail;
        }
        const size_t copyLen = std::min(avail, out.size());
        if (copyLen > 0) {
            std::memcpy(out.data(), src, copyLen);
        }

        if (hidDebugEnabled()) {
            std::fprintf(stderr, "[hid] read %s -> %zuB | %s\n",
                         m_devPath.toUtf8().constData(), copyLen,
                         hexPreview(out.first(copyLen)).constData());
        }
        return static_cast<int>(copyLen);
    }

    int sendFeatureReport(std::span<const uint8_t> data) override {
        if (m_handle == INVALID_HANDLE_VALUE) {
            return -EBADF;
        }
        if (data.empty()) {
            return -EINVAL;
        }

        const size_t sendLen = (m_featureReportLen > 0)
                                   ? static_cast<size_t>(m_featureReportLen)
                                   : data.size();
        std::vector<uint8_t> buf(sendLen, 0);
        std::memcpy(buf.data(), data.data(), std::min(data.size(), sendLen));

        OVERLAPPED ol{};
        ol.hEvent = m_ioEvent;
        ResetEvent(m_ioEvent);

        DWORD bytesReturned = 0;
        BOOL ok = DeviceIoControl(m_handle,
                                  IOCTL_HID_SET_FEATURE,
                                  buf.data(),
                                  static_cast<DWORD>(buf.size()),
                                  nullptr,
                                  0,
                                  &bytesReturned,
                                  &ol);
        DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && err == ERROR_IO_PENDING) {
            const DWORD waitRes = WaitForSingleObject(m_ioEvent, 1500);
            if (waitRes == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(m_handle, &ol, &bytesReturned, FALSE);
                err = ok ? ERROR_SUCCESS : GetLastError();
            } else {
                CancelIoEx(m_handle, &ol);
                DWORD ignored = 0;
                GetOverlappedResult(m_handle, &ol, &ignored, TRUE);
                err = ERROR_TIMEOUT;
            }
        }

        if (hidDebugEnabled()) {
            std::fprintf(stderr, "[hid] SFEATURE %s (%zuB->%zuB) -> %s (err=%lu) | %s\n",
                         m_devPath.toUtf8().constData(), data.size(), buf.size(),
                         ok ? "ok" : "FAIL", static_cast<unsigned long>(err),
                         hexPreview(data).constData());
        }
        if (!ok) {
            return -winErrorToErrno(err);
        }
        return static_cast<int>(buf.size());
    }

    int getFeatureReport(std::span<uint8_t> buf) override {
        if (m_handle == INVALID_HANDLE_VALUE) {
            return -EBADF;
        }
        if (buf.empty()) {
            return -EINVAL;
        }

        const size_t reqLen = (m_featureReportLen > 0)
                                  ? static_cast<size_t>(m_featureReportLen)
                                  : buf.size();
        std::vector<uint8_t> tmp(reqLen, 0);
        tmp[0] = buf[0];

        OVERLAPPED ol{};
        ol.hEvent = m_ioEvent;
        ResetEvent(m_ioEvent);

        DWORD bytesReturned = 0;
        BOOL ok = DeviceIoControl(m_handle,
                                  IOCTL_HID_GET_FEATURE,
                                  nullptr,
                                  0,
                                  tmp.data(),
                                  static_cast<DWORD>(tmp.size()),
                                  &bytesReturned,
                                  &ol);
        DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && err == ERROR_IO_PENDING) {
            const DWORD waitRes = WaitForSingleObject(m_ioEvent, 1500);
            if (waitRes == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(m_handle, &ol, &bytesReturned, FALSE);
                err = ok ? ERROR_SUCCESS : GetLastError();
            } else {
                CancelIoEx(m_handle, &ol);
                DWORD ignored = 0;
                GetOverlappedResult(m_handle, &ol, &ignored, TRUE);
                err = ERROR_TIMEOUT;
            }
        }

        if (!ok) {
            if (hidDebugEnabled()) {
                std::fprintf(stderr, "[hid] GFEATURE %s (%zuB) -> FAIL (err=%lu)\n",
                             m_devPath.toUtf8().constData(), buf.size(),
                             static_cast<unsigned long>(err));
            }
            return -winErrorToErrno(err);
        }

        // On Windows hidclass, IOCTL_HID_GET_FEATURE reports payload length EXCLUDING the Report ID byte at tmp[0].
        const size_t totalAvail = std::min<size_t>(static_cast<size_t>(bytesReturned) + 1, tmp.size());
        const size_t copyLen = std::min(totalAvail, buf.size());
        std::memcpy(buf.data(), tmp.data(), copyLen);

        if (hidDebugEnabled()) {
            const bool isEmptyAcbPoll = (copyLen >= 2 && buf[0] == 0x06 && buf[1] == 0xFF);
            if (!isEmptyAcbPoll) {
                std::fprintf(stderr, "[hid] GFEATURE %s (%zuB) -> %zuB | %s\n",
                             m_devPath.toUtf8().constData(), buf.size(), copyLen,
                             hexPreview(buf.first(copyLen)).constData());
            }
        }
        return static_cast<int>(copyLen);
    }

    int sendOutputReport(std::span<const uint8_t> data) override {
        if (m_handle == INVALID_HANDLE_VALUE) {
            return -EBADF;
        }
        if (data.empty()) {
            return -EINVAL;
        }

        const size_t sendLen = (m_outputReportLen > 0)
                                   ? static_cast<size_t>(m_outputReportLen)
                                   : data.size();
        std::vector<uint8_t> buf(sendLen, 0);
        std::memcpy(buf.data(), data.data(), std::min(data.size(), sendLen));

        OVERLAPPED ol{};
        ol.hEvent = m_ioEvent;
        ResetEvent(m_ioEvent);

        DWORD bytesReturned = 0;
        BOOL ok = DeviceIoControl(m_handle,
                                  IOCTL_HID_SET_OUTPUT_REPORT,
                                  buf.data(),
                                  static_cast<DWORD>(buf.size()),
                                  nullptr,
                                  0,
                                  &bytesReturned,
                                  &ol);
        DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && err == ERROR_IO_PENDING) {
            const DWORD waitRes = WaitForSingleObject(m_ioEvent, 1500);
            if (waitRes == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(m_handle, &ol, &bytesReturned, FALSE);
                err = ok ? ERROR_SUCCESS : GetLastError();
            } else {
                CancelIoEx(m_handle, &ol);
                DWORD ignored = 0;
                GetOverlappedResult(m_handle, &ol, &ignored, TRUE);
                err = ERROR_TIMEOUT;
            }
        }

        if (!ok && (err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED) && !m_featureOnly) {
            return writeReport(data);
        }

        if (hidDebugEnabled()) {
            std::fprintf(stderr, "[hid] SOUTPUT %s (%zuB->%zuB) -> %s (err=%lu) | %s\n",
                         m_devPath.toUtf8().constData(), data.size(), buf.size(),
                         ok ? "ok" : "FAIL", static_cast<unsigned long>(err),
                         hexPreview(data).constData());
        }
        if (!ok) {
            return -winErrorToErrno(err);
        }
        return static_cast<int>(buf.size());
    }

private:
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    QString m_devPath;
    USHORT m_inputReportLen = 0;
    USHORT m_outputReportLen = 0;
    USHORT m_featureReportLen = 0;
    bool m_featureOnly = false;
    HANDLE m_readEvent = nullptr;
    HANDLE m_ioEvent = nullptr;
    OVERLAPPED m_readOl{};
    std::vector<uint8_t> m_readBuf;
    bool m_readPending = false;
};

} // namespace

QList<HidNodeInfo> WindowsHidTransport::enumerateNodes() {
    QList<HidNodeInfo> result;

    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO devInfo = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr,
                                            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return result;
    }

    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(ifData);

    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &hidGuid, idx, &ifData); ++idx) {
        DWORD requiredSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, nullptr, 0, &requiredSize, nullptr);
        if (requiredSize == 0) {
            continue;
        }

        std::vector<uint8_t> detailBuf(requiredSize, 0);
        auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &ifData, detail, requiredSize, nullptr, nullptr)) {
            continue;
        }

        const QString devPath = QString::fromWCharArray(detail->DevicePath);
        if (devPath.isEmpty()) {
            continue;
        }

        HANDLE queryHandle = CreateFileW(detail->DevicePath,
                                         0,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         nullptr,
                                         OPEN_EXISTING,
                                         0,
                                         nullptr);
        if (queryHandle == INVALID_HANDLE_VALUE) {
            continue;
        }

        HIDD_ATTRIBUTES attrs{};
        attrs.Size = sizeof(attrs);
        if (!HidD_GetAttributes(queryHandle, &attrs)) {
            CloseHandle(queryHandle);
            continue;
        }

        HidNodeInfo info;
        info.devPath = devPath;
        info.vendorId = static_cast<uint16_t>(attrs.VendorID);
        info.productId = static_cast<uint16_t>(attrs.ProductID);
        info.hidName = readHidStringName(queryHandle);

        HIDP_CAPS caps{};
        info.reportDescriptor = synthesizeDescriptorFromHandle(queryHandle, &caps);
        info.usagePage = static_cast<uint16_t>(caps.UsagePage);
        info.usage = static_cast<uint16_t>(caps.Usage);
        info.inputReportLen = static_cast<uint16_t>(caps.InputReportByteLength);
        info.outputReportLen = static_cast<uint16_t>(caps.OutputReportByteLength);
        info.featureReportLen = static_cast<uint16_t>(caps.FeatureReportByteLength);
        CloseHandle(queryHandle);

        // Probe read/write access; also allow feature-only handles (e.g. Razer / MCHOSE feature reports)
        HANDLE rwHandle = CreateFileW(detail->DevicePath,
                                      GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr,
                                      OPEN_EXISTING,
                                      FILE_FLAG_OVERLAPPED,
                                      nullptr);
        if (rwHandle != INVALID_HANDLE_VALUE) {
            info.readableWritable = true;
            info.featureOnly = false;
            CloseHandle(rwHandle);
        } else {
            info.readableWritable = (caps.FeatureReportByteLength > 0);
            info.featureOnly = info.readableWritable;
        }

        result.append(info);
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return result;
}

std::unique_ptr<IHidHandle> WindowsHidTransport::openNode(const QString &devPath, int *errnoOut) {
    const std::wstring wpath = devPath.toStdWString();

    bool featureOnly = false;
    HANDLE h = CreateFileW(wpath.c_str(),
                           GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED,
                           nullptr);
    DWORD lastErr = (h == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;

    if (h == INVALID_HANDLE_VALUE && (lastErr == ERROR_ACCESS_DENIED || lastErr == ERROR_SHARING_VIOLATION)) {
        // Fallback to metadata/feature-only handle for Windows-locked Mouse/Keyboard collections (e.g. Razer)
        HANDLE fHandle = CreateFileW(wpath.c_str(),
                                     0,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     nullptr,
                                     OPEN_EXISTING,
                                     FILE_FLAG_OVERLAPPED,
                                     nullptr);
        if (fHandle != INVALID_HANDLE_VALUE) {
            HIDP_CAPS fCaps{};
            PHIDP_PREPARSED_DATA preparsed = nullptr;
            bool hasFeature = false;
            if (HidD_GetPreparsedData(fHandle, &preparsed) && preparsed) {
                if (HidP_GetCaps(preparsed, &fCaps) == HIDP_STATUS_SUCCESS && fCaps.FeatureReportByteLength > 0) {
                    hasFeature = true;
                }
                HidD_FreePreparsedData(preparsed);
            }
            if (hasFeature) {
                h = fHandle;
                featureOnly = true;
                lastErr = ERROR_SUCCESS;
            } else {
                CloseHandle(fHandle);
            }
        }
    }

    if (h == INVALID_HANDLE_VALUE) {
        const int err = winErrorToErrno(lastErr);
        if (hidDebugEnabled()) {
            std::fprintf(stderr, "[hid] open %s failed (winerr=%lu, errno=%d)\n",
                         devPath.toUtf8().constData(), static_cast<unsigned long>(lastErr), err);
        }
        if (errnoOut) {
            *errnoOut = err;
        }
        return nullptr;
    }

    HIDP_CAPS caps{};
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (HidD_GetPreparsedData(h, &preparsed) && preparsed) {
        HidP_GetCaps(preparsed, &caps);
        HidD_FreePreparsedData(preparsed);
    }

    if (!featureOnly) {
        HidD_SetNumInputBuffers(h, 64);
    }

    if (hidDebugEnabled()) {
        std::fprintf(stderr, "[hid] open %s ok (%s, in=%u out=%u feat=%u)\n",
                     devPath.toUtf8().constData(),
                     featureOnly ? "feature-only" : "rw",
                     static_cast<unsigned>(caps.InputReportByteLength),
                     static_cast<unsigned>(caps.OutputReportByteLength),
                     static_cast<unsigned>(caps.FeatureReportByteLength));
    }
    if (errnoOut) {
        *errnoOut = 0;
    }
    return std::make_unique<Win32HidHandle>(h, devPath,
                                            caps.InputReportByteLength,
                                            caps.OutputReportByteLength,
                                            caps.FeatureReportByteLength,
                                            featureOnly);
}

} // namespace bw

#endif // Q_OS_WIN
