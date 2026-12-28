#pragma once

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
        for (qsizetype i = 0; i + 1 < n; ++i) {
            if (bytes[i] == 0x85 && bytes[i + 1] == reportId) {
                return true;
            }
        }
        return false;
    }
};

} // namespace bw
