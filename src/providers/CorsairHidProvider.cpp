#include "providers/CorsairHidProvider.h"

#include <QHash>
#include <algorithm>
#include <array>

namespace bw {

namespace corsair {

namespace {

constexpr uint8_t kBragiGet = 0x02;
constexpr uint8_t kBragiPropBatteryLevel = 0x0F;
constexpr uint8_t kBragiPropBatteryStatus = 0x10;
constexpr uint8_t kBragiTargetSelf = 0x08;
constexpr uint8_t kBragiTargetChild1 = 0x09;
constexpr uint8_t kBragiChargeStateCharging = 0x01;

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "corsair:1b1c:0a64"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("corsair")) {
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
    if (spec.usagePage != 0 && IHidTransport::descriptorHasUsagePage(node.reportDescriptor, spec.usagePage)) {
        score += 60;
    }
    if (spec.reportId != 0 && IHidTransport::descriptorHasReportId(node.reportDescriptor, spec.reportId)) {
        score += 35;
    }
    if (spec.usagePage == 0) {
        if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF42) ||
            IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00)) {
            score += 25;
        }
    }
    return score;
}

} // namespace

ModelSpec identifyModel(uint16_t vid, uint16_t pid) {
    if (vid != kVendorCorsair) {
        return {};
    }
    switch (pid) {
    // --- Legacy Corsair VOID / HS70 headsets (Sapd/HeadsetControl corsair_void_rich.hpp) ---
    case 0x0A38:
        return {DeviceProtocol::VoidLegacy, "Corsair HS70 Wireless", IconType::Headphones, true, 0x0000, 0x00};
    case 0x0A4F:
        return {DeviceProtocol::VoidLegacy, "Corsair HS70 Pro Wireless", IconType::Headphones, true, 0x0000, 0x00};
    case 0x0A55:
    case 0x0A51:
    case 0x0A52:
    case 0x0A56:
        return {DeviceProtocol::VoidLegacy, "Corsair VOID Elite Wireless", IconType::Headphones, true, 0x0000, 0x00};
    case 0x1B27:
    case 0x1B2A:
    case 0x1B23:
    case 0x1B29:
    case 0x0A14:
    case 0x0A16:
    case 0x0A17:
    case 0x0A1A:
    case 0x0A1D:
    case 0x0A2B:
    case 0x0A75:
        return {DeviceProtocol::VoidLegacy, "Corsair VOID Wireless", IconType::Headphones, true, 0x0000, 0x00};

    // --- Corsair Virtuoso XT / SE (Sapd/HeadsetControl corsair_virtuoso_xt.hpp) ---
    case 0x0A64:
        return {DeviceProtocol::VirtuosoBragi, "Corsair Virtuoso XT Wireless", IconType::Headphones, true, 0xFF42, 0x02};
    case 0x0A62:
        return {DeviceProtocol::VirtuosoBragi, "Corsair Virtuoso XT (USB)", IconType::Headphones, false, 0xFF42, 0x02};
    case 0x0A3E:
        return {DeviceProtocol::VirtuosoBragi, "Corsair Virtuoso SE Wireless", IconType::Headphones, true, 0xFF42, 0x02};
    case 0x0A3D:
        return {DeviceProtocol::VirtuosoBragi, "Corsair Virtuoso SE (USB)", IconType::Headphones, false, 0xFF42, 0x02};

    // --- Corsair Bragi V2W headsets (Sapd/HeadsetControl corsair_void_v2w.hpp) ---
    case 0x0A97:
        return {DeviceProtocol::HeadsetBragiV2W, "Corsair HS80 MAX Wireless", IconType::Headphones, true, 0xFF42, 0x00};
    case 0x2A08:
        return {DeviceProtocol::HeadsetBragiV2W, "Corsair VOID Wireless V2", IconType::Headphones, true, 0xFF42, 0x00};
    case 0x2A02:
        return {DeviceProtocol::HeadsetBragiV2W, "Corsair Virtuoso MAX Wireless", IconType::Headphones, true, 0xFF42, 0x00};

    // --- Corsair Slipstream / Bragi wireless mice & keyboards (ckb-next) ---
    case 0x1B66:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Ironclaw RGB Wireless", IconType::Mouse, true, 0xFF42, 0x00};
    case 0x1B4C:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Ironclaw RGB Wireless (USB)", IconType::Mouse, false, 0xFF42, 0x00};
    case 0x1B65:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Harpoon RGB Wireless", IconType::Mouse, true, 0xFF42, 0x00};
    case 0x1B5E:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Harpoon RGB Wireless (USB)", IconType::Mouse, false, 0xFF42, 0x00};
    case 0x1B81:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Dark Core RGB Pro", IconType::Mouse, true, 0xFF42, 0x00};
    case 0x1B80:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Dark Core RGB Pro (USB)", IconType::Mouse, false, 0xFF42, 0x00};
    case 0x1B7F:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Dark Core RGB Pro SE", IconType::Mouse, true, 0xFF42, 0x00};
    case 0x1B7E:
        return {DeviceProtocol::SlipstreamBragi, "Corsair Dark Core RGB Pro SE (USB)", IconType::Mouse, false, 0xFF42, 0x00};
    case 0x1B62:
        return {DeviceProtocol::SlipstreamBragi, "Corsair K57 RGB Wireless", IconType::Keyboard, true, 0xFF42, 0x00};
    case 0x1B6E:
        return {DeviceProtocol::SlipstreamBragi, "Corsair K57 RGB Wireless (USB)", IconType::Keyboard, false, 0xFF42, 0x00};
    default:
        return {};
    }
}

std::optional<DeviceReading> parseVoidLegacyBattery(std::span<const uint8_t> resp) {
    // [0]=0x64 (100), [1]=0x00, [2]=level(0..100)|0x80(mic_up), [3]=0xB1 (177), [4]=status
    // status: 0=disconnected, 1=normal, 2=low, 4/5=charging
    if (resp.size() < 5 || resp[0] != 0x64) {
        return std::nullopt;
    }
    const uint8_t statusByte = resp[4];
    if (statusByte == 0) {
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    const bool charging = (statusByte == 4 || statusByte == 5);
    const int pct = static_cast<int>(resp[2] & 0x7F);
    if (pct > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

std::optional<uint32_t> parseVirtuosoBragiProperty(std::span<const uint8_t> resp,
                                                   uint8_t expectedSource,
                                                   uint8_t expectedCmd) {
    // [0]=0x01 (report IN), [1]=source (0x01 headset / 0x00 self), [2]=cmd echo, [3]=status (0=ok), [4..7]=LE32
    if (resp.size() < 8) {
        return std::nullopt;
    }
    if (resp[0] != 0x01 || resp[1] != expectedSource || resp[2] != expectedCmd) {
        return std::nullopt;
    }
    if (resp[3] != 0x00) {
        return std::nullopt;
    }
    return static_cast<uint32_t>(resp[4]) |
           (static_cast<uint32_t>(resp[5]) << 8) |
           (static_cast<uint32_t>(resp[6]) << 16) |
           (static_cast<uint32_t>(resp[7]) << 24);
}

std::optional<uint16_t> parseBragiV2WBatteryTenths(std::span<const uint8_t> resp) {
    if (resp.size() < 6) {
        return std::nullopt;
    }
    const uint16_t val = static_cast<uint16_t>(resp[4] | (static_cast<uint16_t>(resp[5]) << 8));
    // Valid battery level in tenths of a percent: 10..1000 (1%..100%)
    if (val < 10 || val > 1000) {
        return std::nullopt;
    }
    return val;
}

bool parseBragiV2WCharging(std::span<const uint8_t> resp) {
    // [0]=0x01, [1]=0x01 (relayed from headset), [2]=0x02 (GET echo), [3]=0x00 (OK), [4]=0x01 (charging)
    return resp.size() >= 5 &&
           resp[0] == 0x01 && resp[1] == 0x01 && resp[2] == 0x02 && resp[3] == 0x00 &&
           resp[4] == kBragiChargeStateCharging;
}

std::optional<uint32_t> parseSlipstreamBragiProperty(std::span<const uint8_t> resp) {
    // ckb-next unnumbered report: [0]=source, [1]=cmd(0x02), [2]=error(0=OK), [3..5]=LE24 value
    // Some kernels prepend report ID 0x00/0x01 -> check both offsets safely
    if (resp.size() >= 6 && resp[1] == kBragiGet && resp[2] == 0x00) {
        return static_cast<uint32_t>(resp[3]) |
               (static_cast<uint32_t>(resp[4]) << 8) |
               (static_cast<uint32_t>(resp[5]) << 16);
    }
    if (resp.size() >= 7 && (resp[0] == 0x00 || resp[0] == 0x01) &&
        resp[2] == kBragiGet && resp[3] == 0x00) {
        return static_cast<uint32_t>(resp[4]) |
               (static_cast<uint32_t>(resp[5]) << 8) |
               (static_cast<uint32_t>(resp[6]) << 16);
    }
    return std::nullopt;
}

} // namespace corsair

CorsairHidProvider::CorsairHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs)
    : m_transport(std::move(transport))
    , m_readTimeoutMs(readTimeoutMs) {}

QList<DiscoveredDevice> CorsairHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> nodes = m_transport->enumerateNodes();
    QHash<uint32_t, QList<HidNodeInfo>> grouped;
    for (const HidNodeInfo &node : nodes) {
        const auto spec = corsair::identifyModel(node.vendorId, node.productId);
        if (spec.protocol == corsair::DeviceProtocol::Unknown) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        grouped[key].append(node);
    }

    for (auto it = grouped.constBegin(); it != grouped.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto spec = corsair::identifyModel(vid, pid);

        QList<HidNodeInfo> candidates = it.value();
        std::sort(candidates.begin(), candidates.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
            return corsair::scoreNode(a, spec) > corsair::scoreNode(b, spec);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

        DiscoveredDevice dev;
        dev.id = QStringLiteral("corsair-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = QString::fromUtf8(spec.name);
        dev.icon = spec.icon;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("corsair:%1:%2").arg(vidHex, pidHex);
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

std::optional<DeviceReading> CorsairHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!corsair::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }
    const auto spec = corsair::identifyModel(vid, pid);
    if (spec.protocol == corsair::DeviceProtocol::Unknown) {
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
        return corsair::scoreNode(a, spec) > corsair::scoreNode(b, spec);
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

std::optional<DeviceReading> CorsairHidProvider::pollModel(const corsair::ModelSpec &spec,
                                                           const HidNodeInfo &node) {
    int err = 0;
    auto handle = m_transport->openNode(node.devPath, &err);
    if (!handle) {
        return std::nullopt;
    }

    switch (spec.protocol) {
    case corsair::DeviceProtocol::VoidLegacy: {
        const std::array<uint8_t, 2> req{0xC9, 0x64};
        if (handle->writeReport(req) < 0) {
            return std::nullopt;
        }
        std::array<uint8_t, 16> resp{};
        const int n = handle->readReport(resp, m_readTimeoutMs);
        if (n <= 0) return std::nullopt;
        return corsair::parseVoidLegacyBattery(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case corsair::DeviceProtocol::VirtuosoBragi:
        return pollVirtuosoBragi(spec, *handle);
    case corsair::DeviceProtocol::HeadsetBragiV2W:
        return pollHeadsetBragiV2W(*handle);
    case corsair::DeviceProtocol::SlipstreamBragi:
        return pollSlipstreamBragi(spec, *handle);
    case corsair::DeviceProtocol::Unknown:
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<DeviceReading> CorsairHidProvider::pollVirtuosoBragi(const corsair::ModelSpec &spec,
                                                                   IHidHandle &handle) {
    auto readProp = [&](uint8_t target, uint8_t prop) -> std::optional<uint32_t> {
        std::array<uint8_t, 64> req{};
        req[0] = 0x02; // Report ID OUT
        req[1] = target;
        req[2] = corsair::kBragiGet;
        req[3] = prop;
        if (handle.writeReport(req) < 0) {
            return std::nullopt;
        }
        const uint8_t expectedSrc = (target == corsair::kBragiTargetSelf) ? 0x00 : 0x01;
        std::array<uint8_t, 64> resp{};
        for (int attempt = 0; attempt < 6; ++attempt) {
            const int n = handle.readReport(resp, m_readTimeoutMs);
            if (n <= 0) return std::nullopt;
            // Skip unsolicited volume reports (report ID 0x0E)
            if (resp[0] != 0x01) continue;
            return corsair::parseVirtuosoBragiProperty(
                std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)),
                expectedSrc, corsair::kBragiGet);
        }
        return std::nullopt;
    };

    const uint8_t primaryTarget = spec.isWirelessReceiver ? corsair::kBragiTargetChild1 : corsair::kBragiTargetSelf;
    const uint8_t altTarget = spec.isWirelessReceiver ? corsair::kBragiTargetSelf : corsair::kBragiTargetChild1;

    uint8_t activeTarget = primaryTarget;
    auto levelOpt = readProp(primaryTarget, corsair::kBragiPropBatteryLevel);
    if (!levelOpt.has_value()) {
        levelOpt = readProp(altTarget, corsair::kBragiPropBatteryLevel);
        activeTarget = altTarget;
    }
    if (!levelOpt.has_value()) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }
    if (*levelOpt > 1000) {
        return std::nullopt;
    }

    bool charging = false;
    if (auto chargeOpt = readProp(activeTarget, corsair::kBragiPropBatteryStatus)) {
        charging = (*chargeOpt == corsair::kBragiChargeStateCharging);
    }

    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = static_cast<int>(*levelOpt / 10);
    return r;
}

std::optional<DeviceReading> CorsairHidProvider::pollHeadsetBragiV2W(IHidHandle &handle) {
    // Minimal wake probe (matches HeadsetControl corsair_void_v2w.hpp)
    std::array<uint8_t, 65> wakeReq{};
    wakeReq[0] = 0x00;
    wakeReq[1] = 0x02;
    wakeReq[2] = corsair::kBragiTargetSelf;
    wakeReq[3] = corsair::kBragiGet;
    wakeReq[4] = 0x13;
    (void)handle.writeReport(wakeReq);
    std::array<uint8_t, 64> drain{};
    (void)handle.readReport(drain, 60);

    std::array<uint8_t, 65> battReq{};
    battReq[0] = 0x00;
    battReq[1] = 0x02;
    battReq[2] = corsair::kBragiTargetChild1;
    battReq[3] = corsair::kBragiGet;
    battReq[4] = corsair::kBragiPropBatteryLevel;

    std::optional<uint16_t> tenths;
    std::array<uint8_t, 64> resp{};
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (handle.writeReport(battReq) < 0) {
            return std::nullopt;
        }
        const int n = handle.readReport(resp, m_readTimeoutMs);
        if (n <= 0) {
            break;
        }
        tenths = corsair::parseBragiV2WBatteryTenths(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
        if (tenths.has_value()) {
            break;
        }
    }
    if (!tenths.has_value()) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }

    bool charging = false;
    std::array<uint8_t, 65> chgReq{};
    chgReq[0] = 0x00;
    chgReq[1] = 0x02;
    chgReq[2] = corsair::kBragiTargetChild1;
    chgReq[3] = corsair::kBragiGet;
    chgReq[4] = corsair::kBragiPropBatteryStatus;
    if (handle.writeReport(chgReq) >= 0) {
        const int n = handle.readReport(resp, m_readTimeoutMs);
        if (n > 0) {
            charging = corsair::parseBragiV2WCharging(
                std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
        }
    }

    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = static_cast<int>(*tenths / 10);
    return r;
}

std::optional<DeviceReading> CorsairHidProvider::pollSlipstreamBragi(const corsair::ModelSpec &spec,
                                                                     IHidHandle &handle) {
    auto readProp = [&](uint8_t target, uint8_t prop) -> std::optional<uint32_t> {
        std::array<uint8_t, 65> req{};
        req[0] = 0x00;
        req[1] = target;
        req[2] = corsair::kBragiGet;
        req[3] = prop;
        if (handle.writeReport(req) < 0) {
            return std::nullopt;
        }
        std::array<uint8_t, 64> resp{};
        const int n = handle.readReport(resp, m_readTimeoutMs);
        if (n <= 0) return std::nullopt;
        return corsair::parseSlipstreamBragiProperty(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    };

    const uint8_t primaryTarget = spec.isWirelessReceiver ? corsair::kBragiTargetChild1 : corsair::kBragiTargetSelf;
    const uint8_t altTarget = spec.isWirelessReceiver ? corsair::kBragiTargetSelf : corsair::kBragiTargetChild1;

    uint8_t activeTarget = primaryTarget;
    auto levelOpt = readProp(primaryTarget, corsair::kBragiPropBatteryLevel);
    if (!levelOpt.has_value()) {
        levelOpt = readProp(altTarget, corsair::kBragiPropBatteryLevel);
        activeTarget = altTarget;
    }
    if (!levelOpt.has_value()) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }
    if (*levelOpt > 1000) {
        return std::nullopt;
    }

    bool charging = false;
    if (auto chargeOpt = readProp(activeTarget, corsair::kBragiPropBatteryStatus)) {
        charging = (*chargeOpt == corsair::kBragiChargeStateCharging);
    }

    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = static_cast<int>(*levelOpt / 10);
    return r;
}

} // namespace bw
