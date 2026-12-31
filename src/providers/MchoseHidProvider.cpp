#include "providers/MchoseHidProvider.h"

#include <QHash>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <thread>

namespace bw {

namespace mchose {

namespace {

constexpr size_t kByReportLen = 19; // bytes after leading 0x13 report ID
constexpr size_t kByChunkLen = 14;
constexpr std::array<uint8_t, 7> kByWiredBatteryHeader{0x87, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00};

constexpr size_t kGlwPayloadOffset = 8;
constexpr size_t kGlwBatteryOffset = 32;
constexpr uint8_t kGlwReadSize = 56;

constexpr size_t kModernDataOffset = 8;

constexpr auto kKeyboardPollInterval = std::chrono::minutes(3);

bool isFatalErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "mchose:<vid_hex>:<pid_hex>"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("mchose")) {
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

int scoreNode(const HidNodeInfo &node, ProtocolKind kind) {
    int score = 0;
    if (node.readableWritable) {
        score += 100;
    }
    const auto &desc = node.reportDescriptor;
    switch (kind) {
    case ProtocolKind::ByReceiver:
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF02)) score += 80;
        if (IHidTransport::descriptorHasReportId(desc, kByReportId)) score += 60;
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF00)) score += 20;
        break;
    case ProtocolKind::ByWired:
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF00)) score += 80;
        if (IHidTransport::descriptorHasReportId(desc, kByWiredReportA)) score += 50;
        if (IHidTransport::descriptorHasReportId(desc, kByWiredReportB)) score += 50;
        break;
    case ProtocolKind::GlwKeyboard:
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF31)) score += 80;
        if (IHidTransport::descriptorHasUsagePage(desc, 0x0001)) score += 40;
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF00)) score += 25;
        break;
    case ProtocolKind::ModernKeyboard:
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF80)) score += 80;
        if (IHidTransport::descriptorHasReportId(desc, kModernReportId)) score += 60;
        break;
    case ProtocolKind::ModernMouse:
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF01)) score += 80;
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF0B)) score += 70;
        if (IHidTransport::descriptorHasReportId(desc, kModernReportId)) score += 60;
        break;
    case ProtocolKind::None:
        break;
    }
    return score;
}

bool isCandidateNode(const HidNodeInfo &node, ProtocolKind kind) {
    const auto &desc = node.reportDescriptor;
    switch (kind) {
    case ProtocolKind::ByReceiver:
        return desc.isEmpty() ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF02) ||
               IHidTransport::descriptorHasReportId(desc, kByReportId);
    case ProtocolKind::ByWired:
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF00) &&
               (IHidTransport::descriptorHasReportId(desc, kByWiredReportA) ||
                IHidTransport::descriptorHasReportId(desc, kByWiredReportB));
    case ProtocolKind::GlwKeyboard:
        return desc.isEmpty() ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF31) ||
               IHidTransport::descriptorHasUsagePage(desc, 0x0001) ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF00);
    case ProtocolKind::ModernKeyboard:
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF80) ||
               IHidTransport::descriptorHasReportId(desc, kModernReportId);
    case ProtocolKind::ModernMouse:
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF01) ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF0B) ||
               IHidTransport::descriptorHasReportId(desc, kModernReportId);
    case ProtocolKind::None:
        return false;
    }
    return false;
}

void drainInput(IHidHandle &handle) {
    std::array<uint8_t, 64> tmp{};
    for (int i = 0; i < 8; ++i) {
        if (handle.readReport(tmp, 0) <= 0) {
            break;
        }
    }
}

struct WirelessSigEntry {
    std::array<uint8_t, 6> sig;
    const char *displayName;
};

// Verified 6-byte wireless model signatures from M HUB / Mchose-Control (command 0x05)
constexpr std::array<WirelessSigEntry, 18> kWirelessSignatures{{
    {{0x03, 0x00, 0x00, 0x00, 0x00, 0xD6}, "MCHOSE X75"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0xC6}, "MCHOSE X75 V2"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0x15}, "MCHOSE G75 Pro"},
    {{0x03, 0x00, 0x00, 0x00, 0x03, 0x35}, "MCHOSE G75 V2"},
    {{0x03, 0x00, 0x00, 0x00, 0x02, 0x1C}, "MCHOSE G87"},
    {{0x0A, 0x00, 0x00, 0x00, 0x00, 0x34}, "MCHOSE G87 V2"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0x32}, "MCHOSE G98"},
    {{0x0A, 0x00, 0x00, 0x00, 0x00, 0x03}, "MCHOSE G98 Pro"},
    {{0x0A, 0x00, 0x00, 0x00, 0x00, 0x18}, "MCHOSE G98 V2"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0x74}, "MCHOSE GX87"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0xED}, "MCHOSE GX87 V2"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0x35}, "MCHOSE K87"},
    {{0x03, 0x00, 0x00, 0x00, 0x00, 0x77}, "MCHOSE K99"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0xDF}, "MCHOSE K99 V2"},
    {{0x03, 0x00, 0x00, 0x00, 0x01, 0xC7}, "MCHOSE KX75"},
    {{0x0A, 0x00, 0x00, 0x00, 0x00, 0x2B}, "MCHOSE UT98"},
    {{0x0A, 0x00, 0x00, 0x00, 0x00, 0x01}, "MCHOSE Z75"},
    {{0x0A, 0x00, 0x00, 0x00, 0x00, 0x09}, "MCHOSE Z75S"},
}};

} // namespace

ProtocolKind classifyDevice(uint16_t vid, uint16_t pid) {
    if (vid == kVendorByReceiver && pid == kPidByReceiver) {
        return ProtocolKind::ByReceiver;
    }
    if (vid == kVendorByWired && pid == kPidByWired) {
        return ProtocolKind::ByWired;
    }
    if (vid == kVendorMchose) {
        switch (pid) {
        case 0x3033:
        case 0x300D:
        case 0x2015:
        case 0x2020:
        case 0x2021:
            return ProtocolKind::GlwKeyboard;
        case 0x1015:
            return ProtocolKind::ModernKeyboard;
        case 0x1014:
        case 0x1016:
        case 0x1018:
        case 0x101D:
        case 0x102C:
        case 0x102D:
        case 0x4028:
        case 0x4031:
            return ProtocolKind::ModernMouse;
        default:
            break;
        }
    }
    return ProtocolKind::None;
}

bool isSupportedDevice(uint16_t vid, uint16_t pid) {
    return classifyDevice(vid, pid) != ProtocolKind::None;
}

QString fallbackModelName(uint16_t vid, uint16_t pid) {
    if (vid == kVendorByReceiver && pid == kPidByReceiver) {
        return QStringLiteral("MCHOSE Keyboard");
    }
    if (vid == kVendorByWired && pid == kPidByWired) {
        return QStringLiteral("MCHOSE Keyboard");
    }
    if (vid == kVendorMchose) {
        switch (pid) {
        case 0x3033: return QStringLiteral("MCHOSE Keyboard");
        case 0x300D: return QStringLiteral("MCHOSE Mix 87-III");
        case 0x2015: return QStringLiteral("MCHOSE G87 V2");
        case 0x2020: return QStringLiteral("MCHOSE K99 V3");
        case 0x2021: return QStringLiteral("MCHOSE G75 V2");
        case 0x1015: return QStringLiteral("MCHOSE Keyboard");
        case 0x1014:
        case 0x4028: return QStringLiteral("MCHOSE K7 V2 Ultra+");
        case 0x101D: return QStringLiteral("MCHOSE V7 Pro");
        case 0x4031: return QStringLiteral("MCHOSE A7 V3 Pro");
        default:     return QStringLiteral("MCHOSE Wireless Mouse");
        }
    }
    return QStringLiteral("MCHOSE Device");
}

QString cleanDisplayName(const QString &hidName, const QString &fallback) {
    QString name = hidName.trimmed();
    // Strip noisy generic dongle suffixes ("MCHOSE G75 V2 2.4G" -> "MCHOSE G75 V2")
    if (name.endsWith(QLatin1String(" 2.4G"), Qt::CaseInsensitive) && name.size() > 5) {
        name.chop(5);
        name = name.trimmed();
    }
    const QString lower = name.toLower();
    if (name.isEmpty() ||
        lower == QLatin1String("usb device") ||
        lower == QLatin1String("usb hid device") ||
        lower == QLatin1String("gaming keyboard") ||
        lower == QLatin1String("2.4g wireless receiver") ||
        lower == QLatin1String("wireless receiver")) {
        return fallback;
    }
    return name;
}

uint8_t byReceiverChecksum(std::span<const uint8_t> bytes) {
    uint32_t sum = 0;
    for (uint8_t b : bytes) {
        sum += b;
    }
    return static_cast<uint8_t>(sum & 0xFFu);
}

std::array<uint8_t, 20> buildByReceiverRequest(uint8_t command) {
    std::array<uint8_t, 20> frame{};
    frame[0] = kByReportId;
    frame[1] = command;
    frame[2] = 0x01;
    frame[kByReportLen] = byReceiverChecksum(std::span<const uint8_t>(frame.data(), kByReportLen));
    return frame;
}

std::optional<ByPacket> parseByReceiverPacket(std::span<const uint8_t> raw,
                                              std::optional<uint8_t> expectedCommand) {
    const bool hasReportId = (raw.size() > kByReportLen && raw[0] == kByReportId);
    const std::span<const uint8_t> data = hasReportId ? raw.subspan(1) : raw;
    if (data.size() < kByReportLen) {
        return std::nullopt;
    }

    const uint8_t cmd = data[0];
    const uint8_t count = data[1];
    const uint8_t seq = data[2];
    const uint8_t layerOrPage = static_cast<uint8_t>(data[3] >> 4);
    const uint8_t len = static_cast<uint8_t>(data[3] & 0x0Fu);

    if ((count == 0 && (seq != 0 || len != 0)) ||
        (count > 0 && seq >= count) ||
        len > kByChunkLen) {
        return std::nullopt;
    }

    const uint8_t expectedSum = static_cast<uint8_t>(
        (kByReportId + byReceiverChecksum(data.first(kByReportLen - 1))) & 0xFFu);
    if (data[kByReportLen - 1] != expectedSum) {
        return std::nullopt;
    }

    if (expectedCommand.has_value() && cmd != *expectedCommand) {
        return std::nullopt;
    }

    ByPacket pkt;
    pkt.command = cmd;
    pkt.count = count;
    pkt.sequence = seq;
    pkt.layerOrPage = layerOrPage;
    pkt.payloadLen = len;
    if (len > 0) {
        std::memcpy(pkt.payload.data(), data.data() + 4, len);
    }
    return pkt;
}

std::optional<BatteryReply> parseByBatteryPayload(std::span<const uint8_t> payload) {
    if (payload.size() < 2) {
        return std::nullopt;
    }
    const uint8_t pct = payload[0];
    if (pct > 100) {
        return std::nullopt;
    }
    const uint8_t status = payload[1];
    BatteryReply reply;
    reply.percent = static_cast<int>(pct);
    reply.charging = ((status >> 4) == 1);
    reply.full = ((status & 0x0Fu) != 0);
    reply.linked = true;
    return reply;
}

QString lookupByWirelessSignature(std::span<const uint8_t> signature) {
    if (signature.size() < 6) {
        return {};
    }
    for (const auto &entry : kWirelessSignatures) {
        if (std::memcmp(entry.sig.data(), signature.data(), 6) == 0) {
            return QString::fromLatin1(entry.displayName);
        }
    }
    return {};
}

std::array<uint8_t, 520> buildByWiredBatteryRequest(uint8_t reportId) {
    std::array<uint8_t, 520> req{};
    req[0] = reportId;
    std::memcpy(req.data() + 1, kByWiredBatteryHeader.data(), kByWiredBatteryHeader.size());
    return req;
}

std::optional<BatteryReply> parseByWiredBatteryResponse(uint8_t expectedReportId,
                                                        std::span<const uint8_t> resp) {
    // 520-byte feature response: [reportId][echoed 7-byte header][battery_raw][status_raw]...
    if (resp.size() < 10) {
        return std::nullopt;
    }
    if (resp[0] != expectedReportId) {
        return std::nullopt;
    }
    if (std::memcmp(resp.data() + 1, kByWiredBatteryHeader.data(), kByWiredBatteryHeader.size()) != 0) {
        return std::nullopt;
    }
    // Reject stale responses that repeat the header inside the data area
    if (resp.size() >= 12 &&
        std::memcmp(resp.data() + 8, kByWiredBatteryHeader.data(), 4) == 0) {
        return std::nullopt;
    }
    const auto parsed = parseByBatteryPayload(resp.subspan(8, 2));
    if (!parsed.has_value() || parsed->percent == 0) {
        return std::nullopt;
    }
    return parsed;
}

std::array<uint8_t, 65> buildGlwFuncConfigRequest() {
    // [reportId 0x00][0x55 flag][0x05 func_config][0x00][checksum=56][size=56][off_lo=0][off_hi=0][0x00]...
    std::array<uint8_t, 65> req{};
    req[0] = 0x00;
    req[1] = kGlwFlagRequest;
    req[2] = kGlwCmdFuncConfig;
    req[3] = 0x00;
    req[4] = kGlwReadSize;
    req[5] = kGlwReadSize;
    return req;
}

std::optional<BatteryReply> parseGlwFuncConfigReply(std::span<const uint8_t> raw) {
    // Strip optional leading 0x00 report ID
    const std::span<const uint8_t> r =
        (!raw.empty() && raw[0] == 0x00 && raw.size() > 1 && raw[1] == kGlwFlagReply)
            ? raw.subspan(1)
            : raw;
    if (r.size() < kGlwPayloadOffset + kGlwBatteryOffset + 1) {
        return std::nullopt;
    }
    if (r[0] != kGlwFlagReply || r[1] != kGlwCmdFuncConfig || r[5] != 0x00 || r[6] != 0x00) {
        return std::nullopt;
    }
    const size_t size = r[4];
    if (size < kGlwBatteryOffset + 1 || kGlwPayloadOffset + size > r.size()) {
        return std::nullopt;
    }
    uint32_t sum = static_cast<uint32_t>(r[4]) + r[5] + r[6] + r[7];
    for (size_t i = 0; i < size; ++i) {
        sum += r[kGlwPayloadOffset + i];
    }
    if (static_cast<uint8_t>(sum & 0xFFu) != r[3]) {
        return std::nullopt;
    }
    const uint8_t battByte = r[kGlwPayloadOffset + kGlwBatteryOffset];
    const int pct = static_cast<int>(battByte & 0x7Fu);
    if (pct > 100) {
        return std::nullopt;
    }
    BatteryReply reply;
    reply.percent = pct;
    reply.charging = (battByte >> 7) != 0;
    reply.linked = true;
    return reply;
}

uint8_t xorRange(std::span<const uint8_t> buf, size_t from, size_t to) {
    uint8_t x = 0;
    for (size_t i = from; i <= to && i < buf.size(); ++i) {
        x ^= buf[i];
    }
    return x;
}

std::array<uint8_t, 64> buildModernDeviceInfoRequest() {
    std::array<uint8_t, 64> req{};
    req[0] = kModernReportId;
    req[1] = 0x01;
    req[2] = 0x01; // flags = read
    req[3] = 0x00; // data len
    req[4] = static_cast<uint8_t>(kModernCmdInfo & 0xFFu);
    req[5] = static_cast<uint8_t>(kModernCmdInfo >> 8);
    req[6] = 0x00; // biz
    req[7] = 0x00; // seq
    req[kModernDataOffset] = xorRange(req, 2, 7);
    return req;
}

std::optional<BatteryReply> parseModernDeviceInfoReply(std::span<const uint8_t> raw,
                                                       bool isKeyboard) {
    if (raw.size() < kModernDataOffset + 2 || raw[0] != kModernReportId) {
        return std::nullopt;
    }
    const uint16_t cmd = static_cast<uint16_t>(raw[4] | (static_cast<uint16_t>(raw[5]) << 8));
    if (cmd != kModernCmdInfo) {
        return std::nullopt;
    }
    const size_t len = raw[3];
    if (kModernDataOffset + len >= raw.size()) {
        return std::nullopt;
    }

    // Off/asleep reply: receiver answers with len=1 and single 0xFF payload
    if (len < 14) {
        if (!isKeyboard || (len == 1 && raw[kModernDataOffset] == 0xFF)) {
            BatteryReply asleep;
            asleep.linked = false;
            return asleep;
        }
        return std::nullopt;
    }

    if (raw[kModernDataOffset + len] != xorRange(raw, 2, 7 + len)) {
        return std::nullopt;
    }

    const uint16_t vid = static_cast<uint16_t>(
        raw[kModernDataOffset] | (static_cast<uint16_t>(raw[kModernDataOffset + 1]) << 8));
    if (vid != kVendorMchose) {
        return std::nullopt;
    }

    const uint16_t pairedModel = static_cast<uint16_t>(
        raw[kModernDataOffset + 2] | (static_cast<uint16_t>(raw[kModernDataOffset + 3]) << 8));
    if (isKeyboard && len < 20) {
        return std::nullopt;
    }

    if (raw[kModernDataOffset + 10] == 0) {
        BatteryReply asleep;
        asleep.linked = false;
        asleep.pairedModelId = pairedModel;
        return asleep;
    }

    const uint8_t pct = raw[kModernDataOffset + 12];
    if (pct > 100) {
        return std::nullopt;
    }

    BatteryReply reply;
    reply.percent = static_cast<int>(pct);
    reply.charging = (raw[kModernDataOffset + 11] == 1);
    reply.linked = true;
    reply.pairedModelId = pairedModel;
    return reply;
}

QString modernKeyboardModelName(uint16_t modelId) {
    switch (modelId) {
    case 0x2023: return QStringLiteral("MCHOSE K87 V3");
    case 0x2025: return QStringLiteral("MCHOSE G98 V3");
    default:     return {};
    }
}

} // namespace mchose

MchoseHidProvider::MchoseHidProvider(std::shared_ptr<IHidTransport> transport,
                                     int ioTimeoutMs,
                                     int wiredSettleMs)
    : m_transport(std::move(transport)),
      m_ioTimeoutMs(ioTimeoutMs),
      m_wiredSettleMs(wiredSettleMs) {}

QList<DiscoveredDevice> MchoseHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    QHash<uint32_t, QList<HidNodeInfo>> byVidPid;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        const auto kind = mchose::classifyDevice(node.vendorId, node.productId);
        if (kind == mchose::ProtocolKind::None) {
            continue;
        }
        if (!mchose::isCandidateNode(node, kind)) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        byVidPid[key].append(node);
    }

    for (auto it = byVidPid.constBegin(); it != byVidPid.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto kind = mchose::classifyDevice(vid, pid);
        QList<HidNodeInfo> nodes = it.value();

        std::sort(nodes.begin(), nodes.end(), [kind](const HidNodeInfo &a, const HidNodeInfo &b) {
            return mchose::scoreNode(a, kind) > mchose::scoreNode(b, kind);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));
        const QString fallback = mchose::fallbackModelName(vid, pid);
        QString name = mchose::cleanDisplayName(nodes.first().hidName, fallback);

        const bool isMouse = (kind == mchose::ProtocolKind::ModernMouse);
        DiscoveredDevice dev;
        dev.id = QStringLiteral("mchose-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = name;
        dev.icon = isMouse ? IconType::Mouse : IconType::Keyboard;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("mchose:%1:%2").arg(vidHex, pidHex);
        dev.defaultHubUrl = QStringLiteral("https://www.mchose.com.cn/");

        if (!nodes.first().readableWritable) {
            // Do not report permission-denied phantom entries on shared 258A:010C
            if (kind == mchose::ProtocolKind::ByWired) {
                continue;
            }
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = IHidTransport::formatUdevHint(vid, pid);
            result.append(dev);
            continue;
        }

        std::optional<DeviceReading> reading;
        QString detectedModel;
        for (const HidNodeInfo &n : nodes) {
            if (!n.readableWritable) {
                continue;
            }
            bool fatalIo = false;
            switch (kind) {
            case mchose::ProtocolKind::ByReceiver:
                reading = queryByReceiver(n, &detectedModel, true, fatalIo);
                break;
            case mchose::ProtocolKind::ByWired:
                reading = queryByWired(n, fatalIo);
                break;
            case mchose::ProtocolKind::GlwKeyboard:
                reading = queryGlwKeyboard(n, fatalIo);
                break;
            case mchose::ProtocolKind::ModernKeyboard:
                reading = queryModernDevice(n, true, &detectedModel, fatalIo);
                break;
            case mchose::ProtocolKind::ModernMouse:
                reading = queryModernDevice(n, false, &detectedModel, fatalIo);
                break;
            case mchose::ProtocolKind::None:
                break;
            }
            if (reading.has_value()) {
                break;
            }
        }

        // For shared USB IDs (258A:010C) and dual-protocol receivers (3837:3033 / 300D),
        // require a verified protocol response before claiming the device so non-MCHOSE
        // keyboards or unrelated receivers are never shown as phantom entries.
        if (!reading.has_value() &&
            (kind == mchose::ProtocolKind::ByWired ||
             kind == mchose::ProtocolKind::GlwKeyboard ||
             kind == mchose::ProtocolKind::ModernMouse)) {
            continue;
        }

        if (!detectedModel.isEmpty()) {
            dev.defaultName = detectedModel;
        }
        dev.connected = true;
        if (reading.has_value()) {
            dev.batteryPercent = reading->batteryPercent;
            if (kind == mchose::ProtocolKind::GlwKeyboard ||
                kind == mchose::ProtocolKind::ModernKeyboard) {
                m_pollCache[dev.sourceId] = {
                    std::chrono::steady_clock::now() + mchose::kKeyboardPollInterval,
                    *reading,
                };
            }
        }
        result.append(dev);
    }

    return result;
}

std::optional<DeviceReading> MchoseHidProvider::pollDevice(const QString &sourceId,
                                                           bool forceSettingsRefresh) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!mchose::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }
    const auto kind = mchose::classifyDevice(vid, pid);
    if (kind == mchose::ProtocolKind::None) {
        return std::nullopt;
    }

    QList<HidNodeInfo> nodes;
    for (const HidNodeInfo &n : m_transport->enumerateNodes()) {
        if (n.vendorId == vid && n.productId == pid && mchose::isCandidateNode(n, kind)) {
            nodes.append(n);
        }
    }
    if (nodes.isEmpty()) {
        m_pollCache.remove(sourceId);
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    // Space out active GLW/Modern keyboard polls so idle keyboards can sleep normally
    const bool useCache = (kind == mchose::ProtocolKind::GlwKeyboard ||
                           kind == mchose::ProtocolKind::ModernKeyboard);
    const auto now = std::chrono::steady_clock::now();
    if (useCache && !forceSettingsRefresh) {
        auto it = m_pollCache.constFind(sourceId);
        if (it != m_pollCache.constEnd() && now < it->nextAsk) {
            return it->reading;
        }
    }

    std::sort(nodes.begin(), nodes.end(), [kind](const HidNodeInfo &a, const HidNodeInfo &b) {
        return mchose::scoreNode(a, kind) > mchose::scoreNode(b, kind);
    });

    for (const HidNodeInfo &n : nodes) {
        if (!n.readableWritable) {
            continue;
        }
        bool fatalIo = false;
        std::optional<DeviceReading> reading;
        switch (kind) {
        case mchose::ProtocolKind::ByReceiver:
            reading = queryByReceiver(n, nullptr, false, fatalIo);
            break;
        case mchose::ProtocolKind::ByWired:
            reading = queryByWired(n, fatalIo);
            break;
        case mchose::ProtocolKind::GlwKeyboard:
            reading = queryGlwKeyboard(n, fatalIo);
            break;
        case mchose::ProtocolKind::ModernKeyboard:
            reading = queryModernDevice(n, true, nullptr, fatalIo);
            break;
        case mchose::ProtocolKind::ModernMouse:
            reading = queryModernDevice(n, false, nullptr, fatalIo);
            break;
        case mchose::ProtocolKind::None:
            break;
        }
        if (reading.has_value()) {
            if (useCache) {
                m_pollCache[sourceId] = {now + mchose::kKeyboardPollInterval, *reading};
            }
            return reading;
        }
        if (fatalIo) {
            m_pollCache.remove(sourceId);
            DeviceReading disc;
            disc.state = DeviceState::Disconnected;
            return disc;
        }
    }

    DeviceReading slp;
    slp.state = DeviceState::Sleeping;
    if (useCache) {
        m_pollCache[sourceId] = {now + mchose::kKeyboardPollInterval, slp};
    }
    return slp;
}

std::optional<DeviceReading> MchoseHidProvider::queryByReceiver(const HidNodeInfo &node,
                                                                QString *detectedModelOut,
                                                                bool querySignature,
                                                                bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    mchose::drainInput(*handle);

    std::optional<mchose::BatteryReply> battery;
    const auto battReq = mchose::buildByReceiverRequest(mchose::kByCmdBattery);
    for (int attempt = 0; attempt < 2 && !battery.has_value(); ++attempt) {
        const int wr = handle->writeReport(battReq);
        if (wr < 0) {
            if (mchose::isFatalErrno(-wr)) {
                fatalIoOut = true;
                return std::nullopt;
            }
            continue;
        }

        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(m_ioTimeoutMs);
        std::array<uint8_t, 64> rx{};
        while (std::chrono::steady_clock::now() < deadline) {
            const auto leftMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    deadline - std::chrono::steady_clock::now())
                                    .count();
            if (leftMs <= 0) {
                break;
            }
            const int n = handle->readReport(rx, static_cast<int>(leftMs));
            if (n < 0) {
                if (mchose::isFatalErrno(-n)) {
                    fatalIoOut = true;
                    return std::nullopt;
                }
                break;
            }
            if (n == 0) {
                break;
            }
            if (auto pkt = mchose::parseByReceiverPacket(
                    std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)),
                    mchose::kByCmdBattery)) {
                if (pkt->count >= 1) {
                    if (auto b = mchose::parseByBatteryPayload(
                            std::span<const uint8_t>(pkt->payload.data(), pkt->payloadLen))) {
                        battery = b;
                        break;
                    }
                }
            }
        }
    }

    if (!battery.has_value()) {
        return std::nullopt;
    }

    // Optionally resolve exact keyboard model (X75, X75 V2, G75 Pro, K87, K99, etc.) via command 0x05
    if (querySignature && detectedModelOut != nullptr) {
        const auto sigReq = mchose::buildByReceiverRequest(mchose::kByCmdSignature);
        if (handle->writeReport(sigReq) >= 0) {
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(m_ioTimeoutMs);
            std::array<uint8_t, 64> rx{};
            while (std::chrono::steady_clock::now() < deadline) {
                const auto leftMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        deadline - std::chrono::steady_clock::now())
                                        .count();
                if (leftMs <= 0) {
                    break;
                }
                const int n = handle->readReport(rx, static_cast<int>(leftMs));
                if (n <= 0) {
                    break;
                }
                if (auto pkt = mchose::parseByReceiverPacket(
                        std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)),
                        mchose::kByCmdSignature)) {
                    if (pkt->count >= 1 && pkt->payloadLen >= 6) {
                        const QString model = mchose::lookupByWirelessSignature(
                            std::span<const uint8_t>(pkt->payload.data(), pkt->payloadLen));
                        if (!model.isEmpty()) {
                            *detectedModelOut = model;
                        }
                        break;
                    }
                }
            }
        }
    }

    DeviceReading r;
    r.state = battery->charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = battery->percent;
    return r;
}

std::optional<DeviceReading> MchoseHidProvider::queryByWired(const HidNodeInfo &node,
                                                             bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    // Group A models use feature report 0x06; Group B models use 0x09
    std::array<uint8_t, 2> candidates{};
    size_t candidateCount = 0;
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, mchose::kByWiredReportA)) {
        candidates[candidateCount++] = mchose::kByWiredReportA;
    }
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, mchose::kByWiredReportB)) {
        candidates[candidateCount++] = mchose::kByWiredReportB;
    }
    if (candidateCount == 0) {
        candidates = {mchose::kByWiredReportA, mchose::kByWiredReportB};
        candidateCount = 2;
    }

    for (size_t idx = 0; idx < candidateCount; ++idx) {
        const uint8_t reportId = candidates[idx];
        const auto req = mchose::buildByWiredBatteryRequest(reportId);
        const int sr = handle->sendFeatureReport(req);
        if (sr < 0) {
            if (mchose::isFatalErrno(-sr)) {
                fatalIoOut = true;
                return std::nullopt;
            }
            continue;
        }
        if (m_wiredSettleMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_wiredSettleMs));
        }

        std::array<uint8_t, 520> resp{};
        resp[0] = reportId;
        const int gr = handle->getFeatureReport(resp);
        if (gr < 0) {
            if (mchose::isFatalErrno(-gr)) {
                fatalIoOut = true;
                return std::nullopt;
            }
            continue;
        }
        if (auto parsed = mchose::parseByWiredBatteryResponse(
                reportId, std::span<const uint8_t>(resp.data(), static_cast<size_t>(gr)))) {
            DeviceReading r;
            r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
            r.batteryPercent = parsed->percent;
            return r;
        }
    }

    return std::nullopt;
}

std::optional<DeviceReading> MchoseHidProvider::queryGlwKeyboard(const HidNodeInfo &node,
                                                                 bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    mchose::drainInput(*handle);
    const auto req = mchose::buildGlwFuncConfigRequest();

    for (int attempt = 0; attempt < 2; ++attempt) {
        const int wr = handle->writeReport(req);
        if (wr < 0) {
            if (mchose::isFatalErrno(-wr)) {
                fatalIoOut = true;
                return std::nullopt;
            }
            continue;
        }

        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(m_ioTimeoutMs);
        std::array<uint8_t, 65> rx{};
        while (std::chrono::steady_clock::now() < deadline) {
            const auto leftMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    deadline - std::chrono::steady_clock::now())
                                    .count();
            if (leftMs <= 0) {
                break;
            }
            const int n = handle->readReport(rx, static_cast<int>(leftMs));
            if (n < 0) {
                if (mchose::isFatalErrno(-n)) {
                    fatalIoOut = true;
                    return std::nullopt;
                }
                break;
            }
            if (n == 0) {
                break;
            }
            if (auto parsed = mchose::parseGlwFuncConfigReply(
                    std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)))) {
                DeviceReading r;
                r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
                r.batteryPercent = parsed->percent;
                return r;
            }
        }
    }

    return std::nullopt;
}

std::optional<DeviceReading> MchoseHidProvider::queryModernDevice(const HidNodeInfo &node,
                                                                  bool isKeyboard,
                                                                  QString *detectedModelOut,
                                                                  bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    mchose::drainInput(*handle);
    const auto req = mchose::buildModernDeviceInfoRequest();

    for (int attempt = 0; attempt < 2; ++attempt) {
        const int wr = handle->writeReport(req);
        if (wr < 0) {
            if (mchose::isFatalErrno(-wr)) {
                fatalIoOut = true;
                return std::nullopt;
            }
            continue;
        }

        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(m_ioTimeoutMs);
        std::array<uint8_t, 64> rx{};
        while (std::chrono::steady_clock::now() < deadline) {
            const auto leftMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    deadline - std::chrono::steady_clock::now())
                                    .count();
            if (leftMs <= 0) {
                break;
            }
            const int n = handle->readReport(rx, static_cast<int>(leftMs));
            if (n < 0) {
                if (mchose::isFatalErrno(-n)) {
                    fatalIoOut = true;
                    return std::nullopt;
                }
                break;
            }
            if (n == 0) {
                break;
            }
            if (auto parsed = mchose::parseModernDeviceInfoReply(
                    std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)), isKeyboard)) {
                if (isKeyboard && detectedModelOut != nullptr && parsed->pairedModelId != 0) {
                    const QString model = mchose::modernKeyboardModelName(parsed->pairedModelId);
                    if (!model.isEmpty()) {
                        *detectedModelOut = model;
                    }
                }
                DeviceReading r;
                if (!parsed->linked) {
                    r.state = DeviceState::Sleeping;
                    return r;
                }
                r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
                r.batteryPercent = parsed->percent;
                return r;
            }
        }
    }

    return std::nullopt;
}

} // namespace bw
