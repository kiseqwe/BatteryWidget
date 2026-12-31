#include "providers/SonyHidProvider.h"

#include <algorithm>
#include <array>

namespace bw {

namespace sony {

namespace {

constexpr uint8_t kInzoneReportId = 0x02;
constexpr uint8_t kHciTypeCommand = 0x01;
constexpr uint8_t kHciTypeEvent = 0x04;
constexpr uint8_t kSonyEventCode = 0xFF;
constexpr uint8_t kSonyOpcodeLo = 0x00;
constexpr uint8_t kSonyOpcodeHi = 0xFC;
constexpr uint8_t kSonyKeyLo = 0x96;
constexpr uint8_t kSonyKeyHi = 0xC3;
constexpr uint8_t kAddrPc = 0x01;
constexpr uint8_t kAddrRx = 0x04;
constexpr uint8_t kAddrPcToRx = (kAddrRx << 4) | kAddrPc; // 0x41
constexpr uint8_t kEtypeGet = 0x01;
constexpr uint8_t kEtypeRet = 0x10;
constexpr uint8_t kEtypeNtfyActive = 0xA0;
constexpr uint8_t kEidBatteryInfo = 0x04;

constexpr uint8_t kPulse3DReportId = 0xB0;
constexpr uint8_t kPulse3DLevelCharging = 0x80;
constexpr uint8_t kPulse3DFlagConnected = 0x08;

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "sony:054c:0ebf"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("sony")) {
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
    return score;
}

} // namespace

ModelSpec identifyModel(uint16_t vid, uint16_t pid) {
    if (vid != kVendorSony) {
        return {};
    }
    switch (pid) {
    case 0x0EBF:
        return {DeviceProtocol::InzoneHciHid, "Sony INZONE H5", IconType::Headphones, 0xFF04, kInzoneReportId};
    case 0x0FA8:
        return {DeviceProtocol::InzoneHciHid, "Sony INZONE H9 II", IconType::Headphones, 0xFF04, kInzoneReportId};
    case 0x0D5E:
        return {DeviceProtocol::Pulse3DPassive, "Sony PULSE 3D", IconType::Headphones, 0xFF01, kPulse3DReportId};
    case 0x0EC2:
        return {DeviceProtocol::InzoneBuds, "Sony INZONE Buds", IconType::Headphones, 0x0000, kInzoneReportId};
    default:
        return {};
    }
}

std::array<uint8_t, 64> buildInzoneBatteryCommand(uint16_t tid) {
    // Verified against Sapd/HeadsetControl protocols/sony_inzone_protocol.hpp
    std::array<uint8_t, 64> buf{};
    constexpr uint8_t kHidLength = 12; // 12 + 0 payload bytes
    buf[0] = kInzoneReportId;
    buf[1] = kHidLength;
    buf[2] = kHciTypeCommand;
    buf[3] = kSonyOpcodeLo;
    buf[4] = kSonyOpcodeHi;
    buf[5] = 8; // param_length = 8 + payload_len
    buf[6] = kSonyKeyLo;
    buf[7] = kSonyKeyHi;
    buf[8] = kAddrPcToRx;
    buf[9] = kEidBatteryInfo;
    buf[10] = kEtypeGet;
    buf[11] = static_cast<uint8_t>(tid & 0xFF);
    buf[12] = static_cast<uint8_t>((tid >> 8) & 0xFF);

    unsigned sum = 0;
    for (size_t i = 6; i <= 12; ++i) {
        sum += buf[i];
    }
    buf[13] = static_cast<uint8_t>(sum & 0xFF);
    return buf;
}

std::optional<InzoneHciEvent> parseInzoneHciEvent(std::span<const uint8_t> buf) {
    if (buf.size() < 14 || buf[0] != kInzoneReportId) {
        return std::nullopt;
    }
    const uint8_t hidLength = buf[1];
    if (hidLength < 12 || static_cast<size_t>(hidLength) + 2 > buf.size()) {
        return std::nullopt;
    }
    if (buf[2] != kHciTypeEvent || buf[3] != kSonyEventCode) {
        return std::nullopt;
    }
    if (buf[5] != 0x00 || buf[6] != kSonyKeyLo || buf[7] != kSonyKeyHi) {
        return std::nullopt;
    }
    const uint8_t address = buf[8];
    if ((address >> 4) != kAddrPc) {
        return std::nullopt;
    }

    unsigned sum = 0;
    for (size_t i = 5; i <= hidLength; ++i) {
        sum += buf[i];
    }
    if (static_cast<uint8_t>(sum & 0xFF) != buf[hidLength + 1]) {
        return std::nullopt;
    }

    InzoneHciEvent ev;
    ev.eventId = buf[9];
    ev.eventType = buf[10];
    ev.address = address;
    ev.transactionId = static_cast<uint16_t>(buf[11] | (static_cast<uint16_t>(buf[12]) << 8));
    if (hidLength > 12) {
        ev.payload.assign(buf.begin() + 13, buf.begin() + hidLength + 1);
    }
    return ev;
}

std::optional<DeviceReading> parseInzoneBatteryEvent(const InzoneHciEvent &ev) {
    if (ev.eventId != kEidBatteryInfo || ev.payload.size() < 2) {
        return std::nullopt;
    }
    const uint8_t charger = ev.payload[0];
    const uint8_t percent = ev.payload[1];
    if (percent == 0xFF) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }
    if (percent > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = (charger != 0) ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = static_cast<int>(percent);
    return r;
}

std::optional<DeviceReading> parsePulse3DStatusReport(std::span<const uint8_t> resp,
                                                      std::optional<int> lastKnownPercent) {
    // 8-byte report ID 0xB0:
    // [3] = battery 0..100 in steps of 10, or 0x80 while charging
    // [4] = flags; bit 0x08 set while headset is connected
    if (resp.size() < 8 || resp[0] != kPulse3DReportId) {
        return std::nullopt;
    }
    const bool connected = (resp[4] & kPulse3DFlagConnected) != 0;
    if (!connected) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }
    if (resp[3] == kPulse3DLevelCharging) {
        DeviceReading r;
        r.state = DeviceState::Charging;
        r.batteryPercent = lastKnownPercent;
        return r;
    }
    if (resp[3] > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = DeviceState::Active;
    r.batteryPercent = static_cast<int>(resp[3]);
    return r;
}

std::optional<DeviceReading> parseInzoneBudsReport(std::span<const uint8_t> resp) {
    // Unsolicited 64-byte report: [1]=0x12, [2]=0x04, [14]=right%, [16]=left%, [18]=case%,
    // checksum: [19] = (resp[14] + resp[16] + 117) & 0xFF
    if (resp.size() < 20 || resp[1] != 0x12 || resp[2] != 0x04) {
        return std::nullopt;
    }
    const uint8_t right = resp[14];
    const uint8_t left = resp[16];
    const uint8_t expectedCsum = static_cast<uint8_t>((static_cast<unsigned>(right) + left + 117u) & 0xFFu);
    if (resp[19] != expectedCsum) {
        return std::nullopt;
    }
    if (right > 100 || left > 100) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = DeviceState::Active;
    r.batteryPercent = static_cast<int>(std::min(left, right));
    r.chargingStateKnown = false;
    return r;
}

} // namespace sony

SonyHidProvider::SonyHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs)
    : m_transport(std::move(transport))
    , m_readTimeoutMs(readTimeoutMs) {}

QList<DiscoveredDevice> SonyHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> nodes = m_transport->enumerateNodes();
    QHash<uint32_t, QList<HidNodeInfo>> grouped;
    for (const HidNodeInfo &node : nodes) {
        const auto spec = sony::identifyModel(node.vendorId, node.productId);
        if (spec.protocol == sony::DeviceProtocol::Unknown) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        grouped[key].append(node);
    }

    for (auto it = grouped.constBegin(); it != grouped.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto spec = sony::identifyModel(vid, pid);

        QList<HidNodeInfo> candidates = it.value();
        std::sort(candidates.begin(), candidates.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
            return sony::scoreNode(a, spec) > sony::scoreNode(b, spec);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));
        const QString sourceId = QStringLiteral("sony:%1:%2").arg(vidHex, pidHex);

        DiscoveredDevice dev;
        dev.id = QStringLiteral("sony-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = QString::fromUtf8(spec.name);
        dev.icon = spec.icon;
        dev.provider = providerType();
        dev.sourceId = sourceId;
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
                if (auto reading = pollModel(sourceId, spec, n)) {
                    dev.batteryPercent = reading->batteryPercent;
                    break;
                }
            }
        }
        result.append(dev);
    }
    return result;
}

std::optional<DeviceReading> SonyHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!sony::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }
    const auto spec = sony::identifyModel(vid, pid);
    if (spec.protocol == sony::DeviceProtocol::Unknown) {
        return std::nullopt;
    }

    QList<HidNodeInfo> candidates;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (node.vendorId == vid && node.productId == pid) {
            candidates.append(node);
        }
    }
    if (candidates.isEmpty()) {
        m_passiveCache.remove(sourceId);
        DeviceReading offline;
        offline.state = DeviceState::Disconnected;
        return offline;
    }

    std::sort(candidates.begin(), candidates.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
        return sony::scoreNode(a, spec) > sony::scoreNode(b, spec);
    });

    bool anyRw = false;
    std::optional<DeviceReading> fallbackSleeping;
    for (const HidNodeInfo &node : candidates) {
        if (!node.readableWritable) continue;
        anyRw = true;
        if (auto reading = pollModel(sourceId, spec, node)) {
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

std::optional<DeviceReading> SonyHidProvider::pollModel(const QString &sourceId,
                                                        const sony::ModelSpec &spec,
                                                        const HidNodeInfo &node) {
    int err = 0;
    auto handle = m_transport->openNode(node.devPath, &err);
    if (!handle) {
        return std::nullopt;
    }

    switch (spec.protocol) {
    case sony::DeviceProtocol::InzoneHciHid: {
        const uint16_t tid = ++m_txCounter;
        const auto cmd = sony::buildInzoneBatteryCommand(tid);
        if (handle->writeReport(cmd) < 0) {
            return std::nullopt;
        }
        std::array<uint8_t, 64> resp{};
        for (int attempt = 0; attempt < 10; ++attempt) {
            const int n = handle->readReport(resp, m_readTimeoutMs);
            if (n <= 0) {
                return std::nullopt;
            }
            const auto ev = sony::parseInzoneHciEvent(
                std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
            if (!ev.has_value()) {
                continue;
            }
            if (ev->eventId == sony::kEidBatteryInfo &&
                ev->transactionId == tid &&
                (ev->eventType == sony::kEtypeRet || ev->eventType == sony::kEtypeNtfyActive)) {
                return sony::parseInzoneBatteryEvent(*ev);
            }
        }
        return std::nullopt;
    }
    case sony::DeviceProtocol::Pulse3DPassive: {
        // Drain queued reports; keep newest valid status in per-device cache
        std::array<uint8_t, 64> resp{};
        std::optional<int> lastPct;
        if (m_passiveCache.contains(sourceId)) {
            lastPct = m_passiveCache.value(sourceId).batteryPercent;
        }
        for (int i = 0; i < 32; ++i) {
            const int n = handle->readReport(resp, (i == 0) ? std::min(m_readTimeoutMs, 100) : 20);
            if (n <= 0) {
                break;
            }
            if (auto parsed = sony::parsePulse3DStatusReport(
                    std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)), lastPct)) {
                if (parsed->batteryPercent.has_value()) {
                    lastPct = parsed->batteryPercent;
                }
                m_passiveCache.insert(sourceId, *parsed);
            }
        }
        if (m_passiveCache.contains(sourceId)) {
            return m_passiveCache.value(sourceId);
        }
        return std::nullopt;
    }
    case sony::DeviceProtocol::InzoneBuds: {
        std::array<uint8_t, 64> resp{};
        for (int i = 0; i < 20; ++i) {
            const int n = handle->readReport(resp, (i == 0) ? std::min(m_readTimeoutMs, 150) : 30);
            if (n <= 0) {
                break;
            }
            if (auto parsed = sony::parseInzoneBudsReport(
                    std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)))) {
                m_passiveCache.insert(sourceId, *parsed);
                return parsed;
            }
        }
        if (m_passiveCache.contains(sourceId)) {
            return m_passiveCache.value(sourceId);
        }
        return std::nullopt;
    }
    case sony::DeviceProtocol::Unknown:
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace bw
