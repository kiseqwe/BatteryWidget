#include "providers/LogitechHidppProvider.h"

#include <QDir>
#include <QFile>
#include <QSet>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#ifdef Q_OS_WIN
#include <windows.h>
#include <objbase.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#endif

namespace bw {

namespace logitech {

namespace {

bool logiDebugEnabled() {
    const QByteArray v = qgetenv("BW_DEBUG");
    return !v.isEmpty() && v != "0";
}

constexpr uint8_t kSwId = 0x0A; // Software ID nibble in HID++ 2.0 requests (distinct from Solaar/kernel)

bool isFatalErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

bool isMultiDeviceReceiverPid(uint16_t pid) {
    switch (pid) {
    case 0xC52B: // Unifying
    case 0xC52F: // Nano
    case 0xC532: // Unifying
    case 0xC534: // Nano
    case 0xC539: // Lightspeed
    case 0xC53A: // Powerplay
    case 0xC53F: // Lightspeed
    case 0xC541: // Lightspeed
    case 0xC545: // Lightspeed
    case 0xC547: // Lightspeed (Pro X Superlight / 2)
    case 0xC548: // Logi Bolt
    case 0xC54D: // Lightspeed 8K
        return true;
    default:
        return false;
    }
}

bool isKnownHeadsetPid(uint16_t pid) {
    switch (pid) {
    case kPidG435Acb:
    case kPidG435Adf:
    case 0x0A5B: // G933
    case 0x0A5C: // G633
    case 0x0A66: // G533
    case 0x0A87: // G935
    case 0x0A89: // G635
    case 0x0AA7: // G PRO
    case 0x0AAA: // G PRO X
    case 0x0AB5: // G733
    case 0x0ABA: // G PRO X Wireless
    case 0x0AC4: // G535
    case 0x0AE2: // G735
    case 0x0AF7: // G PRO X 2 Lightspeed
    case 0x0AFB: // G PRO X2
    case 0x0AFC: // G PRO X2
    case 0x0AFE: // G733 v2
    case 0x0B1F: // G733 v3
        return true;
    default:
        return false;
    }
}

struct LegacyHeadsetBatteryCmd {
    uint8_t featureIdx;
    uint8_t funcSw;
};

// Static HID++ battery voltage commands verified from HeadsetControl for older Logitech headsets
std::optional<LegacyHeadsetBatteryCmd> legacyHeadsetCommand(uint16_t pid) {
    switch (pid) {
    case 0x0AC4: // G535
        return LegacyHeadsetBatteryCmd{0x05, 0x0D};
    case 0x0A66: // G533
        return LegacyHeadsetBatteryCmd{0x07, 0x01};
    case 0x0A5B: // G933
    case 0x0A87: // G935
    case 0x0AB5: // G733
    case 0x0AFE: // G733 v2
    case 0x0B1F: // G733 v3
        return LegacyHeadsetBatteryCmd{0x08, 0x0A};
    case 0x0AA7: // G PRO
    case 0x0AAA: // G PRO X
    case 0x0ABA: // G PRO X Wireless
    case 0x0AFB: // G PRO X2
    case 0x0AFC: // G PRO X2
        return LegacyHeadsetBatteryCmd{0x06, 0x0D};
    default:
        return std::nullopt;
    }
}

QString knownModelName(uint16_t pid) {
    switch (pid) {
    case kPidG435Acb:
    case kPidG435Adf: return QStringLiteral("Logitech G435");
    case 0x0AC4: return QStringLiteral("Logitech G535");
    case 0x0A66: return QStringLiteral("Logitech G533");
    case 0x0A5B: return QStringLiteral("Logitech G933");
    case 0x0A87: return QStringLiteral("Logitech G935");
    case 0x0AB5:
    case 0x0AFE:
    case 0x0B1F: return QStringLiteral("Logitech G733");
    case 0x0AA7:
    case 0x0AAA:
    case 0x0ABA: return QStringLiteral("Logitech G PRO X Wireless");
    case 0x0AFB:
    case 0x0AFC:
    case 0x0AF7: return QStringLiteral("Logitech G PRO X 2");
    default: return {};
    }
}

bool hidppTransact(IHidHandle &handle,
                   std::span<const uint8_t> request,
                   std::array<uint8_t, kHidppLongLen> &replyOut,
                   bool &deviceOffline,
                   bool &fatalIo,
                   int timeoutMs = 450) {
    deviceOffline = false;
    fatalIo = false;

    const int w = handle.writeReport(request);
    if (w < 0) {
        fatalIo = isFatalErrno(-w);
        return false;
    }

    const uint8_t reqDev = request[1];
    const uint8_t reqFeat = request[2];
    const uint8_t reqFunc = request[3];

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::array<uint8_t, 64> rx{};
    for (int step = 0; step < 24; ++step) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const int leftMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const int n = handle.readReport(rx, std::clamp(leftMs, 1, 120));
        if (n < 0) {
            fatalIo = isFatalErrno(-n);
            return false;
        }
        if (n == 0) {
            break;
        }
        if (n < static_cast<int>(kHidppShortLen)) {
            continue;
        }
        if (rx[0] != kHidppShortReport && rx[0] != kHidppLongReport) {
            continue;
        }
        if (rx[1] != reqDev) {
            continue;
        }

        // HID++ 1.0 error (0x8F) or HID++ 2.0 error (0xFF) echoing our feature/func
        if ((rx[2] == 0x8F || rx[2] == 0xFF) && rx[3] == reqFeat && rx[4] == reqFunc) {
            const uint8_t errCode = rx[5];
            // 0x09 = resource error / device offline on receiver, 0x05 = unknown/offline
            if (errCode == 0x09 || errCode == 0x08 || rx[2] == 0x8F) {
                deviceOffline = true;
            }
            return false;
        }

        if (rx[2] == reqFeat && rx[3] == reqFunc) {
            replyOut.fill(0);
            std::memcpy(replyOut.data(), rx.data(), std::min<size_t>(static_cast<size_t>(n), kHidppLongLen));
            return true;
        }
    }
    return false;
}

std::optional<uint8_t> hidppGetFeatureIndex(IHidHandle &handle,
                                            uint8_t devIdx,
                                            uint16_t featureId,
                                            bool &deviceOffline,
                                            bool &fatalIo) {
    const auto req = hidppBuildLongRequest(
        devIdx, 0x00, static_cast<uint8_t>(0x00 | kSwId),
        static_cast<uint8_t>((featureId >> 8) & 0xFF),
        static_cast<uint8_t>(featureId & 0xFF),
        0x00);
    std::array<uint8_t, kHidppLongLen> reply{};
    if (!hidppTransact(handle, req, reply, deviceOffline, fatalIo, 350)) {
        return std::nullopt;
    }
    const uint8_t idx = reply[4];
    if (idx == 0) {
        return std::nullopt;
    }
    return idx;
}

std::optional<QString> hidppReadDeviceName(IHidHandle &handle, uint8_t devIdx, uint8_t nameFeatIdx) {
    bool offline = false;
    bool fatal = false;
    std::array<uint8_t, kHidppLongLen> reply{};

    // Function 0: getCount -> name length in reply[4]
    const auto lenReq = hidppBuildLongRequest(devIdx, nameFeatIdx, static_cast<uint8_t>(0x00 | kSwId));
    if (!hidppTransact(handle, lenReq, reply, offline, fatal, 250)) {
        return std::nullopt;
    }
    const int totalLen = std::clamp<int>(reply[4], 0, 48);
    if (totalLen <= 0) {
        return std::nullopt;
    }

    QByteArray nameBytes;
    nameBytes.reserve(totalLen);
    for (int offset = 0; offset < totalLen;) {
        // Function 1: getName(charIndex)
        const auto chunkReq = hidppBuildLongRequest(
            devIdx, nameFeatIdx, static_cast<uint8_t>(0x10 | kSwId),
            static_cast<uint8_t>(offset));
        if (!hidppTransact(handle, chunkReq, reply, offline, fatal, 250)) {
            break;
        }
        const int take = std::min<int>(16, totalLen - offset);
        nameBytes.append(reinterpret_cast<const char *>(reply.data() + 4), take);
        offset += take;
    }
    const QString name = QString::fromUtf8(nameBytes).trimmed();
    return name.isEmpty() ? std::nullopt : std::optional<QString>{name};
}

std::optional<IconType> hidppReadDeviceIcon(IHidHandle &handle, uint8_t devIdx, uint8_t nameFeatIdx) {
    bool offline = false;
    bool fatal = false;
    std::array<uint8_t, kHidppLongLen> reply{};
    // Function 2: getDeviceType -> reply[4]
    const auto typeReq = hidppBuildLongRequest(devIdx, nameFeatIdx, static_cast<uint8_t>(0x20 | kSwId));
    if (!hidppTransact(handle, typeReq, reply, offline, fatal, 250)) {
        return std::nullopt;
    }
    return hidppMapDeviceType(reply[4]);
}

std::optional<BatteryResult> hidppReadFeatureBattery(IHidHandle &handle,
                                                     uint8_t devIdx,
                                                     uint16_t featureId,
                                                     uint8_t featureIdx,
                                                     bool &deviceOffline,
                                                     bool &fatalIo) {
    const uint8_t funcNibble = (featureId == kFeatureUnifiedBattery) ? 0x10 : 0x00;
    const auto req = hidppBuildLongRequest(devIdx, featureIdx, static_cast<uint8_t>(funcNibble | kSwId));
    std::array<uint8_t, kHidppLongLen> reply{};
    if (!hidppTransact(handle, req, reply, deviceOffline, fatalIo, 450)) {
        return std::nullopt;
    }
    const auto params = std::span<const uint8_t>(reply.data() + 4, kHidppLongLen - 4);
    switch (featureId) {
    case kFeatureUnifiedBattery: return hidppDecipherUnifiedBattery(params);
    case kFeatureBatteryStatus:  return hidppDecipherBatteryStatus(params);
    case kFeatureBatteryVoltage: return hidppDecipherBatteryVoltage(params);
    case kFeatureAdcMeasurement: return hidppDecipherAdcMeasurement(params);
    default: return std::nullopt;
    }
}

bool parseSourceId(const QString &sourceId, uint16_t &pidOut, uint8_t &devIdxOut, bool &isG435Out) {
    // Formats: "g435:0acb", "g435:0adf", "hidpp:0ac4:ff", "hidpp:c547:01"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() == 2 && parts[0] == QLatin1String("g435")) {
        bool ok = false;
        const uint p = parts[1].toUInt(&ok, 16);
        if (!ok || p > 0xFFFF) {
            return false;
        }
        pidOut = static_cast<uint16_t>(p);
        devIdxOut = kHidppDeviceDirect;
        isG435Out = true;
        return true;
    }
    if (parts.size() == 3 && parts[0] == QLatin1String("hidpp")) {
        bool okP = false;
        bool okD = false;
        const uint p = parts[1].toUInt(&okP, 16);
        const uint d = parts[2].toUInt(&okD, 16);
        if (!okP || !okD || p > 0xFFFF || d > 0xFF) {
            return false;
        }
        pidOut = static_cast<uint16_t>(p);
        devIdxOut = static_cast<uint8_t>(d);
        isG435Out = false;
        return true;
    }
    return false;
}

int scoreHidppNode(const HidNodeInfo &node) {
    int score = 0;
    if (node.readableWritable) score += 100;
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, kHidppLongReport)) score += 40;
    if (IHidTransport::descriptorHasReportId(node.reportDescriptor, kHidppShortReport)) score += 10;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00)) score += 20;
    if (IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF43)) score += 25;
    return score;
}

// ---------- G435 046d:0acb Realtek Bridge helpers ----------

constexpr uint8_t kAcbReportId = 6;
constexpr size_t kAcbFeatureLen = 64;
constexpr size_t kAcbOutputLen = 515;
constexpr uint8_t kAcbAckOk = 0x5A;
constexpr uint8_t kAcbAckAlready = 0xFE;

bool g435AcbBridge(IHidHandle &handle, uint8_t op0, uint8_t op1,
                   std::span<const uint8_t> body, uint8_t &ackOut, bool &fatalIo) {
    std::array<uint8_t, kAcbOutputLen> report{};
    report[0] = kAcbReportId;
    report[1] = op0;
    report[2] = op1;
    const size_t copyLen = std::min(body.size(), kAcbOutputLen - 3);
    if (copyLen > 0) {
        std::memcpy(report.data() + 3, body.data(), copyLen);
    }

    const int w = handle.sendOutputReport(report);
    if (w < 0) {
        fatalIo = isFatalErrno(-w);
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
    std::array<uint8_t, 64> rx{};
    for (int step = 0; step < 24; ++step) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const int leftMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const int n = handle.readReport(rx, std::clamp(leftMs, 1, 100));
        if (n < 0) {
            fatalIo = isFatalErrno(-n);
            return false;
        }
        if (n >= 2 && rx[0] == kAcbReportId) {
            ackOut = rx[1];
            return true;
        }
    }
    return false;
}

void g435AcbDrain(IHidHandle &handle) {
    for (int i = 0; i < 16; ++i) {
        std::array<uint8_t, kAcbFeatureLen> buf{};
        buf[0] = kAcbReportId;
        const int n = handle.getFeatureReport(buf);
        if (n < 2 || buf[1] == 0xFF) {
            break;
        }
    }
}

struct G435AcbSession {
    IHidHandle &handle;
    uint8_t seq = 1;
    bool active = false;

    ~G435AcbSession() {
        if (active) {
            uint8_t ack = 0;
            bool ignoredFatal = false;
            g435AcbBridge(handle, 0x08, 0x03, {}, ack, ignoredFatal);
        }
    }

    template <typename ParseFn>
    auto query(uint8_t category, uint8_t len, std::span<const uint8_t> payload,
               ParseFn parseFn, bool &fatalIo) -> decltype(parseFn(std::span<const uint8_t>{})) {
        const auto cmd = g435PaCommand(category, seq, len, payload);
        seq = static_cast<uint8_t>((seq % 127) + 1);

        std::vector<uint8_t> msg;
        msg.reserve(2 + cmd.size());
        msg.push_back(static_cast<uint8_t>(cmd.size() & 0xFF));
        msg.push_back(static_cast<uint8_t>((cmd.size() >> 8) & 0xFF));
        msg.insert(msg.end(), cmd.begin(), cmd.end());

        uint8_t ack = 0;
        if (!g435AcbBridge(handle, 0x04, 0x03, msg, ack, fatalIo)) {
            return std::nullopt;
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        for (int tries = 0; tries < 50; ++tries) {
            if (std::chrono::steady_clock::now() >= deadline) {
                break;
            }
            std::array<uint8_t, kAcbFeatureLen> buf{};
            buf[0] = kAcbReportId;
            const int n = handle.getFeatureReport(buf);
            if (n < 0) {
                fatalIo = isFatalErrno(-n);
                return std::nullopt;
            }
            if (n >= 2 && buf[1] != 0xFF) {
                if (auto parsed = parseFn(std::span<const uint8_t>(buf.data(), static_cast<size_t>(n)))) {
                    return parsed;
                }
                continue;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return std::nullopt;
    }
};

bool g435AdfTransact(IHidHandle &handle, const std::array<uint8_t, 64> &frame,
                     int waitMs, std::vector<uint8_t> &repliesOut, bool &fatalIo) {
    std::array<uint8_t, 65> out{};
    out[0] = 0x00;
    std::memcpy(out.data() + 1, frame.data(), frame.size());
    const int w = handle.writeReport(out);
    if (w < 0) {
        fatalIo = isFatalErrno(-w);
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
    std::array<uint8_t, 65> rx{};
    for (int step = 0; step < 16; ++step) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const int leftMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const int n = handle.readReport(rx, std::max(1, leftMs));
        if (n < 0) {
            fatalIo = isFatalErrno(-n);
            return false;
        }
        if (n == 0) {
            break;
        }
        repliesOut.insert(repliesOut.end(), rx.begin(), rx.begin() + n);
    }
    return true;
}

} // namespace

// ===================== Pure G435 Protocol Functions =====================

uint16_t g435Crc16Xmodem(std::span<const uint8_t> data) {
    uint16_t crc = 0;
    for (uint8_t byte : data) {
        crc ^= static_cast<uint16_t>(byte) << 8;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x8000u) ? static_cast<uint16_t>((crc << 1) ^ 0x1021u)
                                  : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

std::vector<uint8_t> g435PaCommand(uint8_t category, uint8_t seq, uint8_t len,
                                   std::span<const uint8_t> payload) {
    std::vector<uint8_t> cmd;
    cmd.reserve(5 + payload.size());
    cmd.push_back(0x50); // 'P'
    cmd.push_back(0x41); // 'A'
    cmd.push_back(category);
    cmd.push_back(seq);
    cmd.push_back(len);
    cmd.insert(cmd.end(), payload.begin(), payload.end());
    return cmd;
}

std::array<uint8_t, 64> g435AdfFrame(uint8_t cmd, std::span<const uint8_t> body) {
    std::array<uint8_t, 64> frame{};
    const size_t bodyLen = std::min<size_t>(body.size(), 60);
    frame[0] = cmd;
    frame[1] = static_cast<uint8_t>(bodyLen);
    if (bodyLen > 0) {
        std::memcpy(frame.data() + 4, body.data(), bodyLen);
    }
    const uint16_t crc = g435Crc16Xmodem(frame);
    frame[2] = static_cast<uint8_t>(crc & 0xFF);
    frame[3] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    return frame;
}

std::optional<uint16_t> g435ParseBatteryRaw(std::span<const uint8_t> buf) {
    if (buf.size() < 7) {
        return std::nullopt;
    }
    for (size_t i = 0; i + 7 <= buf.size(); ++i) {
        if (buf[i] == 0x07 && buf[i + 1] == 0x00 && buf[i + 2] == kG435CatOta &&
            (buf[i + 3] & 0x80) != 0 && buf[i + 4] == 0x00) {
            return static_cast<uint16_t>(buf[i + 5] | (static_cast<uint16_t>(buf[i + 6]) << 8));
        }
    }
    return std::nullopt;
}

bool g435IsBatteryMv(uint16_t mv) {
    return mv >= 2500 && mv <= 4600;
}

std::optional<uint16_t> g435ParseBatteryMv(std::span<const uint8_t> buf) {
    const auto raw = g435ParseBatteryRaw(buf);
    if (raw.has_value() && g435IsBatteryMv(*raw)) {
        return raw;
    }
    return std::nullopt;
}

std::optional<uint8_t> g435ParseRemoteValue(std::span<const uint8_t> buf, uint8_t cmd) {
    if (buf.size() < 4) {
        return std::nullopt;
    }
    for (size_t i = 0; i + 4 <= buf.size(); ++i) {
        if (buf[i] == 0x02 && buf[i + 1] == 0x00 && buf[i + 2] == cmd) {
            return buf[i + 3];
        }
    }
    return std::nullopt;
}

int g435MillivoltsToPercent(uint16_t mv) {
    static constexpr std::array<std::pair<uint16_t, int>, 16> kCurve{{
        {4200, 100}, {4150, 95}, {4100, 90}, {4050, 85},
        {4000, 80},  {3950, 75}, {3900, 70}, {3850, 62},
        {3800, 55},  {3750, 45}, {3700, 35}, {3650, 25},
        {3600, 15},  {3550, 10}, {3500, 5},  {3400, 0},
    }};
    if (mv >= kCurve.front().first) {
        return 100;
    }
    for (size_t i = 0; i + 1 < kCurve.size(); ++i) {
        const auto [hiMv, hiPct] = kCurve[i];
        const auto [loMv, loPct] = kCurve[i + 1];
        if (mv >= loMv) {
            const double t = static_cast<double>(mv - loMv) / static_cast<double>(hiMv - loMv);
            return std::clamp<int>(static_cast<int>(std::lround(loPct + t * (hiPct - loPct))), 0, 100);
        }
    }
    return 0;
}

bool isG435AudioBusy(const QString &asoundDir) {
#ifdef Q_OS_WIN
    if (asoundDir == QLatin1String("/proc/asound") && !QDir(asoundDir).exists()) {
        // Check active WASAPI audio sessions on any Logitech G435 endpoint so ACB polling
        // never interrupts active playback or voice calls on Windows.
        constexpr GUID kClsidMMDeviceEnumerator = {
            0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
        constexpr GUID kIidIMMDeviceEnumerator = {
            0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
        constexpr GUID kIidIAudioSessionManager2 = {
            0x77AA99A0, 0x1BD6, 0x484F, {0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F}};
        constexpr PROPERTYKEY kPkeyFriendlyName = {
            {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

        const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool shouldUninit = (hrInit == S_OK || hrInit == S_FALSE);
        bool busy = false;

        IMMDeviceEnumerator *enumerator = nullptr;
        if (SUCCEEDED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                       kIidIMMDeviceEnumerator,
                                       reinterpret_cast<void **>(&enumerator))) &&
            enumerator) {
            IMMDeviceCollection *collection = nullptr;
            if (SUCCEEDED(enumerator->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &collection)) &&
                collection) {
                UINT count = 0;
                collection->GetCount(&count);
                for (UINT i = 0; i < count && !busy; ++i) {
                    IMMDevice *dev = nullptr;
                    if (FAILED(collection->Item(i, &dev)) || !dev) {
                        continue;
                    }
                    bool isG435 = false;
                    IPropertyStore *props = nullptr;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        if (SUCCEEDED(props->GetValue(kPkeyFriendlyName, &pv)) &&
                            pv.vt == VT_LPWSTR && pv.pwszVal) {
                            const QString fname = QString::fromWCharArray(pv.pwszVal);
                            isG435 = fname.contains(QLatin1String("G435"), Qt::CaseInsensitive);
                        }
                        PropVariantClear(&pv);
                        props->Release();
                    }
                    if (isG435) {
                        IAudioSessionManager2 *mgr = nullptr;
                        if (SUCCEEDED(dev->Activate(kIidIAudioSessionManager2, CLSCTX_ALL,
                                                    nullptr, reinterpret_cast<void **>(&mgr))) &&
                            mgr) {
                            IAudioSessionEnumerator *sessions = nullptr;
                            if (SUCCEEDED(mgr->GetSessionEnumerator(&sessions)) && sessions) {
                                int scount = 0;
                                sessions->GetCount(&scount);
                                for (int s = 0; s < scount; ++s) {
                                    IAudioSessionControl *ctrl = nullptr;
                                    if (SUCCEEDED(sessions->GetSession(s, &ctrl)) && ctrl) {
                                        AudioSessionState state = AudioSessionStateInactive;
                                        if (SUCCEEDED(ctrl->GetState(&state)) &&
                                            state == AudioSessionStateActive) {
                                            busy = true;
                                        }
                                        ctrl->Release();
                                        if (busy) {
                                            break;
                                        }
                                    }
                                }
                                sessions->Release();
                            }
                            mgr->Release();
                        }
                    }
                    dev->Release();
                }
                collection->Release();
            }
            enumerator->Release();
        }
        if (shouldUninit) {
            CoUninitialize();
        }
        return busy;
    }
#endif
    QDir root(asoundDir);
    if (!root.exists()) {
        return false;
    }
    const QStringList cards = root.entryList({QStringLiteral("card*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &card : cards) {
        QFile usbIdFile(root.filePath(card + QStringLiteral("/usbid")));
        if (!usbIdFile.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString usbId = QString::fromUtf8(usbIdFile.readAll()).trimmed().toLower();
        if (usbId != QLatin1String("046d:0acb") && usbId != QLatin1String("046d:0adf")) {
            continue;
        }

        QDir cardDir(root.filePath(card));
        const QStringList pcms = cardDir.entryList({QStringLiteral("pcm*")}, QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &pcm : pcms) {
            QDir pcmDir(cardDir.filePath(pcm));
            const QStringList subs = pcmDir.entryList({QStringLiteral("sub*")}, QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QString &sub : subs) {
                QFile statusFile(pcmDir.filePath(sub + QStringLiteral("/status")));
                if (statusFile.open(QIODevice::ReadOnly)) {
                    const QByteArray status = statusFile.readAll();
                    if (status.contains("RUNNING")) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

// ===================== Pure HID++ 2.0 Protocol Functions =====================

std::array<uint8_t, kHidppLongLen> hidppBuildLongRequest(uint8_t deviceIndex,
                                                         uint8_t featureIndex,
                                                         uint8_t funcSwId,
                                                         uint8_t p0,
                                                         uint8_t p1,
                                                         uint8_t p2) {
    std::array<uint8_t, kHidppLongLen> req{};
    req[0] = kHidppLongReport;
    req[1] = deviceIndex;
    req[2] = featureIndex;
    req[3] = funcSwId;
    req[4] = p0;
    req[5] = p1;
    req[6] = p2;
    return req;
}

std::optional<BatteryResult> hidppDecipherUnifiedBattery(std::span<const uint8_t> params) {
    if (params.size() < 3) {
        return std::nullopt;
    }
    const uint8_t dischargePct = params[0];
    const uint8_t levelMask = params[1];
    const uint8_t statusByte = params[2];

    int pct = -1;
    if (dischargePct > 0 && dischargePct <= 100) {
        pct = dischargePct;
    } else if (levelMask & 0x08) {
        pct = 90; // FULL
    } else if (levelMask & 0x04) {
        pct = 50; // GOOD
    } else if (levelMask & 0x02) {
        pct = 20; // LOW
    } else if (levelMask & 0x01) {
        pct = 5;  // CRITICAL
    }
    if (pct < 0) {
        return std::nullopt;
    }
    // Unified Battery status: 0=discharging, 1=recharging, 2=almost full, 3=full, 4=slow recharge
    const bool charging = (statusByte == 1 || statusByte == 2 || statusByte == 4);
    return BatteryResult{pct, charging, std::nullopt};
}

std::optional<BatteryResult> hidppDecipherBatteryStatus(std::span<const uint8_t> params) {
    if (params.size() < 3) {
        return std::nullopt;
    }
    const uint8_t pct = params[0];
    const uint8_t statusByte = params[2];
    if (pct == 0 || pct > 100) {
        return std::nullopt;
    }
    const bool charging = (statusByte == 1 || statusByte == 2 || statusByte == 4);
    return BatteryResult{pct, charging, std::nullopt};
}

std::optional<BatteryResult> hidppDecipherBatteryVoltage(std::span<const uint8_t> params) {
    if (params.size() < 3) {
        return std::nullopt;
    }
    const uint16_t mv = static_cast<uint16_t>((static_cast<uint16_t>(params[0]) << 8) | params[1]);
    const uint8_t flags = params[2];
    if (mv < 2000 || mv > 5000) {
        return std::nullopt;
    }
    const bool charging = ((flags & 0x80u) != 0) && ((flags & 0x03u) != 0x02u); // bit7 recharging, not full
    const int pct = ((flags & 0x80u) != 0 && (flags & 0x03u) == 0x02u) ? 100 : hidppVoltageToPercent(mv);
    return BatteryResult{pct, charging, static_cast<int>(mv)};
}

std::optional<BatteryResult> hidppDecipherAdcMeasurement(std::span<const uint8_t> params) {
    if (params.size() < 3) {
        return std::nullopt;
    }
    const uint16_t mv = static_cast<uint16_t>((static_cast<uint16_t>(params[0]) << 8) | params[1]);
    const uint8_t flags = params[2];
    if (mv < 2000 || mv > 5000) {
        return std::nullopt;
    }
    // HeadsetControl/Solaar: bit 0 = valid/powered (or state 0x01=discharging, 0x03=charging)
    if ((flags & 0x01u) == 0 && flags != 0x03u) {
        return std::nullopt;
    }
    const bool charging = (flags & 0x02u) != 0;
    return BatteryResult{hidppVoltageToPercent(mv), charging, static_cast<int>(mv)};
}

int hidppVoltageToPercent(uint16_t mv) {
    // Solaar Li-Po discharge curve (millivolts -> %)
    static constexpr std::array<std::pair<uint16_t, int>, 11> kCurve{{
        {4186, 100}, {4067, 90}, {3989, 80}, {3922, 70}, {3859, 60},
        {3811, 50},  {3778, 40}, {3751, 30}, {3717, 20}, {3671, 10}, {3500, 0},
    }};
    if (mv >= kCurve.front().first) {
        return 100;
    }
    for (size_t i = 0; i + 1 < kCurve.size(); ++i) {
        const auto [hiMv, hiPct] = kCurve[i];
        const auto [loMv, loPct] = kCurve[i + 1];
        if (mv >= loMv) {
            const double t = static_cast<double>(mv - loMv) / static_cast<double>(hiMv - loMv);
            return std::clamp<int>(static_cast<int>(std::lround(loPct + t * (hiPct - loPct))), 0, 100);
        }
    }
    return 0;
}

IconType hidppMapDeviceType(uint8_t deviceType) {
    switch (deviceType) {
    case 0: // Keyboard
    case 1: // Remote control
    case 2: // Numpad
        return IconType::Keyboard;
    case 3: // Mouse
    case 4: // Touchpad
    case 5: // Trackball
        return IconType::Mouse;
    case 6: // Presenter
        return IconType::Generic;
    case 8: // Headset
        return IconType::Headphones;
    default:
        return IconType::Generic;
    }
}

IconType guessLogitechIcon(uint16_t pid, const QString &name) {
    if (isKnownHeadsetPid(pid)) {
        return IconType::Headphones;
    }
    const QString lower = name.toLower();
    if (lower.contains(QLatin1String("headset")) || lower.contains(QLatin1String("headphone")) ||
        lower.contains(QLatin1String("g435")) || lower.contains(QLatin1String("g535")) ||
        lower.contains(QLatin1String("g733")) || lower.contains(QLatin1String("g735")) ||
        lower.contains(QLatin1String("g933")) || lower.contains(QLatin1String("g935")) ||
        lower.contains(QLatin1String("g533")) || lower.contains(QLatin1String("zone ")) ||
        lower.contains(QLatin1String("astro"))) {
        return IconType::Headphones;
    }
    if (lower.contains(QLatin1String("keyboard")) || lower.contains(QLatin1String("keys")) ||
        lower.contains(QLatin1String("g915")) || lower.contains(QLatin1String("g715")) ||
        lower.contains(QLatin1String("g515")) || lower.contains(QLatin1String("k380")) ||
        lower.contains(QLatin1String("pop keys"))) {
        return IconType::Keyboard;
    }
    if (lower.contains(QLatin1String("mouse")) || lower.contains(QLatin1String("superlight")) ||
        lower.contains(QLatin1String("g305")) || lower.contains(QLatin1String("g502")) ||
        lower.contains(QLatin1String("g703")) || lower.contains(QLatin1String("g903")) ||
        lower.contains(QLatin1String("g pro")) || lower.contains(QLatin1String("mx master")) ||
        lower.contains(QLatin1String("mx anywhere")) || lower.contains(QLatin1String("mx vertical")) ||
        lower.contains(QLatin1String("lift")) || lower.contains(QLatin1String("m720"))) {
        return IconType::Mouse;
    }
    return IconType::Generic;
}

} // namespace logitech

// ===================== LogitechHidppProvider =====================

LogitechHidppProvider::LogitechHidppProvider(std::shared_ptr<IHidTransport> transport, QString asoundDir)
    : m_transport(std::move(transport)), m_asoundDir(std::move(asoundDir)) {}

QList<DiscoveredDevice> LogitechHidppProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    QHash<uint16_t, QList<HidNodeInfo>> byPid;
    for (const HidNodeInfo &node : allNodes) {
        if (node.vendorId == logitech::kVendorId) {
            byPid[node.productId].append(node);
        }
    }

    for (auto it = byPid.constBegin(); it != byPid.constEnd(); ++it) {
        const uint16_t pid = it.key();
        const QList<HidNodeInfo> &nodes = it.value();

        // 1. Logitech G435 LIGHTSPEED (046d:0acb / 046d:0adf)
        if (pid == logitech::kPidG435Acb || pid == logitech::kPidG435Adf) {
            const uint16_t wantPage = (pid == logitech::kPidG435Acb) ? 0xFFC0 : 0xFF00;
            const HidNodeInfo *bestNode = &nodes.first();
            for (const HidNodeInfo &n : nodes) {
                if (IHidTransport::descriptorHasUsagePage(n.reportDescriptor, wantPage) ||
                    (pid == logitech::kPidG435Acb && IHidTransport::descriptorHasReportId(n.reportDescriptor, 6))) {
                    bestNode = &n;
                    break;
                }
            }

            DiscoveredDevice dev;
            const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));
            dev.id = QStringLiteral("logitech-g435-") + pidHex;
            dev.defaultName = QStringLiteral("Logitech G435");
            dev.icon = IconType::Headphones;
            dev.provider = providerType();
            dev.sourceId = QStringLiteral("g435:") + pidHex;
            dev.claimedVidPids = {formatVidPidLower(logitech::kVendorId, pid)};

            if (!bestNode->readableWritable) {
                dev.connected = false;
                dev.permissionDenied = true;
                dev.permissionHint = IHidTransport::formatUdevHint(logitech::kVendorId, pid);
            } else {
                dev.connected = true;
                // Do not interrupt live audio on 0acb during Settings dialog refresh; use cached or idle poll
                if (auto reading = pollG435(pid, nodes, false)) {
                    dev.batteryPercent = reading->batteryPercent;
                }
            }
            result.append(dev);
            continue;
        }

        // 2. Standard Logitech HID++ 2.0 devices (Lightspeed / Unifying / Bolt / Headsets)
        QList<HidNodeInfo> hidppNodes;
        for (const HidNodeInfo &n : nodes) {
            if (IHidTransport::descriptorHasReportId(n.reportDescriptor, logitech::kHidppLongReport) ||
                IHidTransport::descriptorHasReportId(n.reportDescriptor, logitech::kHidppShortReport)) {
                hidppNodes.append(n);
            }
        }
        if (hidppNodes.isEmpty()) {
            continue;
        }
        std::sort(hidppNodes.begin(), hidppNodes.end(), [](const HidNodeInfo &a, const HidNodeInfo &b) {
            return logitech::scoreHidppNode(a) > logitech::scoreHidppNode(b);
        });

        const HidNodeInfo &primary = hidppNodes.first();
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

        if (!primary.readableWritable) {
            DiscoveredDevice dev;
            dev.id = QStringLiteral("logitech-hidpp-%1-ff").arg(pidHex);
            const QString known = logitech::knownModelName(pid);
            dev.defaultName = known.isEmpty()
                                  ? (primary.hidName.isEmpty() ? QStringLiteral("Logitech HID++ (%1)").arg(pidHex) : primary.hidName)
                                  : known;
            dev.icon = logitech::guessLogitechIcon(pid, dev.defaultName);
            dev.provider = providerType();
            dev.sourceId = QStringLiteral("hidpp:%1:ff").arg(pidHex);
            dev.claimedVidPids = {formatVidPidLower(logitech::kVendorId, pid)};
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = IHidTransport::formatUdevHint(logitech::kVendorId, pid);
            result.append(dev);
            continue;
        }

        // Probe direct (0xFF) first, and receiver slots (1..6) for Unifying/Bolt/Lightspeed receivers
        QList<uint8_t> indicesToProbe;
        indicesToProbe.append(logitech::kHidppDeviceDirect);
        if (logitech::isMultiDeviceReceiverPid(pid)) {
            for (uint8_t idx = 1; idx <= 6; ++idx) {
                indicesToProbe.append(idx);
            }
        }

        auto handle = m_transport->openNode(primary.devPath);
        if (!handle) {
            continue;
        }

        for (uint8_t devIdx : indicesToProbe) {
            bool offline = false;
            bool fatal = false;

            std::optional<logitech::BatteryResult> batt;
            static constexpr std::array<uint16_t, 4> kBatteryFeatures{
                logitech::kFeatureUnifiedBattery,
                logitech::kFeatureBatteryStatus,
                logitech::kFeatureBatteryVoltage,
                logitech::kFeatureAdcMeasurement,
            };

            uint16_t matchedFeatId = 0;
            uint8_t matchedFeatIdx = 0;
            for (uint16_t featId : kBatteryFeatures) {
                auto featIdx = logitech::hidppGetFeatureIndex(*handle, devIdx, featId, offline, fatal);
                if (fatal || offline) {
                    break;
                }
                if (featIdx.has_value()) {
                    matchedFeatId = featId;
                    matchedFeatIdx = *featIdx;
                    batt = logitech::hidppReadFeatureBattery(*handle, devIdx, featId, *featIdx, offline, fatal);
                    break;
                }
            }

            // Legacy static HID++ headset fallback (G535, G533, G933/G935/G733, G Pro X)
            bool legacyMatched = false;
            if (!matchedFeatIdx && devIdx == logitech::kHidppDeviceDirect) {
                if (auto legacy = logitech::legacyHeadsetCommand(pid)) {
                    const auto req = logitech::hidppBuildLongRequest(devIdx, legacy->featureIdx, legacy->funcSw);
                    std::array<uint8_t, logitech::kHidppLongLen> reply{};
                    if (logitech::hidppTransact(*handle, req, reply, offline, fatal, 450)) {
                        const auto params = std::span<const uint8_t>(reply.data() + 4, logitech::kHidppLongLen - 4);
                        batt = logitech::hidppDecipherAdcMeasurement(params);
                        legacyMatched = true;
                    } else if (offline) {
                        legacyMatched = true; // Headset off, dongle present
                    }
                }
            }

            if (!matchedFeatIdx && !legacyMatched) {
                continue;
            }

            QString name = logitech::knownModelName(pid);
            IconType icon = logitech::guessLogitechIcon(pid, name.isEmpty() ? primary.hidName : name);

            if (auto nameFeat = logitech::hidppGetFeatureIndex(*handle, devIdx, logitech::kFeatureDeviceName, offline, fatal)) {
                if (auto queriedName = logitech::hidppReadDeviceName(*handle, devIdx, *nameFeat)) {
                    name = *queriedName;
                }
                if (auto queriedIcon = logitech::hidppReadDeviceIcon(*handle, devIdx, *nameFeat)) {
                    if (*queriedIcon != IconType::Generic) {
                        icon = *queriedIcon;
                    }
                }
            }
            if (name.isEmpty()) {
                name = primary.hidName.isEmpty() ? QStringLiteral("Logitech (%1)").arg(pidHex) : primary.hidName;
            }
            if (icon == IconType::Generic) {
                icon = logitech::guessLogitechIcon(pid, name);
            }

            const QString idxHex = QStringLiteral("%1").arg(devIdx, 2, 16, QLatin1Char('0'));
            const QString sourceId = QStringLiteral("hidpp:%1:%2").arg(pidHex, idxHex);
            if (matchedFeatIdx) {
                m_featureCache[sourceId] = HidppFeatureCache{matchedFeatId, matchedFeatIdx, true};
            }

            DiscoveredDevice dev;
            dev.id = QStringLiteral("logitech-hidpp-%1-%2").arg(pidHex, idxHex);
            dev.defaultName = name;
            dev.icon = icon;
            dev.provider = providerType();
            dev.sourceId = sourceId;
            dev.claimedVidPids = {formatVidPidLower(logitech::kVendorId, pid)};
            dev.connected = true;
            if (batt.has_value()) {
                dev.batteryPercent = batt->percent;
            }
            result.append(dev);

            // If direct 0xFF succeeded on a dedicated non-receiver dongle, skip slot probing
            if (devIdx == logitech::kHidppDeviceDirect && !logitech::isMultiDeviceReceiverPid(pid)) {
                break;
            }
        }
    }

    return result;
}

std::optional<DeviceReading> LogitechHidppProvider::pollDevice(const QString &sourceId,
                                                               bool forceSettingsRefresh) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t pid = 0;
    uint8_t devIdx = logitech::kHidppDeviceDirect;
    bool isG435 = false;
    if (!logitech::parseSourceId(sourceId, pid, devIdx, isG435)) {
        return std::nullopt;
    }

    QList<HidNodeInfo> matchingNodes;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (node.vendorId == logitech::kVendorId && node.productId == pid) {
            matchingNodes.append(node);
        }
    }
    if (matchingNodes.isEmpty()) {
        if (isG435) {
            m_g435Cache[pid].chargingTracker.reset();
        }
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    if (isG435) {
        return pollG435(pid, matchingNodes, forceSettingsRefresh);
    }
    return pollHidpp(pid, devIdx, matchingNodes);
}

std::optional<DeviceReading> LogitechHidppProvider::pollG435(uint16_t pid,
                                                             const QList<HidNodeInfo> &nodes,
                                                             bool forceRefresh) {
    const uint16_t wantPage = (pid == logitech::kPidG435Acb) ? 0xFFC0 : 0xFF00;
    const HidNodeInfo *target = &nodes.first();
    for (const HidNodeInfo &n : nodes) {
        if (IHidTransport::descriptorHasUsagePage(n.reportDescriptor, wantPage) ||
            (pid == logitech::kPidG435Acb && IHidTransport::descriptorHasReportId(n.reportDescriptor, 6))) {
            target = &n;
            break;
        }
    }

    if (pid == logitech::kPidG435Acb) {
        return pollG435Acb(*target, forceRefresh);
    }
    return pollG435Adf(*target, forceRefresh);
}

std::optional<DeviceReading> LogitechHidppProvider::pollG435Acb(const HidNodeInfo &node, bool forceRefresh) {
    constexpr auto kNormalPollInterval = std::chrono::minutes(3);
    constexpr auto kMaxDeferWhileAudio = std::chrono::minutes(15);
    constexpr auto kRetryInterval = std::chrono::seconds(60);
    constexpr auto kForceDebounce = std::chrono::seconds(2);

    G435Cache &cache = m_g435Cache[logitech::kPidG435Acb];
    const auto now = std::chrono::steady_clock::now();

    if (forceRefresh && cache.hasPolledOnce &&
        cache.lastReading.has_value() && cache.lastReading->batteryPercent.has_value() &&
        (now - cache.lastSuccess) < kForceDebounce) {
        return cache.lastReading;
    }

    if (!forceRefresh && cache.hasPolledOnce) {
        const auto sinceSuccess = now - cache.lastSuccess;
        const auto sinceAttempt = now - cache.lastAttempt;
        if (cache.lastReading.has_value() && cache.lastReading->batteryPercent.has_value()) {
            if (sinceSuccess < kNormalPollInterval) {
                return cache.lastReading;
            }
            if (logitech::isG435AudioBusy(m_asoundDir) && sinceSuccess < kMaxDeferWhileAudio) {
                return cache.lastReading;
            }
        } else {
            if (sinceAttempt < kRetryInterval) {
                return cache.lastReading;
            }
            if (logitech::isG435AudioBusy(m_asoundDir) && sinceAttempt < kMaxDeferWhileAudio) {
                return cache.lastReading;
            }
        }
    }

    cache.hasPolledOnce = true;
    cache.lastAttempt = now;

    if (logitech::logiDebugEnabled()) {
        std::fprintf(stderr, "[g435] polling 046d:0acb via %s (force=%d, audioBusy=%d)\n",
                     node.devPath.toUtf8().constData(),
                     forceRefresh ? 1 : 0,
                     logitech::isG435AudioBusy(m_asoundDir) ? 1 : 0);
    }

    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return cache.lastReading;
    }

    bool fatalIo = false;
    uint8_t ack = 0;
    if (!logitech::g435AcbBridge(*handle, 0x01, 0x03, {}, ack, fatalIo)) {
        if (logitech::logiDebugEnabled()) {
            std::fprintf(stderr, "[g435] enter bootloader failed (fatal=%d)\n", fatalIo ? 1 : 0);
        }
        if (fatalIo) {
            DeviceReading disc;
            disc.state = DeviceState::Disconnected;
            return disc;
        }
        return cache.lastReading;
    }
    if (logitech::logiDebugEnabled()) {
        std::fprintf(stderr, "[g435] enter bootloader ack=0x%02x\n", ack);
    }

    logitech::G435AcbSession session{*handle, 1, true};
    logitech::g435AcbDrain(*handle);

    // CRITICAL: Never send GET_BATTERY first! Always query REMOTE_GET_CONNECT_STATUS first.
    const std::array<uint8_t, 1> connPayload{logitech::kG435RemoteGetConnect};
    const auto connected = session.query(
        logitech::kG435CatWireless, 1, connPayload,
        [](std::span<const uint8_t> b) {
            return logitech::g435ParseRemoteValue(b, logitech::kG435RemoteGetConnect);
        },
        fatalIo);
    if (logitech::logiDebugEnabled()) {
        std::fprintf(stderr, "[g435] connect_status=%s (fatal=%d)\n",
                     connected.has_value() ? std::to_string(*connected).c_str() : "none",
                     fatalIo ? 1 : 0);
    }
    if (fatalIo) {
        cache.chargingTracker.reset();
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }
    if (connected.has_value() && *connected == 0) {
        cache.chargingTracker.reset();
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        cache.lastReading = slp;
        return slp;
    }

    const std::array<uint8_t, 2> battPayload{0x00, 0x31};
    auto rawMv = session.query(logitech::kG435CatOta, 1, battPayload, logitech::g435ParseBatteryRaw, fatalIo);
    if (logitech::logiDebugEnabled()) {
        std::fprintf(stderr, "[g435] battery_raw #1=%s\n",
                     rawMv.has_value() ? std::to_string(*rawMv).c_str() : "none");
    }
    if (!rawMv.has_value() || !logitech::g435IsBatteryMv(*rawMv)) {
        // Switch dongle to remote mode 1 so OTA GET_BATTERY reaches the headset
        if (logitech::logiDebugEnabled()) {
            std::fprintf(stderr, "[g435] setting remote_mode=1 and retrying GET_BATTERY\n");
        }
        const std::array<uint8_t, 2> modePayload{logitech::kG435RemoteSetMode, 0x01};
        session.query(
            logitech::kG435CatWireless, 2, modePayload,
            [](std::span<const uint8_t>) -> std::optional<bool> { return true; },
            fatalIo);
        if (!fatalIo) {
            rawMv = session.query(logitech::kG435CatOta, 1, battPayload, logitech::g435ParseBatteryRaw, fatalIo);
            if (logitech::logiDebugEnabled()) {
                std::fprintf(stderr, "[g435] battery_raw #2=%s\n",
                             rawMv.has_value() ? std::to_string(*rawMv).c_str() : "none");
            }
        }
    }

    if (rawMv.has_value() && logitech::g435IsBatteryMv(*rawMv)) {
        const auto nowSteady = std::chrono::steady_clock::now();
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  nowSteady.time_since_epoch())
                                  .count();
        const bool charging = cache.chargingTracker.updateVoltage(*rawMv, nowMs);
        DeviceReading r;
        r.state = charging ? DeviceState::Charging : DeviceState::Active;
        r.voltageMv = static_cast<int>(*rawMv);
        r.batteryPercent = logitech::g435MillivoltsToPercent(*rawMv);
        if (logitech::logiDebugEnabled()) {
            std::fprintf(stderr, "[g435] ok: %d%% (%d mV, charging=%d)\n",
                         *r.batteryPercent, *r.voltageMv, charging ? 1 : 0);
        }
        cache.lastReading = r;
        cache.lastSuccess = nowSteady;
        return r;
    }

    if (fatalIo) {
        cache.chargingTracker.reset();
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }
    DeviceReading slp;
    slp.state = DeviceState::Sleeping;
    if (!cache.lastReading.has_value()) {
        cache.chargingTracker.reset();
    }
    return cache.lastReading.has_value() ? cache.lastReading : std::optional<DeviceReading>{slp};
}

std::optional<DeviceReading> LogitechHidppProvider::pollG435Adf(const HidNodeInfo &node, bool forceRefresh) {
    constexpr auto kAdfInterval = std::chrono::seconds(30);
    G435Cache &cache = m_g435Cache[logitech::kPidG435Adf];
    const auto now = std::chrono::steady_clock::now();
    if (!forceRefresh && cache.hasPolledOnce && (now - cache.lastAttempt) < kAdfInterval) {
        return cache.lastReading;
    }
    cache.hasPolledOnce = true;
    cache.lastAttempt = now;

    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return cache.lastReading;
    }

    static constexpr std::array<uint8_t, 19> kSessionInit{
        0x50, 0x41, 0x06, 0x01, 0x0D, 0x00, 0x25, 0x34, 0x12, 0x5A,
        0x5A, 0x01, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x00, 0x00,
    };

    bool fatalIo = false;
    std::vector<uint8_t> replies;
    const std::array<uint8_t, 1> one{0x01};
    const std::array<uint8_t, 1> two{0x02};

    logitech::g435AdfTransact(*handle, logitech::g435AdfFrame(0x84, one), 50, replies, fatalIo);
    if (!fatalIo) logitech::g435AdfTransact(*handle, logitech::g435AdfFrame(0x85, one), 50, replies, fatalIo);
    if (!fatalIo) logitech::g435AdfTransact(*handle, logitech::g435AdfFrame(0x80, kSessionInit), 350, replies, fatalIo);

    uint8_t seq = 2;
    auto sendPa = [&](uint8_t cat, uint8_t len, std::span<const uint8_t> payload, int waitMs) {
        if (fatalIo) return;
        const auto cmd = logitech::g435PaCommand(cat, seq, len, payload);
        seq = static_cast<uint8_t>((seq % 127) + 1);
        logitech::g435AdfTransact(*handle, logitech::g435AdfFrame(0x80, cmd), waitMs, replies, fatalIo);
    };

    const std::array<uint8_t, 1> getMode{logitech::kG435RemoteGetMode};
    const std::array<uint8_t, 2> setMode1{logitech::kG435RemoteSetMode, 0x01};
    const std::array<uint8_t, 2> getBatt{0x00, 0x31};

    sendPa(logitech::kG435CatWireless, 1, getMode, 100);
    sendPa(logitech::kG435CatWireless, 2, setMode1, 100);
    sendPa(logitech::kG435CatWireless, 1, getMode, 100);
    replies.clear();
    sendPa(logitech::kG435CatOta, 1, getBatt, 250);
    if (!fatalIo) {
        std::vector<uint8_t> closeReplies;
        logitech::g435AdfTransact(*handle, logitech::g435AdfFrame(0x85, two), 50, closeReplies, fatalIo);
    }

    if (auto mv = logitech::g435ParseBatteryMv(replies)) {
        const auto nowSteady = std::chrono::steady_clock::now();
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  nowSteady.time_since_epoch())
                                  .count();
        const bool charging = cache.chargingTracker.updateVoltage(*mv, nowMs);
        DeviceReading r;
        r.state = charging ? DeviceState::Charging : DeviceState::Active;
        r.voltageMv = static_cast<int>(*mv);
        r.batteryPercent = logitech::g435MillivoltsToPercent(*mv);
        cache.lastReading = r;
        cache.lastSuccess = nowSteady;
        return r;
    }

    cache.chargingTracker.reset();
    if (fatalIo) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }
    DeviceReading slp;
    slp.state = DeviceState::Sleeping;
    return slp;
}

std::optional<DeviceReading> LogitechHidppProvider::pollHidpp(uint16_t pid,
                                                              uint8_t deviceIndex,
                                                              const QList<HidNodeInfo> &nodes) {
    QList<HidNodeInfo> sorted = nodes;
    std::sort(sorted.begin(), sorted.end(), [](const HidNodeInfo &a, const HidNodeInfo &b) {
        return logitech::scoreHidppNode(a) > logitech::scoreHidppNode(b);
    });

    const QString cacheKey = QStringLiteral("hidpp:%1:%2")
                                 .arg(pid, 4, 16, QLatin1Char('0'))
                                 .arg(deviceIndex, 2, 16, QLatin1Char('0'));

    for (const HidNodeInfo &node : sorted) {
        if (!IHidTransport::descriptorHasReportId(node.reportDescriptor, logitech::kHidppLongReport) &&
            !IHidTransport::descriptorHasReportId(node.reportDescriptor, logitech::kHidppShortReport)) {
            continue;
        }
        auto handle = m_transport->openNode(node.devPath);
        if (!handle) {
            continue;
        }

        bool offline = false;
        bool fatal = false;

        // 1. Try cached HID++ 2.0 feature first
        if (m_featureCache.contains(cacheKey) && m_featureCache[cacheKey].valid) {
            const auto &cached = m_featureCache[cacheKey];
            if (auto batt = logitech::hidppReadFeatureBattery(*handle, deviceIndex,
                                                              cached.featureId, cached.featureIndex,
                                                              offline, fatal)) {
                DeviceReading r;
                r.state = batt->charging ? DeviceState::Charging : DeviceState::Active;
                r.batteryPercent = batt->percent;
                r.voltageMv = batt->voltageMv;
                return r;
            }
            if (offline) {
                DeviceReading slp;
                slp.state = DeviceState::Sleeping;
                return slp;
            }
            if (fatal) {
                DeviceReading disc;
                disc.state = DeviceState::Disconnected;
                return disc;
            }
        }

        // 2. Dynamic HID++ 2.0 feature discovery
        static constexpr std::array<uint16_t, 4> kBatteryFeatures{
            logitech::kFeatureUnifiedBattery,
            logitech::kFeatureBatteryStatus,
            logitech::kFeatureBatteryVoltage,
            logitech::kFeatureAdcMeasurement,
        };
        for (uint16_t featId : kBatteryFeatures) {
            auto featIdx = logitech::hidppGetFeatureIndex(*handle, deviceIndex, featId, offline, fatal);
            if (offline) {
                DeviceReading slp;
                slp.state = DeviceState::Sleeping;
                return slp;
            }
            if (fatal) {
                DeviceReading disc;
                disc.state = DeviceState::Disconnected;
                return disc;
            }
            if (featIdx.has_value()) {
                m_featureCache[cacheKey] = HidppFeatureCache{featId, *featIdx, true};
                if (auto batt = logitech::hidppReadFeatureBattery(*handle, deviceIndex, featId, *featIdx,
                                                                  offline, fatal)) {
                    DeviceReading r;
                    r.state = batt->charging ? DeviceState::Charging : DeviceState::Active;
                    r.batteryPercent = batt->percent;
                    r.voltageMv = batt->voltageMv;
                    return r;
                }
                DeviceReading slp;
                slp.state = DeviceState::Sleeping;
                return slp;
            }
        }

        // 3. Static legacy Logitech headset HID++ fallback
        if (deviceIndex == logitech::kHidppDeviceDirect) {
            if (auto legacy = logitech::legacyHeadsetCommand(pid)) {
                const auto req = logitech::hidppBuildLongRequest(deviceIndex, legacy->featureIdx, legacy->funcSw);
                std::array<uint8_t, logitech::kHidppLongLen> reply{};
                if (logitech::hidppTransact(*handle, req, reply, offline, fatal, 450)) {
                    const auto params = std::span<const uint8_t>(reply.data() + 4, logitech::kHidppLongLen - 4);
                    if (auto batt = logitech::hidppDecipherAdcMeasurement(params)) {
                        DeviceReading r;
                        r.state = batt->charging ? DeviceState::Charging : DeviceState::Active;
                        r.batteryPercent = batt->percent;
                        r.voltageMv = batt->voltageMv;
                        return r;
                    }
                }
                DeviceReading slp;
                slp.state = fatal ? DeviceState::Disconnected : DeviceState::Sleeping;
                return slp;
            }
        }
    }

    DeviceReading slp;
    slp.state = DeviceState::Sleeping;
    return slp;
}

} // namespace bw
