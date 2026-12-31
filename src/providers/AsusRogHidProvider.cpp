#include "providers/AsusRogHidProvider.h"

#include <QHash>
#include <algorithm>
#include <array>

namespace bw {

namespace asusrog {

namespace {

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "asusrog:0b05:1ace"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("asusrog")) {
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

int scoreNode(const HidNodeInfo &node, const ModelSpec &spec) {
    int score = 0;
    if (node.readableWritable) score += 100;
    if (spec.reportId != 0 && IHidTransport::descriptorHasReportId(node.reportDescriptor, spec.reportId)) {
        score += 60;
    }
    if (spec.usagePage != 0 && IHidTransport::descriptorHasUsagePage(node.reportDescriptor, spec.usagePage)) {
        score += 40;
    }
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF01) ||
        IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00)) {
        score += 20;
    }
    return score;
}

} // namespace

ModelSpec identifyModel(uint16_t vid, uint16_t pid) {
    if (vid != kVendorAsus) {
        return {};
    }
    switch (pid) {
    // --- ROG Omni Receiver (Report ID 0x03) ---
    case 0x1ACE:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Omni Receiver", IconType::Mouse, 0x03, 0xFF01};
    case 0x1AD0:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Harpe II Ace", IconType::Mouse, 0x03, 0xFF01};

    // --- Direct percentage wireless & charging mice (Report ID 0x00) ---
    case 0x1A94:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Harpe Ace Aim Lab", IconType::Mouse, 0x00, 0x0000};
    case 0x1A92:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Harpe Ace Aim Lab (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1B67:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Harpe Ace Extreme (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1B63:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Harpe Ace Mini (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1C69:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Harpe II Ace (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1B16:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Keris II Ace (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1C0C:
    case 0x1D4C:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Keris II Origin (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1A68:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Keris Wireless Aimpoint", IconType::Mouse, 0x00, 0x0000};
    case 0x1A66:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Keris Wireless Aimpoint (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1A72:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Gladius III Aimpoint", IconType::Mouse, 0x00, 0x0000};
    case 0x1A70:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Gladius III Aimpoint (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1B0C:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Gladius III EVA-02", IconType::Mouse, 0x00, 0x0000};
    case 0x1B0A:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Gladius III EVA-02 (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x197F:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Gladius III Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x197D:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Gladius III Wireless (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1A1A:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Chakram X", IconType::Mouse, 0x00, 0x0000};
    case 0x1A18:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Chakram X (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1979:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Spatha X", IconType::Mouse, 0x00, 0x0000};
    case 0x1977:
        return {BatteryEncoding::DirectPercent, "ASUS ROG Spatha X (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x19F4:
        return {BatteryEncoding::DirectPercent, "ASUS TUF Gaming M4 Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x1A8D:
        return {BatteryEncoding::DirectPercent, "ASUS TX Gaming Mouse Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x1AF5:
        return {BatteryEncoding::DirectPercent, "ASUS TX Gaming Mini Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x1AF3:
        return {BatteryEncoding::DirectPercent, "ASUS TX Gaming Mini (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1C57:
        return {BatteryEncoding::DirectPercent, "ASUS TUF Gaming Mini Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x1C56:
        return {BatteryEncoding::DirectPercent, "ASUS TUF Gaming Mini (USB)", IconType::Mouse, 0x00, 0x0000};

    // --- Coarse 0..4 * 25% wireless mice ---
    case 0x1960:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Keris Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x195E:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Keris Wireless (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1A59:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Keris EVA", IconType::Mouse, 0x00, 0x0000};
    case 0x1A57:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Keris EVA (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1908:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Pugio II Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x1906:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Pugio II (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x1949:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Strix Impact II Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x1947:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Strix Impact II (USB)", IconType::Mouse, 0x00, 0x0000};
    case 0x18E5:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Chakram Wireless", IconType::Mouse, 0x00, 0x0000};
    case 0x18E3:
        return {BatteryEncoding::Coarse25Steps, "ASUS ROG Chakram (USB)", IconType::Mouse, 0x00, 0x0000};
    default:
        return {};
    }
}

std::optional<DeviceReading> parseBatteryResponse(std::span<const uint8_t> resp,
                                                  BatteryEncoding encoding) {
    if (encoding == BatteryEncoding::Unknown) {
        return std::nullopt;
    }

    // Handle both report-ID-prefixed frames ([1]=0x12, [2]=0x07, [5]=level, [10]=charging)
    // and unprefixed Linux hidraw frames ([0]=0x12, [1]=0x07, [4]=level, [9]=charging).
    size_t offset = 0;
    if (resp.size() >= 11 && resp[1] == 0x12 && resp[2] == 0x07) {
        offset = 1;
    } else if (resp.size() >= 10 && resp[0] == 0x12 && resp[1] == 0x07) {
        offset = 0;
    } else {
        return std::nullopt;
    }

    const uint8_t rawLevel = resp[offset + 4];
    const bool charging = (resp[offset + 9] > 0);

    // Standby/off mouse returns 0% and not charging
    if (rawLevel == 0 && !charging) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }

    int pct = 0;
    if (encoding == BatteryEncoding::Coarse25Steps) {
        if (rawLevel > 4) {
            return std::nullopt;
        }
        pct = static_cast<int>(rawLevel) * 25;
    } else {
        if (rawLevel > 100) {
            return std::nullopt;
        }
        pct = static_cast<int>(rawLevel);
    }

    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

} // namespace asusrog

AsusRogHidProvider::AsusRogHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs)
    : m_transport(std::move(transport))
    , m_readTimeoutMs(readTimeoutMs) {}

QList<DiscoveredDevice> AsusRogHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> nodes = m_transport->enumerateNodes();
    QHash<uint32_t, QList<HidNodeInfo>> grouped;
    for (const HidNodeInfo &node : nodes) {
        const auto spec = asusrog::identifyModel(node.vendorId, node.productId);
        if (spec.encoding == asusrog::BatteryEncoding::Unknown) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        grouped[key].append(node);
    }

    for (auto it = grouped.constBegin(); it != grouped.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto spec = asusrog::identifyModel(vid, pid);

        QList<HidNodeInfo> candidates = it.value();
        std::sort(candidates.begin(), candidates.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
            return asusrog::scoreNode(a, spec) > asusrog::scoreNode(b, spec);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

        DiscoveredDevice dev;
        dev.id = QStringLiteral("asusrog-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = QString::fromUtf8(spec.name);
        dev.icon = spec.icon;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("asusrog:%1:%2").arg(vidHex, pidHex);
        dev.claimedVidPids = {formatVidPidLower(vid, pid)};

        bool anyRw = false;
        for (const HidNodeInfo &n : candidates) {
            if (n.readableWritable) {
                anyRw = true;
                break;
            }
        }

        if (!anyRw) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = IHidTransport::formatUdevHint(vid, pid);
        } else {
            dev.connected = true;
            for (const HidNodeInfo &n : candidates) {
                if (!n.readableWritable) continue;
                if (auto reading = pollModel(spec, n)) {
                    dev.batteryPercent = reading->batteryPercent;
                    break;
                }
            }
        }
        result.append(dev);
    }
    return result;
}

std::optional<DeviceReading> AsusRogHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!asusrog::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }
    const auto spec = asusrog::identifyModel(vid, pid);
    if (spec.encoding == asusrog::BatteryEncoding::Unknown) {
        return std::nullopt;
    }

    QList<HidNodeInfo> candidates;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (node.vendorId == vid && node.productId == pid) {
            candidates.append(node);
        }
    }
    if (candidates.isEmpty()) {
        DeviceReading offline;
        offline.state = DeviceState::Disconnected;
        return offline;
    }

    std::sort(candidates.begin(), candidates.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
        return asusrog::scoreNode(a, spec) > asusrog::scoreNode(b, spec);
    });

    bool anyRw = false;
    std::optional<DeviceReading> fallbackSleeping;
    for (const HidNodeInfo &node : candidates) {
        if (!node.readableWritable) continue;
        anyRw = true;
        if (auto reading = pollModel(spec, node)) {
            if (reading->state != DeviceState::Sleeping) {
                return reading;
            }
            if (!fallbackSleeping.has_value()) {
                fallbackSleeping = reading;
            }
        }
    }

    if (fallbackSleeping.has_value()) {
        return fallbackSleeping;
    }
    if (!anyRw) {
        return std::nullopt;
    }
    DeviceReading slp;
    slp.state = DeviceState::Sleeping;
    return slp;
}

std::optional<DeviceReading> AsusRogHidProvider::pollModel(const asusrog::ModelSpec &spec,
                                                           const HidNodeInfo &node) {
    int err = 0;
    auto handle = m_transport->openNode(node.devPath, &err);
    if (!handle) {
        return std::nullopt;
    }

    std::array<uint8_t, 65> req{};
    req[0] = spec.reportId;
    req[1] = 0x12;
    req[2] = 0x07;

    if (handle->writeReport(req) < 0) {
        return std::nullopt;
    }

    std::array<uint8_t, 65> resp{};
    for (int attempt = 0; attempt < 4; ++attempt) {
        const int n = handle->readReport(resp, m_readTimeoutMs);
        if (n <= 0) {
            return std::nullopt;
        }
        if (auto parsed = asusrog::parseBatteryResponse(
                std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)), spec.encoding)) {
            return parsed;
        }
    }
    return std::nullopt;
}

} // namespace bw
