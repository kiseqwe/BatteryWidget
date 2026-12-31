#include "providers/SteelSeriesHidProvider.h"

#include <QHash>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>

namespace bw {

namespace steelseries {

namespace {

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "steelseries:1038:2202"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("steelseries")) {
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

int mapRangePercent(int value, int inMin, int inMax) {
    if (inMax <= inMin) {
        return 0;
    }
    const int clamped = std::clamp(value, inMin, inMax);
    const double ratio = static_cast<double>(clamped - inMin) / static_cast<double>(inMax - inMin);
    return std::clamp<int>(static_cast<int>(std::lround(ratio * 100.0)), 0, 100);
}

int scoreNode(const HidNodeInfo &node, const ModelSpec &spec) {
    int score = 0;
    if (node.readableWritable) score += 100;
    if (spec.usagePage != 0 && IHidTransport::descriptorHasUsagePage(node.reportDescriptor, spec.usagePage)) {
        score += 60;
    }
    if (spec.reportId != 0 && IHidTransport::descriptorHasReportId(node.reportDescriptor, spec.reportId)) {
        score += 30;
    }
    // Prefer vendor-defined HID pages for SteelSeries mice/headsets when no explicit page is set
    if (spec.usagePage == 0) {
        if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFFC0) ||
            IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF43) ||
            IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00)) {
            score += 25;
        }
    }
    return score;
}

} // namespace

ModelSpec identifyModel(uint16_t vid, uint16_t pid) {
    if (vid != kVendorSteelSeries) {
        return {};
    }
    switch (pid) {
    // --- Headsets (Sapd/HeadsetControl) ---
    case 0x12B3:
        return {DeviceProtocol::Arctis1Family, "SteelSeries Arctis 1 Wireless", IconType::Headphones, 0xFF43, 0x06};
    case 0x12B6:
        return {DeviceProtocol::Arctis1Family, "SteelSeries Arctis 1 Wireless Xbox", IconType::Headphones, 0xFF43, 0x06};
    case 0x12D5:
        return {DeviceProtocol::Arctis1Family, "SteelSeries Arctis 7P", IconType::Headphones, 0xFF43, 0x06};
    case 0x12D7:
        return {DeviceProtocol::Arctis1Family, "SteelSeries Arctis 7X", IconType::Headphones, 0xFF43, 0x06};

    case 0x1260:
        return {DeviceProtocol::Arctis7Family, "SteelSeries Arctis 7", IconType::Headphones, 0xFF43, 0x06};
    case 0x12AD:
        return {DeviceProtocol::Arctis7Family, "SteelSeries Arctis 7 (2019)", IconType::Headphones, 0xFF43, 0x06};
    case 0x1252:
        return {DeviceProtocol::Arctis7Family, "SteelSeries Arctis Pro", IconType::Headphones, 0xFF43, 0x06};

    case 0x12C2:
    case 0x12C4:
        return {DeviceProtocol::Arctis9Family, "SteelSeries Arctis 9", IconType::Headphones, 0x0000, 0x00};

    case 0x1290:
        return {DeviceProtocol::ArctisProWireless, "SteelSeries Arctis Pro Wireless", IconType::Headphones, 0x0000, 0x00};

    case 0x220E:
        return {DeviceProtocol::Arctis7Plus, "SteelSeries Arctis 7+", IconType::Headphones, 0xFFC0, 0x00};
    case 0x2212:
        return {DeviceProtocol::Arctis7Plus, "SteelSeries Arctis 7+ PS5", IconType::Headphones, 0xFFC0, 0x00};
    case 0x2216:
        return {DeviceProtocol::Arctis7Plus, "SteelSeries Arctis 7+ Xbox", IconType::Headphones, 0xFFC0, 0x00};
    case 0x2236:
        return {DeviceProtocol::Arctis7Plus, "SteelSeries Arctis 7+ Destiny", IconType::Headphones, 0xFFC0, 0x00};

    case 0x2232:
        return {DeviceProtocol::ArctisNova5Family, "SteelSeries Arctis Nova 5", IconType::Headphones, 0xFFC0, 0x00};
    case 0x2253:
        return {DeviceProtocol::ArctisNova5Family, "SteelSeries Arctis Nova 5X", IconType::Headphones, 0xFFC0, 0x00};
    case 0x2269:
        return {DeviceProtocol::ArctisNova5Family, "SteelSeries Arctis Nova 3P Wireless", IconType::Headphones, 0xFFC0, 0x00};
    case 0x226D:
        return {DeviceProtocol::ArctisNova5Family, "SteelSeries Arctis Nova 3X Wireless", IconType::Headphones, 0xFFC0, 0x00};

    case 0x2202:
        return {DeviceProtocol::ArctisNova7Discrete, "SteelSeries Arctis Nova 7", IconType::Headphones, 0xFFC0, 0x00};
    case 0x2206:
    case 0x22A4:
        return {DeviceProtocol::ArctisNova7Discrete, "SteelSeries Arctis Nova 7X", IconType::Headphones, 0xFFC0, 0x00};
    case 0x220A:
        return {DeviceProtocol::ArctisNova7Discrete, "SteelSeries Arctis Nova 7P", IconType::Headphones, 0xFFC0, 0x00};
    case 0x223A:
        return {DeviceProtocol::ArctisNova7Discrete, "SteelSeries Arctis Nova 7 Diablo IV", IconType::Headphones, 0xFFC0, 0x00};
    case 0x227A:
        return {DeviceProtocol::ArctisNova7Discrete, "SteelSeries Arctis Nova 7 WoW", IconType::Headphones, 0xFFC0, 0x00};

    case 0x22A1:
    case 0x227E:
        return {DeviceProtocol::ArctisNova7Percent, "SteelSeries Arctis Nova 7 Gen 2", IconType::Headphones, 0xFFC0, 0x00};
    case 0x2258:
    case 0x229E:
    case 0x22AD:
    case 0x22A5:
        return {DeviceProtocol::ArctisNova7Percent, "SteelSeries Arctis Nova 7X Gen 2", IconType::Headphones, 0xFFC0, 0x00};
    case 0x22A7:
    case 0x2298:
        return {DeviceProtocol::ArctisNova7Percent, "SteelSeries Arctis Nova 7P Gen 2", IconType::Headphones, 0xFFC0, 0x00};
    case 0x22A9:
        return {DeviceProtocol::ArctisNova7Percent, "SteelSeries Arctis Nova 7 Diablo IV", IconType::Headphones, 0xFFC0, 0x00};

    case 0x12E0:
        return {DeviceProtocol::ArctisNovaPro, "SteelSeries Arctis Nova Pro Wireless", IconType::Headphones, 0x0000, 0x06};
    case 0x12E5:
        return {DeviceProtocol::ArctisNovaPro, "SteelSeries Arctis Nova Pro Wireless X", IconType::Headphones, 0x0000, 0x06};
    case 0x2290:
        return {DeviceProtocol::ArctisNovaProOmni, "SteelSeries Arctis Nova Pro Omni", IconType::Headphones, 0x0000, 0x01};

    // --- Mice (flozz/rivalcfg) ---
    case 0x1838:
    case 0x1878:
        return {DeviceProtocol::MouseQuantumWireless, "SteelSeries Aerox 3 Wireless", IconType::Mouse, 0x0000, 0x00};
    case 0x183A:
    case 0x187A:
        return {DeviceProtocol::MouseQuantumWired, "SteelSeries Aerox 3 Wireless (USB)", IconType::Mouse, 0x0000, 0x00};
    case 0x1852:
    case 0x185C:
    case 0x1860:
        return {DeviceProtocol::MouseQuantumWireless, "SteelSeries Aerox 5 Wireless", IconType::Mouse, 0x0000, 0x00};
    case 0x1854:
    case 0x185E:
    case 0x1862:
        return {DeviceProtocol::MouseQuantumWired, "SteelSeries Aerox 5 Wireless (USB)", IconType::Mouse, 0x0000, 0x00};
    case 0x1858:
    case 0x1874:
        return {DeviceProtocol::MouseQuantumWireless, "SteelSeries Aerox 9 Wireless", IconType::Mouse, 0x0000, 0x00};
    case 0x185A:
    case 0x1876:
        return {DeviceProtocol::MouseQuantumWired, "SteelSeries Aerox 9 Wireless (USB)", IconType::Mouse, 0x0000, 0x00};
    case 0x1840:
        return {DeviceProtocol::MouseQuantumWireless, "SteelSeries Prime Wireless", IconType::Mouse, 0x0000, 0x00};
    case 0x1842:
        return {DeviceProtocol::MouseQuantumWired, "SteelSeries Prime Wireless (USB)", IconType::Mouse, 0x0000, 0x00};
    case 0x1848:
        return {DeviceProtocol::MouseQuantumWireless, "SteelSeries Prime Mini Wireless", IconType::Mouse, 0x0000, 0x00};
    case 0x184A:
        return {DeviceProtocol::MouseQuantumWired, "SteelSeries Prime Mini Wireless (USB)", IconType::Mouse, 0x0000, 0x00};

    case 0x1830:
        return {DeviceProtocol::MouseRivalWireless, "SteelSeries Rival 3 Wireless", IconType::Mouse, 0x0000, 0x00};
    case 0x1872:
        return {DeviceProtocol::MouseRivalWireless, "SteelSeries Rival 3 Wireless Gen 2", IconType::Mouse, 0x0000, 0x00};
    case 0x1726:
        return {DeviceProtocol::MouseRivalWireless, "SteelSeries Rival 650 Wireless", IconType::Mouse, 0x0000, 0x00};
    case 0x172B:
        return {DeviceProtocol::MouseRivalWireless, "SteelSeries Rival 650 Wireless (USB)", IconType::Mouse, 0x0000, 0x00};
    default:
        return {};
    }
}

std::optional<DeviceReading> parseArctis1Battery(std::span<const uint8_t> resp) {
    if (resp.size() < 4) {
        return std::nullopt;
    }
    if (resp[2] == 0x01) {
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    if (resp[3] > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = DeviceState::Active;
    r.batteryPercent = static_cast<int>(resp[3]);
    r.chargingStateKnown = false;
    return r;
}

std::optional<DeviceReading> parseArctis7Battery(std::span<const uint8_t> resp) {
    if (resp.size() < 3) {
        return std::nullopt;
    }
    if (resp[2] > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = DeviceState::Active;
    r.batteryPercent = static_cast<int>(resp[2]);
    r.chargingStateKnown = false;
    return r;
}

std::optional<DeviceReading> parseArctis9Battery(std::span<const uint8_t> resp) {
    if (resp.size() < 5) {
        return std::nullopt;
    }
    constexpr int kMin = 0x64;
    constexpr int kMax = 0x9A;
    if (resp[3] == 0x00) {
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    DeviceReading r;
    r.state = (resp[4] == 0x01) ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = mapRangePercent(resp[3], kMin, kMax);
    return r;
}

std::optional<DeviceReading> parseArctisProWirelessBattery(std::span<const uint8_t> statusResp,
                                                           std::span<const uint8_t> battResp) {
    if (statusResp.empty()) {
        return std::nullopt;
    }
    if (statusResp[0] == 0x02) { // HEADSET_OFFLINE
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    if (battResp.empty() || battResp[0] > 4) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = DeviceState::Active;
    r.batteryPercent = mapRangePercent(battResp[0], 0, 4);
    r.chargingStateKnown = false;
    return r;
}

std::optional<DeviceReading> parseArctis7PlusBattery(std::span<const uint8_t> resp) {
    if (resp.size() < 4) {
        return std::nullopt;
    }
    if (resp[1] == 0x01) { // HEADSET_OFFLINE
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    DeviceReading r;
    r.state = (resp[3] == 0x01) ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = mapRangePercent(resp[2], 0, 4);
    return r;
}

std::optional<DeviceReading> parseArctisNova5Battery(std::span<const uint8_t> resp) {
    if (resp.size() < 5) {
        return std::nullopt;
    }
    if (resp[1] == 0x02) { // HEADSET_OFFLINE
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    if (resp[3] > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = (resp[4] == 0x01) ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = static_cast<int>(resp[3]);
    return r;
}

std::optional<DeviceReading> parseArctisNova7Battery(std::span<const uint8_t> resp, bool directPercent) {
    if (resp.size() < 4) {
        return std::nullopt;
    }
    if (resp[3] == 0x00) { // HEADSET_OFFLINE
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    const bool charging = (resp[3] == 0x01 || resp[3] == 0x02);
    int pct = 0;
    if (directPercent) {
        if (resp[2] > 100) {
            return std::nullopt;
        }
        pct = static_cast<int>(resp[2]);
    } else {
        pct = mapRangePercent(resp[2], 0, 4);
    }
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

std::optional<DeviceReading> parseArctisNovaProBattery(std::span<const uint8_t> resp) {
    if (resp.size() < 16) {
        return std::nullopt;
    }
    const uint8_t statusByte = resp[15];
    if (statusByte == 0x01) { // HEADSET_OFFLINE
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    DeviceReading r;
    r.state = (statusByte == 0x02) ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = mapRangePercent(resp[6], 0, 8);
    return r;
}

std::optional<DeviceReading> parseArctisNovaProOmniBattery(std::span<const uint8_t> resp) {
    if (resp.size() < 16 || resp[0] != 0x01 || resp[1] != 0xB0) {
        return std::nullopt;
    }
    const uint8_t statusByte = resp[15];
    if (statusByte == 0x01) {
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    if (resp[6] > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = (statusByte == 0x02) ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = static_cast<int>(resp[6]);
    return r;
}

std::optional<DeviceReading> parseQuantumMouseBattery(std::span<const uint8_t> resp) {
    if (resp.size() < 2) {
        return std::nullopt;
    }
    const bool charging = (resp[1] & 0x80) != 0;
    const int raw = static_cast<int>(resp[1] & 0x7F);
    if (raw == 0) {
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    const int pct = (raw - 1) * 5;
    if (pct < 0 || pct > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

std::optional<DeviceReading> parseRivalMouseBattery(std::span<const uint8_t> resp) {
    if (resp.size() < 3) {
        return std::nullopt;
    }
    const int pct = static_cast<int>(resp[0]);
    if (pct > 100) {
        return std::nullopt;
    }
    const bool charging = (resp[2] != 0);
    if (pct == 0 && !charging) {
        DeviceReading r;
        r.state = DeviceState::Sleeping;
        return r;
    }
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

} // namespace steelseries

SteelSeriesHidProvider::SteelSeriesHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs)
    : m_transport(std::move(transport))
    , m_readTimeoutMs(readTimeoutMs) {}

QList<DiscoveredDevice> SteelSeriesHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> nodes = m_transport->enumerateNodes();
    QHash<uint32_t, QList<HidNodeInfo>> grouped;
    for (const HidNodeInfo &node : nodes) {
        const auto spec = steelseries::identifyModel(node.vendorId, node.productId);
        if (spec.protocol == steelseries::DeviceProtocol::Unknown) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        grouped[key].append(node);
    }

    for (auto it = grouped.constBegin(); it != grouped.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto spec = steelseries::identifyModel(vid, pid);

        QList<HidNodeInfo> candidates = it.value();
        std::sort(candidates.begin(), candidates.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
            return steelseries::scoreNode(a, spec) > steelseries::scoreNode(b, spec);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

        DiscoveredDevice dev;
        dev.id = QStringLiteral("steelseries-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = QString::fromUtf8(spec.name);
        dev.icon = spec.icon;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("steelseries:%1:%2").arg(vidHex, pidHex);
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

std::optional<DeviceReading> SteelSeriesHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!steelseries::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }
    const auto spec = steelseries::identifyModel(vid, pid);
    if (spec.protocol == steelseries::DeviceProtocol::Unknown) {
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
        return steelseries::scoreNode(a, spec) > steelseries::scoreNode(b, spec);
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

std::optional<DeviceReading> SteelSeriesHidProvider::pollModel(const steelseries::ModelSpec &spec,
                                                               const HidNodeInfo &node) {
    int err = 0;
    auto handle = m_transport->openNode(node.devPath, &err);
    if (!handle) {
        return std::nullopt;
    }

    auto writeAndRead = [&](std::span<const uint8_t> req, std::span<uint8_t> resp) -> int {
        if (handle->writeReport(req) < 0) {
            return -1;
        }
        return handle->readReport(resp, m_readTimeoutMs);
    };

    switch (spec.protocol) {
    case steelseries::DeviceProtocol::Arctis1Family: {
        std::array<uint8_t, 31> req{};
        req[0] = 0x06;
        req[1] = 0x12;
        std::array<uint8_t, 32> resp{};
        const int n = writeAndRead(req, resp);
        if (n <= 0) return std::nullopt;
        return steelseries::parseArctis1Battery(std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case steelseries::DeviceProtocol::Arctis7Family: {
        std::array<uint8_t, 31> req{};
        req[0] = 0x06;
        req[1] = 0x18;
        std::array<uint8_t, 32> resp{};
        const int n = writeAndRead(req, resp);
        if (n <= 0) return std::nullopt;
        return steelseries::parseArctis7Battery(std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case steelseries::DeviceProtocol::Arctis9Family: {
        std::array<uint8_t, 31> req{};
        req[0] = 0x00;
        req[1] = 0x20;
        std::array<uint8_t, 32> resp{};
        const int n = writeAndRead(req, resp);
        if (n <= 0) return std::nullopt;
        return steelseries::parseArctis9Battery(std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case steelseries::DeviceProtocol::ArctisProWireless: {
        std::array<uint8_t, 31> statusReq{};
        statusReq[0] = 0x41;
        statusReq[1] = 0xAA;
        std::array<uint8_t, 8> statusResp{};
        const int sn = writeAndRead(statusReq, statusResp);
        if (sn <= 0) return std::nullopt;
        if (statusResp[0] == 0x02) {
            return steelseries::parseArctisProWirelessBattery(
                std::span<const uint8_t>(statusResp.data(), static_cast<size_t>(sn)), {});
        }
        std::array<uint8_t, 31> battReq{};
        battReq[0] = 0x40;
        battReq[1] = 0xAA;
        std::array<uint8_t, 8> battResp{};
        const int bn = writeAndRead(battReq, battResp);
        if (bn <= 0) return std::nullopt;
        return steelseries::parseArctisProWirelessBattery(
            std::span<const uint8_t>(statusResp.data(), static_cast<size_t>(sn)),
            std::span<const uint8_t>(battResp.data(), static_cast<size_t>(bn)));
    }
    case steelseries::DeviceProtocol::Arctis7Plus:
    case steelseries::DeviceProtocol::ArctisNova5Family:
    case steelseries::DeviceProtocol::ArctisNova7Discrete:
    case steelseries::DeviceProtocol::ArctisNova7Percent: {
        std::array<uint8_t, 64> req{};
        req[0] = 0x00;
        req[1] = 0xB0;
        std::array<uint8_t, 128> resp{};
        const int n = writeAndRead(req, resp);
        if (n <= 0) return std::nullopt;
        const auto span = std::span<const uint8_t>(resp.data(), static_cast<size_t>(n));
        if (spec.protocol == steelseries::DeviceProtocol::Arctis7Plus) {
            return steelseries::parseArctis7PlusBattery(span);
        }
        if (spec.protocol == steelseries::DeviceProtocol::ArctisNova5Family) {
            return steelseries::parseArctisNova5Battery(span);
        }
        return steelseries::parseArctisNova7Battery(
            span, spec.protocol == steelseries::DeviceProtocol::ArctisNova7Percent);
    }
    case steelseries::DeviceProtocol::ArctisNovaPro: {
        std::array<uint8_t, 31> req{};
        req[0] = 0x06;
        req[1] = 0xB0;
        std::array<uint8_t, 128> resp{};
        const int n = writeAndRead(req, resp);
        if (n <= 0) return std::nullopt;
        return steelseries::parseArctisNovaProBattery(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case steelseries::DeviceProtocol::ArctisNovaProOmni: {
        std::array<uint8_t, 64> req{};
        req[0] = 0x01;
        req[1] = 0xB0;
        if (handle->writeReport(req) < 0) {
            return std::nullopt;
        }
        // Skip unsolicited report ID 0x07 frames until 01 B0 arrives
        std::array<uint8_t, 128> resp{};
        for (int attempt = 0; attempt < 8; ++attempt) {
            const int n = handle->readReport(resp, m_readTimeoutMs);
            if (n <= 0) return std::nullopt;
            if (n >= 2 && resp[0] == 0x01 && resp[1] == 0xB0) {
                return steelseries::parseArctisNovaProOmniBattery(
                    std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
            }
        }
        return std::nullopt;
    }
    case steelseries::DeviceProtocol::MouseQuantumWireless:
    case steelseries::DeviceProtocol::MouseQuantumWired: {
        std::array<uint8_t, 65> req{};
        req[0] = 0x00;
        req[1] = (spec.protocol == steelseries::DeviceProtocol::MouseQuantumWireless) ? 0xD2 : 0x92;
        std::array<uint8_t, 64> resp{};
        const int n = writeAndRead(req, resp);
        if (n <= 0) return std::nullopt;
        return steelseries::parseQuantumMouseBattery(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case steelseries::DeviceProtocol::MouseRivalWireless: {
        std::array<uint8_t, 65> req{};
        req[0] = 0x00;
        req[1] = 0xAA;
        req[2] = 0x01;
        std::array<uint8_t, 64> resp{};
        const int n = writeAndRead(req, resp);
        if (n <= 0) return std::nullopt;
        return steelseries::parseRivalMouseBattery(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
    }
    case steelseries::DeviceProtocol::Unknown:
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace bw
