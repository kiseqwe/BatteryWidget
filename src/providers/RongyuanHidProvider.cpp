#include "providers/RongyuanHidProvider.h"

#include <QHash>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <thread>

namespace bw {

namespace rongyuan {

namespace {

bool isFatalErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "rongyuan:<vid_hex>:<pid_hex>"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("rongyuan")) {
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

bool isVendorInterface(const HidNodeInfo &node) {
    return IHidTransport::descriptorHasReportId(node.reportDescriptor, kReportBattery) ||
           IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFFFF) ||
           IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00) ||
           IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF02);
}

int scoreNode(const HidNodeInfo &node) {
    int score = 0;
    if (node.readableWritable) score += 100;
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, kReportBattery)) score += 70;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFFFF)) score += 60;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00)) score += 45;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF02)) score += 35;
    return score;
}

} // namespace

bool isSupportedVendor(uint16_t vid) {
    return vid == kVendorRongyuan;
}

uint8_t computeBit7Checksum(std::span<const uint8_t> payload) {
    uint32_t sum = 0;
    const size_t n = std::min<size_t>(7, payload.size());
    for (size_t i = 0; i < n; ++i) {
        sum += payload[i];
    }
    return static_cast<uint8_t>(255u - (sum & 0xFFu));
}

std::array<uint8_t, 65> buildBatteryTrigger(uint8_t reportId) {
    std::array<uint8_t, 65> buf{};
    buf[0] = reportId;
    buf[1] = kCmdStatusPoll; // 0xF7 telemetry poll trigger
    buf[8] = computeBit7Checksum(std::span<const uint8_t>(buf.data() + 1, 7));
    return buf;
}

std::optional<BatteryReply> parseBatteryReport(std::span<const uint8_t> resp) {
    if (resp.size() < 4) {
        return std::nullopt;
    }

    // Format 1: Report ID 0x05 + echoed 0xF7 opcode -> [0x05, 0xF7, <online/pad>, <pct>, <chg>, ...]
    if (resp.size() >= 5 && (resp[0] == kReportBattery || resp[0] == 0x00) && resp[1] == kCmdStatusPoll) {
        if (resp[3] >= 1 && resp[3] <= 100) {
            return BatteryReply{static_cast<int>(resp[3]), resp[4] == 0x01, true};
        }
        if (resp[2] >= 1 && resp[2] <= 100) {
            return BatteryReply{static_cast<int>(resp[2]), resp[3] == 0x01, true};
        }
        return std::nullopt;
    }

    // Format 2: Unprefixed echoed 0xF7 -> [0xF7, <online/pad>, <pct>, <chg>, ...]
    if (resp[0] == kCmdStatusPoll) {
        if (resp[2] >= 1 && resp[2] <= 100) {
            return BatteryReply{static_cast<int>(resp[2]), resp[3] == 0x01, true};
        }
        if (resp[1] >= 1 && resp[1] <= 100) {
            return BatteryReply{static_cast<int>(resp[1]), resp[2] == 0x01, true};
        }
        return std::nullopt;
    }

    // Format 3: Standard RongYuan Feature Report 0x05 dongle reply:
    // [0x05, <status/slot>, <online/pad>, <battery_% 1..100>, <charging_flag 0|1>, ...]
    if (resp[0] == kReportBattery && resp.size() >= 5) {
        if (resp[3] >= 1 && resp[3] <= 100 && resp[4] <= 0x01) {
            return BatteryReply{static_cast<int>(resp[3]), resp[4] == 0x01, true};
        }
        // Alternate firmware: [0x05, <pad/online>, <battery_%>, <charging>, ...]
        if (resp[2] >= 1 && resp[2] <= 100 && resp[3] <= 0x01) {
            return BatteryReply{static_cast<int>(resp[2]), resp[3] == 0x01, true};
        }
    }

    return std::nullopt;
}

IconType inferIcon(const QString &name) {
    const QString lower = name.toLower();
    if (lower.contains(QLatin1String("mouse"))) {
        return IconType::Mouse;
    }
    return IconType::Keyboard;
}

QString defaultHubUrl(const QString &name) {
    const QString lower = name.toLower();
    if (lower.contains(QLatin1String("monsgeek"))) {
        return QStringLiteral("https://app.monsgeek.com/");
    }
    if (lower.contains(QLatin1String("ajazz"))) {
        return QStringLiteral("https://ajazz.gearfusion.com/");
    }
    return QStringLiteral("https://en.akkogear.com/download/");
}

} // namespace rongyuan

RongyuanHidProvider::RongyuanHidProvider(std::shared_ptr<IHidTransport> transport,
                                         int featurePollDelayMs)
    : m_transport(std::move(transport)),
      m_featurePollDelayMs(featurePollDelayMs) {}

QList<DiscoveredDevice> RongyuanHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    QHash<uint32_t, QList<HidNodeInfo>> byVidPid;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (!rongyuan::isSupportedVendor(node.vendorId)) {
            continue;
        }
        if (!rongyuan::isVendorInterface(node)) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        byVidPid[key].append(node);
    }

    for (auto it = byVidPid.constBegin(); it != byVidPid.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        QList<HidNodeInfo> nodes = it.value();
        std::sort(nodes.begin(), nodes.end(), [](const HidNodeInfo &a, const HidNodeInfo &b) {
            return rongyuan::scoreNode(a) > rongyuan::scoreNode(b);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));
        QString name = nodes.first().hidName.trimmed();
        if (name.isEmpty()) {
            name = QStringLiteral("Akko / MonsGeek (%1)").arg(pidHex);
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("rongyuan-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = name;
        dev.icon = rongyuan::inferIcon(name);
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("rongyuan:%1:%2").arg(vidHex, pidHex);
        dev.defaultHubUrl = rongyuan::defaultHubUrl(name);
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

std::optional<DeviceReading> RongyuanHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!rongyuan::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }

    QList<HidNodeInfo> nodes;
    for (const HidNodeInfo &n : m_transport->enumerateNodes()) {
        if (n.vendorId == vid && n.productId == pid && rongyuan::isVendorInterface(n)) {
            nodes.append(n);
        }
    }
    if (nodes.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    std::sort(nodes.begin(), nodes.end(), [](const HidNodeInfo &a, const HidNodeInfo &b) {
        return rongyuan::scoreNode(a) > rongyuan::scoreNode(b);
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

std::optional<DeviceReading> RongyuanHidProvider::queryNode(const HidNodeInfo &node,
                                                            bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    // Step 1: Send 0xF7 status refresh trigger (Report ID 0x00, or 0x05 if descriptor uses it)
    const uint8_t triggerId =
        IHidTransport::descriptorHasReportId(node.reportDescriptor, rongyuan::kReportBattery)
            ? rongyuan::kReportBattery
            : uint8_t{0x00};
    const auto trigger = rongyuan::buildBatteryTrigger(triggerId);
    const int sr = handle->sendFeatureReport(trigger);
    if (sr < 0 && rongyuan::isFatalErrno(-sr)) {
        fatalIoOut = true;
        return std::nullopt;
    }
    if (m_featurePollDelayMs > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(m_featurePollDelayMs));
    }

    // Step 2: Read Feature Report 0x05 (with 0x00 fallback)
    for (uint8_t readId : {rongyuan::kReportBattery, uint8_t{0x00}}) {
        std::array<uint8_t, 65> resp{};
        resp[0] = readId;
        const int n = handle->getFeatureReport(resp);
        if (n < 0) {
            if (rongyuan::isFatalErrno(-n)) {
                fatalIoOut = true;
                return std::nullopt;
            }
            continue;
        }
        if (auto parsed = rongyuan::parseBatteryReport(
                std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)))) {
            DeviceReading r;
            r.state = !parsed->online
                          ? DeviceState::Sleeping
                          : (parsed->charging ? DeviceState::Charging : DeviceState::Active);
            r.batteryPercent = parsed->percent;
            return r;
        }
    }

    return std::nullopt;
}

} // namespace bw
