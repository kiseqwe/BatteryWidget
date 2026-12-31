#include "providers/AuroraHidProvider.h"

#include <QHash>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <thread>

namespace bw {

namespace aurora {

namespace {

bool isFatalErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "aurora:<vid_hex>:<pid_hex>"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("aurora")) {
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

int scoreNode(const HidNodeInfo &node) {
    int score = 0;
    if (node.readableWritable) score += 100;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFFFF)) score += 60;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00)) score += 45;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF02)) score += 35;
    // Prefer interfaces without report ID 8 (report ID 8 is handled by CompX)
    if (!IHidTransport::descriptorHasReportId(node.reportDescriptor, 0x08)) score += 15;
    return score;
}

} // namespace

bool isSupportedVendor(uint16_t vid) {
    return vid == kVendorWlmouse || vid == kVendorLamzuA || vid == kVendorLamzuB;
}

std::array<uint8_t, 65> buildBatteryRequest(bool newProtocol) {
    std::array<uint8_t, 65> buf{};
    buf[0] = 0x00; // Report ID 0
    uint8_t *p = buf.data() + 1;
    if (newProtocol) {
        // WLmouse Beast X / Lamzu Aurora new 64-byte feature protocol
        p[2] = 0x02; // Mouse
        p[3] = 0x02; // Length
        p[5] = 0x83; // Get battery & charge status
    } else {
        // Legacy Lamzu Aurora protocol
        p[1] = 0x02; // Mouse
        p[2] = 0x8F; // Legacy get battery
        p[3] = 0x01; // Wireless receiver target
    }
    return buf;
}

std::optional<BatteryReply> parseBatteryResponse(std::span<const uint8_t> resp) {
    if (resp.size() < 6) {
        return std::nullopt;
    }

    // New WLmouse / Lamzu Aurora: [00?] (A1|A2) .. 02 .. 83 <charge> <percent>
    for (size_t i = 5; i + 2 < resp.size(); ++i) {
        if (resp[i] == 0x83 && resp[i - 1] == 0x00 && resp[i - 2] == 0x02 &&
            (resp[i - 5] == 0xA1 || resp[i - 5] == 0xA2)) {
            const uint8_t state = resp[i + 1];
            const uint8_t pct = resp[i + 2];
            if (pct <= 100) {
                return BatteryReply{static_cast<int>(pct), state == 0x01};
            }
        }
    }

    // Legacy Lamzu Aurora with leading report ID 0x00: 00 A1 02 8F .. <state> <percent>
    if (resp.size() >= 7 && resp[1] == 0xA1 && resp[2] == 0x02 && resp[3] == 0x8F && resp[6] <= 100) {
        return BatteryReply{static_cast<int>(resp[6]), resp[5] == 0x01};
    }
    // Legacy Lamzu Aurora without leading report ID: A1 02 8F .. <state> <percent>
    if (resp.size() >= 6 && resp[0] == 0xA1 && resp[1] == 0x02 && resp[2] == 0x8F && resp[5] <= 100) {
        return BatteryReply{static_cast<int>(resp[5]), resp[4] == 0x01};
    }

    return std::nullopt;
}

std::optional<BatteryReply> parseWlmousePassiveHeartbeat(std::span<const uint8_t> resp) {
    for (size_t off : {size_t{0}, size_t{1}}) {
        if (resp.size() >= off + 4 && resp[off] == 0x03 && resp[off + 1] == 0x00) {
            const uint8_t pct = resp[off + 2];
            const uint8_t chg = resp[off + 3];
            if (pct <= 100) {
                return BatteryReply{static_cast<int>(pct), chg != 0};
            }
        }
    }
    return std::nullopt;
}

QString knownModelName(uint16_t vid, uint16_t pid) {
    if (vid == kVendorWlmouse) {
        switch (pid) {
        case 0xA887: return QStringLiteral("WLmouse Beast X");
        case 0xA868: return QStringLiteral("WLmouse Beast X Mini Pro");
        default: return {};
        }
    }
    return {};
}

QString defaultHubUrl(uint16_t vid, const QString &name) {
    const QString lower = name.toLower();
    if (vid == kVendorWlmouse || lower.contains(QLatin1String("wlmouse")) || lower.contains(QLatin1String("beast x"))) {
        return QStringLiteral("https://hub.wlmouse.com/");
    }
    if (vid == kVendorLamzuA || vid == kVendorLamzuB || lower.contains(QLatin1String("lamzu"))) {
        return QStringLiteral("https://www.lamzu.net/");
    }
    return {};
}

} // namespace aurora

AuroraHidProvider::AuroraHidProvider(std::shared_ptr<IHidTransport> transport,
                                     int featurePollDelayMs,
                                     int passiveTimeoutMs)
    : m_transport(std::move(transport)),
      m_featurePollDelayMs(featurePollDelayMs),
      m_passiveTimeoutMs(passiveTimeoutMs) {}

QList<DiscoveredDevice> AuroraHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    QHash<uint32_t, QList<HidNodeInfo>> byVidPid;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (!aurora::isSupportedVendor(node.vendorId)) {
            continue;
        }
        // Skip Lamzu CompX-only report ID 8 interfaces so CompxHidProvider handles them without duplicates
        if ((node.vendorId == aurora::kVendorLamzuA || node.vendorId == aurora::kVendorLamzuB) &&
            IHidTransport::descriptorHasReportId(node.reportDescriptor, 0x08)) {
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
            return aurora::scoreNode(a) > aurora::scoreNode(b);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));
        QString name = aurora::knownModelName(vid, pid);
        if (name.isEmpty()) {
            name = nodes.first().hidName.trimmed();
        }
        if (name.isEmpty()) {
            name = (vid == aurora::kVendorWlmouse)
                       ? QStringLiteral("WLmouse (%1)").arg(pidHex)
                       : QStringLiteral("Lamzu (%1)").arg(pidHex);
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("aurora-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = name;
        dev.icon = IconType::Mouse;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("aurora:%1:%2").arg(vidHex, pidHex);
        dev.defaultHubUrl = aurora::defaultHubUrl(vid, name);
        dev.claimedVidPids = {formatVidPidLower(vid, pid)};

        if (!nodes.first().readableWritable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = IHidTransport::formatUdevHint(vid, pid);
        } else {
            dev.connected = true;
            bool fatalIo = false;
            if (auto r = queryNode(nodes.first(), false, fatalIo)) {
                dev.batteryPercent = r->batteryPercent;
            }
        }
        result.append(dev);
    }

    return result;
}

std::optional<DeviceReading> AuroraHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!aurora::parseSourceId(sourceId, vid, pid)) {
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
        return aurora::scoreNode(a) > aurora::scoreNode(b);
    });

    for (const HidNodeInfo &n : nodes) {
        if (!n.readableWritable) {
            continue;
        }
        bool fatalIo = false;
        if (auto r = queryNode(n, vid == aurora::kVendorWlmouse, fatalIo)) {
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

std::optional<DeviceReading> AuroraHidProvider::queryNode(const HidNodeInfo &node,
                                                          bool allowPassive,
                                                          bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    auto tryFeatureProtocol = [&](bool newProtocol) -> std::optional<aurora::BatteryReply> {
        const auto req = aurora::buildBatteryRequest(newProtocol);
        const int sr = handle->sendFeatureReport(req);
        if (sr < 0) {
            fatalIoOut = aurora::isFatalErrno(-sr);
            if (fatalIoOut) {
                return std::nullopt;
            }
        }
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (m_featurePollDelayMs > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(m_featurePollDelayMs));
            }
            std::array<uint8_t, 65> resp{};
            resp[0] = 0x00;
            const int gr = handle->getFeatureReport(resp);
            if (gr < 0) {
                if (aurora::isFatalErrno(-gr)) {
                    fatalIoOut = true;
                    return std::nullopt;
                }
                continue;
            }
            if (auto parsed = aurora::parseBatteryResponse(
                    std::span<const uint8_t>(resp.data(), static_cast<size_t>(gr)))) {
                return parsed;
            }
        }
        return std::nullopt;
    };

    if (auto reply = tryFeatureProtocol(true)) {
        DeviceReading r;
        r.state = reply->charging ? DeviceState::Charging : DeviceState::Active;
        r.batteryPercent = reply->percent;
        return r;
    }
    if (fatalIoOut) {
        return std::nullopt;
    }

    // Legacy Lamzu Aurora fallback
    if (node.vendorId != aurora::kVendorWlmouse) {
        if (auto reply = tryFeatureProtocol(false)) {
            DeviceReading r;
            r.state = reply->charging ? DeviceState::Charging : DeviceState::Active;
            r.batteryPercent = reply->percent;
            return r;
        }
    }

    // WLmouse passive heartbeat fallback (03 00 <batt> <charge>)
    if (allowPassive && m_passiveTimeoutMs > 0) {
        std::array<uint8_t, 64> rx{};
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(m_passiveTimeoutMs);
        for (int step = 0; step < 8; ++step) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;
            const int left = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            const int n = handle->readReport(rx, std::clamp(left, 1, 60));
            if (n <= 0) break;
            if (auto reply = aurora::parseWlmousePassiveHeartbeat(
                    std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)))) {
                DeviceReading r;
                r.state = reply->charging ? DeviceState::Charging : DeviceState::Active;
                r.batteryPercent = reply->percent;
                return r;
            }
        }
    }

    return std::nullopt;
}

} // namespace bw
