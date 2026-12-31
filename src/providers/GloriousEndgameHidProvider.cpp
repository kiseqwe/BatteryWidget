#include "providers/GloriousEndgameHidProvider.h"

#include <QHash>
#include <algorithm>
#include <chrono>
#include <thread>

namespace bw {

namespace gloriousegg {

namespace {

constexpr uint8_t kGloriousBatteryCmd = 0x83;
constexpr uint8_t kGloriousLinkAwake = 0xA1;
constexpr uint8_t kGloriousLinkWaking = 0xA2;
constexpr uint8_t kGloriousLinkAsleep = 0xA4;

constexpr uint8_t kEggFeatureReportId = 0x08;
constexpr uint8_t kEggInputReportId = 0x09;
constexpr uint8_t kEggOpBattery = 0x04;

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "gloriousegg:258a:2022" or "gloriousegg:3367:1961"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("gloriousegg")) {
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
    if (spec.protocol == DeviceProtocol::EndgameGear17B &&
        IHidTransport::descriptorHasReportId(node.reportDescriptor, kEggInputReportId)) {
        score += 30;
    }
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00) ||
        IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF02) ||
        IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFFFF)) {
        score += 25;
    }
    return score;
}

} // namespace

ModelSpec identifyModel(uint16_t vid, uint16_t pid) {
    if (vid == kVendorGlorious) {
        switch (pid) {
        case 0x2022:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model O Wireless", IconType::Mouse, 0x00};
        case 0x2011:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model O Wireless (USB)", IconType::Mouse, 0x00};
        case 0x2023:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model D Wireless", IconType::Mouse, 0x00};
        case 0x2012:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model D Wireless (USB)", IconType::Mouse, 0x00};
        case 0x2024:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model O- Wireless", IconType::Mouse, 0x00};
        case 0x2013:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model O- Wireless (USB)", IconType::Mouse, 0x00};
        case 0x2025:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model D- Wireless", IconType::Mouse, 0x00};
        case 0x2014:
            return {DeviceProtocol::GloriousFeature83, "Glorious Model D- Wireless (USB)", IconType::Mouse, 0x00};
        default:
            return {};
        }
    }
    if (vid == kVendorEndgameGear) {
        switch (pid) {
        case 0x1961:
            return {DeviceProtocol::EndgameGear17B, "Endgame Gear XM2we", IconType::Mouse, kEggFeatureReportId};
        case 0x1960:
            return {DeviceProtocol::EndgameGear17B, "Endgame Gear XM2we (USB)", IconType::Mouse, kEggFeatureReportId};
        case 0x1963:
            return {DeviceProtocol::EndgameGear17B, "Endgame Gear OP1we", IconType::Mouse, kEggFeatureReportId};
        case 0x1962:
            return {DeviceProtocol::EndgameGear17B, "Endgame Gear OP1we (USB)", IconType::Mouse, kEggFeatureReportId};
        default:
            return {};
        }
    }
    return {};
}

std::array<uint8_t, 65> buildGloriousBatteryRequest() {
    std::array<uint8_t, 65> req{};
    req[0] = 0x00;
    req[1] = 0x00;
    req[2] = 0x00;
    req[3] = 0x02;
    req[4] = 0x02;
    req[5] = 0x00;
    req[6] = kGloriousBatteryCmd;
    return req;
}

std::optional<DeviceReading> parseGloriousBatteryResponse(std::span<const uint8_t> resp) {
    // Verified against Ryu-CZ/hid-glorious-battery:
    // [0]=0x00, [1]=link state (0xA1 awake / 0xA2 waking / 0xA4 asleep),
    // [6]=0x83 cmd echo, [7]=charge flag, [8]=battery percent (0..100)
    if (resp.size() < 9 || resp[0] != 0x00) {
        return std::nullopt;
    }
    if (resp[1] == kGloriousLinkAsleep || resp[1] == kGloriousLinkWaking) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }
    if (resp[1] != kGloriousLinkAwake || resp[6] != kGloriousBatteryCmd || resp[8] > 100) {
        return std::nullopt;
    }

    const int pct = static_cast<int>(resp[8]);
    const bool charging = (resp[7] != 0);

    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

std::array<uint8_t, 17> buildEndgameGearRequest(uint8_t opcode) {
    // Verified against okms/xm2we-linux/PROTOCOL.md:
    // [0]=0x08, [1]=opcode, [2]=0, [3..4]=addr BE16, [5]=dlen, [6..15]=data, [16]=(0x55 - sum(0..15)) & 0xFF
    std::array<uint8_t, 17> pkt{};
    pkt[0] = kEggFeatureReportId;
    pkt[1] = opcode;
    uint8_t sum = 0;
    for (size_t i = 0; i < 16; ++i) {
        sum = static_cast<uint8_t>(sum + pkt[i]);
    }
    pkt[16] = static_cast<uint8_t>(0x55 - sum);
    return pkt;
}

std::optional<DeviceReading> parseEndgameGearBatteryResponse(std::span<const uint8_t> resp) {
    // Reply arrives as Input Report 0x09 (17 bytes):
    // [0]=0x09, [1]=0x04 (battery echo), [6]=percent(0..100), [7]=charging(0/1), sum(0..16)&0xFF == 0x55
    if (resp.size() < 17 || resp[0] != kEggInputReportId || resp[1] != kEggOpBattery) {
        return std::nullopt;
    }
    uint8_t sum = 0;
    for (size_t i = 0; i < 17; ++i) {
        sum = static_cast<uint8_t>(sum + resp[i]);
    }
    if (sum != 0x55) {
        return std::nullopt;
    }
    if (resp[6] > 100) {
        return std::nullopt;
    }
    const int pct = static_cast<int>(resp[6]);
    const bool charging = (resp[7] != 0);

    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

} // namespace gloriousegg

GloriousEndgameHidProvider::GloriousEndgameHidProvider(std::shared_ptr<IHidTransport> transport,
                                                       int gloriousDelayMs,
                                                       int readTimeoutMs)
    : m_transport(std::move(transport))
    , m_gloriousDelayMs(gloriousDelayMs)
    , m_readTimeoutMs(readTimeoutMs) {}

QList<DiscoveredDevice> GloriousEndgameHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> nodes = m_transport->enumerateNodes();
    QHash<uint32_t, QList<HidNodeInfo>> grouped;
    for (const HidNodeInfo &node : nodes) {
        const auto spec = gloriousegg::identifyModel(node.vendorId, node.productId);
        if (spec.protocol == gloriousegg::DeviceProtocol::Unknown) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        grouped[key].append(node);
    }

    for (auto it = grouped.constBegin(); it != grouped.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto spec = gloriousegg::identifyModel(vid, pid);

        QList<HidNodeInfo> candidates = it.value();
        std::sort(candidates.begin(), candidates.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
            return gloriousegg::scoreNode(a, spec) > gloriousegg::scoreNode(b, spec);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

        DiscoveredDevice dev;
        dev.id = QStringLiteral("gloriousegg-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = QString::fromUtf8(spec.name);
        dev.icon = spec.icon;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("gloriousegg:%1:%2").arg(vidHex, pidHex);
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

std::optional<DeviceReading> GloriousEndgameHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!gloriousegg::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }
    const auto spec = gloriousegg::identifyModel(vid, pid);
    if (spec.protocol == gloriousegg::DeviceProtocol::Unknown) {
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
        return gloriousegg::scoreNode(a, spec) > gloriousegg::scoreNode(b, spec);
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

std::optional<DeviceReading> GloriousEndgameHidProvider::pollModel(const gloriousegg::ModelSpec &spec,
                                                                   const HidNodeInfo &node) {
    int err = 0;
    auto handle = m_transport->openNode(node.devPath, &err);
    if (!handle) {
        return std::nullopt;
    }

    switch (spec.protocol) {
    case gloriousegg::DeviceProtocol::GloriousFeature83: {
        const auto req = gloriousegg::buildGloriousBatteryRequest();
        if (handle->sendFeatureReport(req) < 0) {
            return std::nullopt;
        }
        if (m_gloriousDelayMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_gloriousDelayMs));
        }
        std::array<uint8_t, 65> resp{};
        resp[0] = 0x00;
        const int n = handle->getFeatureReport(resp);
        if (n <= 0) {
            return std::nullopt;
        }
        return gloriousegg::parseGloriousBatteryResponse(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case gloriousegg::DeviceProtocol::EndgameGear17B: {
        // Read battery (0x04) before link state — USB-C insertion briefly drops link while 0x04 stays valid.
        const auto req = gloriousegg::buildEndgameGearRequest(gloriousegg::kEggOpBattery);
        if (handle->sendFeatureReport(req) < 0) {
            return std::nullopt;
        }
        std::array<uint8_t, 64> resp{};
        for (int attempt = 0; attempt < 6; ++attempt) {
            const int n = handle->readReport(resp, m_readTimeoutMs);
            if (n <= 0) {
                return std::nullopt;
            }
            if (auto parsed = gloriousegg::parseEndgameGearBatteryResponse(
                    std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)))) {
                return parsed;
            }
        }
        return std::nullopt;
    }
    case gloriousegg::DeviceProtocol::Unknown:
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace bw
