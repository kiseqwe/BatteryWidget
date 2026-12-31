#pragma once

#include "core/I18n.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <cstdint>
#include <memory>
#include <span>

namespace bw {

struct HidNodeInfo {
    QString devPath;
    uint16_t vendorId = 0;
    uint16_t productId = 0;
    QString hidName;
    QByteArray reportDescriptor;
    bool readableWritable = false;
    bool featureOnly = false;
    uint16_t usagePage = 0;
    uint16_t usage = 0;
    uint16_t inputReportLen = 0;
    uint16_t outputReportLen = 0;
    uint16_t featureReportLen = 0;
};

class IHidHandle {
public:
    virtual ~IHidHandle() = default;

    // Returns bytes written (>0), or negative -errno on failure
    virtual int writeReport(std::span<const uint8_t> data) = 0;
    // Returns bytes read (>0), 0 on timeout, or negative -errno on failure
    virtual int readReport(std::span<uint8_t> out, int timeoutMs) = 0;
    // HIDIOCSFEATURE: returns >=0 on success, or negative -errno
    virtual int sendFeatureReport(std::span<const uint8_t> data) = 0;
    // HIDIOCGFEATURE: buf[0] contains report ID; returns bytes read (>0) or negative -errno
    virtual int getFeatureReport(std::span<uint8_t> buf) = 0;
    // HIDIOCSOUTPUT: sends an output report via control pipe (used e.g. by Logitech G435 0acb)
    virtual int sendOutputReport(std::span<const uint8_t> data) {
        return writeReport(data);
    }
};

class IHidTransport {
public:
    virtual ~IHidTransport() = default;

    virtual QList<HidNodeInfo> enumerateNodes() = 0;
    virtual std::unique_ptr<IHidHandle> openNode(const QString &devPath, int *errnoOut = nullptr) = 0;

    static bool descriptorHasReportId(const QByteArray &desc, uint8_t reportId) {
        if (reportId == 0) {
            return true;
        }
        const auto *bytes = reinterpret_cast<const uint8_t *>(desc.constData());
        const qsizetype n = desc.size();
        for (qsizetype i = 0; i < n;) {
            const uint8_t b = bytes[i];
            if (b == 0xFE) { // HID Long Item
                if (i + 1 >= n) {
                    break;
                }
                i += 3 + bytes[i + 1];
                continue;
            }
            const uint8_t sizeCode = b & 0x03;
            const qsizetype dataLen = (sizeCode == 3) ? 4 : sizeCode;
            if (b == 0x85 && i + 1 < n && bytes[i + 1] == reportId) {
                return true;
            }
            i += 1 + dataLen;
        }
        return false;
    }

    static bool descriptorHasUsagePage(const QByteArray &desc, uint16_t usagePage) {
        const auto *bytes = reinterpret_cast<const uint8_t *>(desc.constData());
        const qsizetype n = desc.size();
        for (qsizetype i = 0; i < n;) {
            const uint8_t b = bytes[i];
            if (b == 0xFE) { // HID Long Item
                if (i + 1 >= n) {
                    break;
                }
                i += 3 + bytes[i + 1];
                continue;
            }
            const uint8_t sizeCode = b & 0x03;
            const qsizetype dataLen = (sizeCode == 3) ? 4 : sizeCode;
            // Global Usage Page tag: bType=1 (Global), bTag=0 -> prefix 0x04 | sizeCode
            if ((b & 0xFC) == 0x04 && i + dataLen < n) {
                uint16_t page = 0;
                if (dataLen == 1) {
                    page = bytes[i + 1];
                } else if (dataLen >= 2) {
                    page = static_cast<uint16_t>(bytes[i + 1] | (static_cast<uint16_t>(bytes[i + 2]) << 8));
                }
                if (page == usagePage) {
                    return true;
                }
            }
            i += 1 + dataLen;
        }
        return false;
    }

    static QByteArray buildSyntheticDescriptor(const QList<uint16_t> &usagePages,
                                               const QList<uint8_t> &reportIds) {
        QByteArray desc;
        desc.reserve(usagePages.size() * 3 + reportIds.size() * 2);
        for (uint16_t page : usagePages) {
            if (page == 0) {
                continue;
            }
            if (page <= 0xFFu) {
                desc.append(static_cast<char>(0x05));
                desc.append(static_cast<char>(page & 0xFFu));
            } else {
                desc.append(static_cast<char>(0x06));
                desc.append(static_cast<char>(page & 0xFFu));
                desc.append(static_cast<char>((page >> 8) & 0xFFu));
            }
        }
        for (uint8_t rid : reportIds) {
            if (rid == 0) {
                continue;
            }
            desc.append(static_cast<char>(0x85));
            desc.append(static_cast<char>(rid));
        }
        return desc;
    }

    static QString formatUdevHint(uint16_t vid, uint16_t pid) {
#ifdef Q_OS_WIN
        return trText(
                   "Device %1:%2 is locked by the OS or vendor software (try closing G HUB / Synapse / GG).",
                   "Пристрій %1:%2 заблоковано системою або фірмовим ПЗ (спробуйте закрити G HUB / Synapse / GG).")
            .arg(vid, 4, 16, QLatin1Char('0'))
            .arg(pid, 4, 16, QLatin1Char('0'));
#else
        return QStringLiteral("SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"%1\", ATTRS{idProduct}==\"%2\", TAG+=\"uaccess\", MODE=\"0666\"")
            .arg(vid, 4, 16, QLatin1Char('0'))
            .arg(pid, 4, 16, QLatin1Char('0'));
#endif
    }
};

} // namespace bw
