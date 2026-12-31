#include "providers/KeychronHidProvider.h"

#include <QHash>
#include <algorithm>
#include <array>
#include <cerrno>

namespace bw {

namespace keychron {

namespace {

bool isFatalErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "keychron:<vid_hex>:<pid_hex>"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("keychron")) {
        return false;
    }
    bool okV = false;
    bool okP = false;
    const uint v = parts[1].toUInt(&okV, 16);
    const uint p = parts[2].toUInt(&okP, 16);
    if (!okV || !okP || v > 0xFFFF || p > 0xFFFF) {
        return false;
    }
    vidOut = static_cast<uint16_t>(v);
    pidOut = static_cast<uint16_t>(p);
    return true;
}

bool hasBatteryCapability(const HidNodeInfo &node) {
    if (node.productId == kPidLinkDongle) {
        return true;
    }
    return IHidTransport::descriptorHasReportId(node.reportDescriptor, kReportBattery) ||
           IHidTransport::descriptorHasReportId(node.reportDescriptor, kReportBatteryAlt);
}

int scoreNode(const HidNodeInfo &node) {
    int score = 0;
    if (node.readableWritable) score += 100;
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, kReportBattery)) score += 80;
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, kReportBatteryAlt)) score += 60;
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, kReportRfLink)) score += 30;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF60)) score += 20;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFFFF)) score += 15;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00)) score += 15;
    return score;
}

} // namespace

bool isSupportedVendor(uint16_t vid) {
    return vid == kVendorKeychron || vid == kVendorLemokey;
}

std::optional<BatteryReply> parseBatteryReport(std::span<const uint8_t> resp) {
    // Layout: [0x52|0x51, <battery_% 1..100>, <fw_rev>, 0x00, <charging_flag 0|1>, ...]
    if (resp.size() < 5) {
        return std::nullopt;
    }
    if (resp[0] != kReportBattery && resp[0] != kReportBatteryAlt) {
        return std::nullopt;
    }
    const uint8_t pct = resp[1];
    if (pct == 0 || pct > 100) {
        return std::nullopt;
    }
    return BatteryReply{
        static_cast<int>(pct),
        resp[4] != 0,
        resp[2],
    };
}

std::optional<RfLinkReply> parseRfLinkReport(std::span<const uint8_t> resp) {
    // Layout: [0x54, <channel_id>, <link_flag>, ...]
    if (resp.size() < 3 || resp[0] != kReportRfLink) {
        return std::nullopt;
    }
    return RfLinkReply{resp[1], resp[2] != 0};
}

IconType inferIcon(uint16_t, const QString &name) {
    const QString lower = name.toLower();
    if (lower.contains(QLatin1String("mouse")) ||
        lower.contains(QLatin1String(" m1")) ||
        lower.contains(QLatin1String(" m2")) ||
        lower.contains(QLatin1String(" m3")) ||
        lower.contains(QLatin1String(" m4")) ||
        lower.contains(QLatin1String(" m6")) ||
        lower.contains(QLatin1String(" m7")) ||
        lower.contains(QLatin1String(" g1")) ||
        lower.contains(QLatin1String(" g2"))) {
        return IconType::Mouse;
    }
    return IconType::Keyboard;
}

QString defaultHubUrl(uint16_t vid, const QString &name) {
    if (vid == kVendorLemokey || name.toLower().contains(QLatin1String("lemokey"))) {
        return QStringLiteral("https://launcher.lemokey.com/");
    }
    return QStringLiteral("https://launcher.keychron.com/");
}

} // namespace keychron

KeychronHidProvider::KeychronHidProvider(std::shared_ptr<IHidTransport> transport)
    : m_transport(std::move(transport)) {}

QList<DiscoveredDevice> KeychronHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    QHash<uint32_t, QList<HidNodeInfo>> byVidPid;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (!keychron::isSupportedVendor(node.vendorId)) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        byVidPid[key].append(node);
    }

    for (auto it = byVidPid.constBegin(); it != byVidPid.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        QList<HidNodeInfo> nodes = it.value();

        // Only claim devices that expose Keychron wireless Link / battery reports (0x51/0x52 or d030),
        // leaving wired-only QMK/VIA boards cleanly for UsbWiredProvider.
        bool supportsWireless = false;
        for (const HidNodeInfo &n : nodes) {
            if (keychron::hasBatteryCapability(n)) {
                supportsWireless = true;
                break;
            }
        }
        if (!supportsWireless) {
            continue;
        }

        std::sort(nodes.begin(), nodes.end(), [](const HidNodeInfo &a, const HidNodeInfo &b) {
            return keychron::scoreNode(a) > keychron::scoreNode(b);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));
        QString name = nodes.first().hidName.trimmed();
        if (name.isEmpty()) {
            name = (vid == keychron::kVendorLemokey)
                       ? QStringLiteral("Lemokey Link (%1)").arg(pidHex)
                       : QStringLiteral("Keychron Link (%1)").arg(pidHex);
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("keychron-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = name;
        dev.icon = keychron::inferIcon(vid, name);
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("keychron:%1:%2").arg(vidHex, pidHex);
        dev.defaultHubUrl = keychron::defaultHubUrl(vid, name);
        dev.claimedVidPids = {formatVidPidLower(vid, pid)};

        if (!nodes.first().readableWritable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = IHidTransport::formatUdevHint(vid, pid);
        } else {
            dev.connected = true;
            bool fatalIo = false;
            if (auto r = queryNode(nodes.first(), fatalIo)) {
                dev.batteryPercent = r->batteryPercent;
            }
        }
        result.append(dev);
    }

    return result;
}

std::optional<DeviceReading> KeychronHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!keychron::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }

    QList<HidNodeInfo> nodes;
    for (const HidNodeInfo &n : m_transport->enumerateNodes()) {
        if (n.vendorId == vid && n.productId == pid) {
            nodes.append(n);
        }
    }
    if (nodes.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    std::sort(nodes.begin(), nodes.end(), [](const HidNodeInfo &a, const HidNodeInfo &b) {
        return keychron::scoreNode(a) > keychron::scoreNode(b);
    });

    for (const HidNodeInfo &n : nodes) {
        if (!n.readableWritable) {
            continue;
        }
        bool fatalIo = false;
        if (auto r = queryNode(n, fatalIo)) {
            return r;
        }
        if (fatalIo) {
            DeviceReading disc;
            disc.state = DeviceState::Disconnected;
            return disc;
        }
    }

    DeviceReading slp;
    slp.state = DeviceState::Sleeping;
    return slp;
}

std::optional<DeviceReading> KeychronHidProvider::queryNode(const HidNodeInfo &node,
                                                            bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    // Optional RF carrier check (0x54): if explicitly reported as unlinked, device is asleep/off
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, keychron::kReportRfLink) ||
        node.productId == keychron::kPidLinkDongle) {
        std::array<uint8_t, 64> rfBuf{};
        rfBuf[0] = keychron::kReportRfLink;
        const int rfLen = handle->getFeatureReport(rfBuf);
        if (rfLen > 0) {
            if (auto rf = keychron::parseRfLinkReport(
                    std::span<const uint8_t>(rfBuf.data(), static_cast<size_t>(rfLen)))) {
                if (!rf->linked) {
                    DeviceReading slp;
                    slp.state = DeviceState::Sleeping;
                    return slp;
                }
            }
        }
    }

    // Try Feature Report 0x52 first, then 0x51
    for (uint8_t reportId : {keychron::kReportBattery, keychron::kReportBatteryAlt}) {
        std::array<uint8_t, 64> buf{};
        buf[0] = reportId;
        const int n = handle->getFeatureReport(buf);
        if (n < 0) {
            if (keychron::isFatalErrno(-n)) {
                fatalIoOut = true;
                return std::nullopt;
            }
            continue;
        }
        if (auto parsed = keychron::parseBatteryReport(
                std::span<const uint8_t>(buf.data(), static_cast<size_t>(n)))) {
            DeviceReading r;
            r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
            r.batteryPercent = parsed->percent;
            return r;
        }
    }

    return std::nullopt;
}

} // namespace bw
