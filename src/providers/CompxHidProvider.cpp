#include "providers/CompxHidProvider.h"

#include "providers/CompxProtocol.h"

#include <QSet>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <utility>

namespace bw {

namespace {

int stateRank(DeviceState s) {
    switch (s) {
    case DeviceState::Charging:     return 3;
    case DeviceState::Active:       return 2;
    case DeviceState::Sleeping:     return 1;
    case DeviceState::Disconnected: return 0;
    }
    return 0;
}

struct MatchedNode {
    HidNodeInfo node;
    HidMatchRule rule;
};

QList<MatchedNode> findMatchingNodes(const DeviceProfile &profile, const QList<HidNodeInfo> &nodes) {
    QList<MatchedNode> matched;
    for (const HidMatchRule &rule : profile.match) {
        for (const HidNodeInfo &node : nodes) {
            if (node.vendorId != rule.vendorId) {
                continue;
            }
            if (!rule.productIds.contains(node.productId)) {
                continue;
            }
            if (!IHidTransport::descriptorHasReportId(node.reportDescriptor, rule.reportId)) {
                continue;
            }
            matched.append({node, rule});
        }
    }
    return matched;
}

bool xferCompx(IHidHandle &handle, uint8_t cmd, uint16_t addr, uint8_t dlen,
               std::array<uint8_t, compx::kPacketSize> &respOut, bool &fatalIoError) {
    fatalIoError = false;
    const auto req = compx::buildRequest(cmd, addr, dlen);
    const std::optional<uint16_t> expectedAddr =
        (cmd == compx::kCmdGetEeprom) ? std::optional<uint16_t>{addr} : std::nullopt;

    constexpr int kMaxAttempts = 2;
    constexpr int kTimeoutMs = 500;
    std::array<uint8_t, 64> rxBuf{};

    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        const int w = handle.writeReport(req);
        if (w < 0) {
            if (-w == ENODEV || -w == EIO || -w == EBADF) {
                fatalIoError = true;
            }
            return false;
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kTimeoutMs);
        int readSteps = 0;
        while (readSteps++ < 16) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                break;
            }
            const int leftMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            const int r = handle.readReport(rxBuf, std::clamp(leftMs, 1, 120));
            if (r < 0) {
                if (-r == ENODEV || -r == EIO || -r == EBADF) {
                    fatalIoError = true;
                }
                return false;
            }
            if (r == 0) {
                break; // timeout on this attempt
            }
            const auto span = std::span<const uint8_t>(rxBuf.data(), static_cast<size_t>(r));
            if (compx::isValidResponse(span, cmd, expectedAddr)) {
                std::memcpy(respOut.data(), rxBuf.data(), compx::kPacketSize);
                return true;
            }
            // Otherwise unrelated HID report (e.g. 0x10/0x02/0x05) — continue reading
        }
    }
    return false;
}

bool readEepromImage(IHidHandle &handle, std::array<uint8_t, compx::kEepromReadLen> &imgOut,
                     bool &fatalIoError) {
    std::array<uint8_t, compx::kPacketSize> resp{};
    for (uint16_t addr = 0; addr < compx::kEepromReadLen; addr += compx::kEepromChunk) {
        const uint8_t chunk = static_cast<uint8_t>(
            std::min<size_t>(compx::kEepromChunk, compx::kEepromReadLen - addr));
        if (!xferCompx(handle, compx::kCmdGetEeprom, addr, chunk, resp, fatalIoError)) {
            return false;
        }
        std::memcpy(imgOut.data() + addr, resp.data() + 6, chunk);
    }
    return true;
}

QString formatUdevHint(uint16_t vid, uint16_t pid) {
    return IHidTransport::formatUdevHint(vid, pid);
}

bool isSharedKeyboardMouseVendor(uint16_t vid) {
    return vid == 0x0C45 || vid == 0x258A || vid == 0x320F || vid == 0x248A;
}

bool isKnownCompxAutoVendor(uint16_t vid) {
    switch (vid) {
    case 0x3554: // CompX OEM (VGN, VXE, ATK, Lamzu, Scyrox, MCHOSE, Zaopin, Incott, Darmoshark, Ajazz, Delux, Kysona, Phylina, Inphic, RAWM, Waizowl)
    case 0x373B: // ATK / VXE 8K (Nordic 52840 / 54L15)
    case 0x373E: // Lamzu
    case 0x37B0: // Lamzu
    case 0x25A7: // Areson / Pulsar / Darmoshark / Delux / Kysona
    case 0x3710: // Pulsar 8K Gen.2 / MCHOSE / OEM
    case 0x1D57: // Attack Shark (X3, X6, X11, R1) / Kysona
    case 0x093A: // PixArt / Incott G24 Pro
    case 0x3770: // Hitscan Hyperlight
    case 0x320F: // Sonix / VXE R1 alt
    case 0x3537: // VXE R1 alt
    case 0x248A: // Telink / Maxxter OEM (Ajazz, Delux, Kysona, Phylina, Inphic, Darmoshark)
    case 0x258A: // SinoWealth OEM (Ajazz, Phylina, Inphic, Delux)
    case 0x0C45: // Microdia / Sonix OEM (Ajazz, Delux, Inphic)
    case 0x0300: // Ajazz
    case 0x260D: // Darmoshark / Motospeed
    case 0x352D: // RAWM / Waizowl OEM
    case 0x1EA7: // OEM 2.4G gaming mouse
        return true;
    default:
        return false;
    }
}

bool looksLikeKeyboardName(const QString &hidName) {
    const QString lower = hidName.toLower();
    return lower.contains(QLatin1String("keyboard")) ||
           lower.contains(QLatin1String("keyb")) ||
           lower.contains(QLatin1String("aula")) ||
           lower.contains(QLatin1String("royal kludge")) ||
           lower.contains(QLatin1String("epomaker")) ||
           lower.contains(QLatin1String("cidoo")) ||
           lower.contains(QLatin1String("leobog")) ||
           lower.contains(QLatin1String("xinmeng")) ||
           lower.contains(QLatin1String("akko")) ||
           lower.contains(QLatin1String("monsgeek")) ||
           (lower.contains(QLatin1String("mchose")) &&
            (lower.contains(QLatin1String("x75")) ||
             lower.contains(QLatin1String("g75")) ||
             lower.contains(QLatin1String("g87")) ||
             lower.contains(QLatin1String("g98")) ||
             lower.contains(QLatin1String("gx87")) ||
             lower.contains(QLatin1String("k87")) ||
             lower.contains(QLatin1String("k99")) ||
             lower.contains(QLatin1String("kx75")) ||
             lower.contains(QLatin1String("z75")) ||
             lower.contains(QLatin1String("ut98")) ||
             lower.contains(QLatin1String("mix 87")) ||
             lower.contains(QLatin1String("ace 6")) ||
             lower.contains(QLatin1String("jet 75"))));
}

QString knownAutoCompxModelName(uint16_t vid, uint16_t pid) {
    if (vid == 0x373B) {
        switch (pid) {
        case 0x1031: case 0x102E: return QStringLiteral("ATK F1 Ultimate");
        case 0x104D: case 0x103F: return QStringLiteral("VXE MAD R");
        case 0x1040: case 0x104C: return QStringLiteral("VXE MAD R Major Plus");
        case 0x11D9: case 0x11B6: return QStringLiteral("ATK A9 Ultimate");
        case 0x1155: case 0x1154: return QStringLiteral("ATK Zero");
        default: break;
        }
    } else if (vid == 0x3554) {
        switch (pid) {
        case 0xF503: case 0xF502: return QStringLiteral("VGN F1 Pro");
        case 0xF58A: case 0xF58C: return QStringLiteral("VXE R1 Pro Max");
        case 0xF58E: case 0xF58F: return QStringLiteral("VXE R1 SE+");
        default: break;
        }
    } else if (vid == 0x25A7) {
        switch (pid) {
        case 0xFA7C: case 0xFA7B: return QStringLiteral("Pulsar X2 / Xlite");
        default: break;
        }
    } else if (vid == 0x3710 && pid == 0x5406) {
        return QStringLiteral("Pulsar 8K Dongle");
    } else if (vid == 0x1D57) {
        switch (pid) {
        case 0xFA50: return QStringLiteral("Attack Shark X3");
        case 0xFA55: return QStringLiteral("Attack Shark X11");
        case 0xFA56: case 0xFA62: return QStringLiteral("Attack Shark X6");
        case 0xFA61: return QStringLiteral("Attack Shark R1");
        case 0xFA60: return QStringLiteral("Attack Shark Wireless");
        default: break;
        }
    } else if (vid == 0x3770 && pid == 0x0300) {
        return QStringLiteral("Hitscan Hyperlight");
    } else if (vid == 0x093A && (pid == 0x522C || pid == 0x622C)) {
        return QStringLiteral("Incott G24 Pro");
    }
    return {};
}

// Verified dual-mode (wireless dongle PID, wired cable PID) pairs for CompX auto-discovered mice.
// Returns {canonicalWirelessPid, wiredPid} (wiredPid == 0 if unpaired).
std::pair<uint16_t, uint16_t> pairedCompxAutoPids(uint16_t vid, uint16_t pid) {
    if (vid == 0x373B) {
        switch (pid) {
        case 0x1031: case 0x102E: return {0x1031, 0x102E};
        case 0x104D: case 0x103F: return {0x104D, 0x103F};
        case 0x1040: case 0x104C: return {0x1040, 0x104C};
        case 0x11D9: case 0x11B6: return {0x11D9, 0x11B6};
        case 0x1155: case 0x1154: return {0x1155, 0x1154};
        default: break;
        }
    } else if (vid == 0x3554) {
        switch (pid) {
        case 0xF503: case 0xF502: return {0xF503, 0xF502};
        case 0xF58A: case 0xF58C: return {0xF58A, 0xF58C};
        case 0xF58E: case 0xF58F: return {0xF58E, 0xF58F};
        default: break;
        }
    } else if (vid == 0x25A7) {
        if (pid == 0xFA7C || pid == 0xFA7B) return {0xFA7C, 0xFA7B};
    } else if (vid == 0x1D57) {
        if (pid == 0xFA56 || pid == 0xFA62) return {0xFA56, 0xFA62};
    } else if (vid == 0x093A) {
        if (pid == 0x522C || pid == 0x622C) return {0x522C, 0x622C};
    }
    return {pid, 0};
}

QString guessAutoCompxHubUrl(uint16_t vid, const QString &name) {
    const QString lower = name.toLower();
    if (vid == 0x373B || lower.contains(QLatin1String("atk ")) || lower.contains(QLatin1String("vxe")) ||
        lower.contains(QLatin1String("vgn")) || lower.contains(QLatin1String("dragonfly"))) {
        return QStringLiteral("https://hub.atk.pro/");
    }
    if (vid == 0x373E || vid == 0x37B0 || lower.contains(QLatin1String("lamzu"))) {
        return QStringLiteral("https://www.lamzu.net/");
    }
    if (lower.contains(QLatin1String("scyrox"))) {
        return QStringLiteral("https://scyrox.net/");
    }
    if (lower.contains(QLatin1String("mchose"))) {
        return QStringLiteral("https://www.mchose.com.cn/");
    }
    if (lower.contains(QLatin1String("pulsar"))) {
        return QStringLiteral("https://bbb.pulsar.gg/");
    }
    if (lower.contains(QLatin1String("attack shark")) || lower.contains(QLatin1String("attackshark"))) {
        return QStringLiteral("https://attackshark.com/");
    }
    if (vid == 0x0300 || lower.contains(QLatin1String("ajazz")) || lower.contains(QLatin1String("aj199")) ||
        lower.contains(QLatin1String("aj139")) || lower.contains(QLatin1String("aj159")) ||
        lower.contains(QLatin1String("aj179"))) {
        return QStringLiteral("https://ajazz.gearfusion.com/");
    }
    if (lower.contains(QLatin1String("delux")) || lower.contains(QLatin1String("m800")) ||
        lower.contains(QLatin1String("m900"))) {
        return QStringLiteral("https://www.deluxworld.com/");
    }
    if (lower.contains(QLatin1String("kysona"))) {
        return QStringLiteral("https://shop.kysona.com/");
    }
    if (vid == 0x260D || lower.contains(QLatin1String("darmoshark"))) {
        return QStringLiteral("https://darmoshark.com/");
    }
    if (lower.contains(QLatin1String("incott")) || lower.contains(QLatin1String("ghero")) ||
        lower.contains(QLatin1String("g24")) || lower.contains(QLatin1String("g23"))) {
        return QStringLiteral("https://incottwebdriver.netlify.app/");
    }
    if (lower.contains(QLatin1String("rawm"))) {
        return QStringLiteral("https://www.rawmshop.com/");
    }
    if (lower.contains(QLatin1String("waizowl"))) {
        return QStringLiteral("https://waizowl.com/");
    }
    if (lower.contains(QLatin1String("zaopin"))) {
        return QStringLiteral("https://www.controlhub.top/zaopin/");
    }
    return {};
}

bool parseAutoSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "compx-auto:<vid_hex>:<pid_hex>"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("compx-auto")) {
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

// ATK Nordic 54L15 Protocol 2 (64-byte Report ID 0x08, e.g. ATK Zero 373b:1155)
std::optional<DeviceReading> tryAtkProtocol2Battery(IHidHandle &handle, bool &fatalIoError) {
    fatalIoError = false;
    std::array<uint8_t, 64> req{};
    req[0] = 0x08;
    req[1] = 0x7D; // Wireless query
    req[2] = 0x72;
    req[3] = 0x02;
    req[4] = 0x00;
    req[5] = 0x01;
    req[6] = 0x07;
    req[7] = 0x01;

    const int w = handle.writeReport(req);
    if (w < 0) {
        if (-w == ENODEV || -w == EIO || -w == EBADF) {
            fatalIoError = true;
        }
        return std::nullopt;
    }

    std::array<uint8_t, 64> rx{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(350);
    for (int step = 0; step < 8; ++step) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) break;
        const int left = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const int r = handle.readReport(rx, std::clamp(left, 1, 100));
        if (r < 0) {
            if (-r == ENODEV || -r == EIO || -r == EBADF) {
                fatalIoError = true;
            }
            return std::nullopt;
        }
        if (r == 0) break;
        if (r >= 8 && rx[1] == 0x72 && rx[5] == 0x07 && rx[7] <= 100) {
            DeviceReading reading;
            reading.state = DeviceState::Active;
            reading.batteryPercent = rx[7];
            reading.chargingStateKnown = false;
            return reading;
        }
    }
    return std::nullopt;
}

} // namespace

CompxHidProvider::CompxHidProvider(const ProfileRegistry &registry,
                                   std::shared_ptr<IHidTransport> transport)
    : m_registry(registry), m_transport(std::move(transport)) {}

QList<DiscoveredDevice> CompxHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    const QList<DeviceProfile> profiles = m_registry.profilesByProtocol(providerType());
    QSet<uint32_t> claimedVidPids;

    for (const DeviceProfile &profile : profiles) {
        const QList<MatchedNode> matched = findMatchingNodes(profile, allNodes);
        if (matched.isEmpty()) {
            continue;
        }

        DiscoveredDevice dev;
        dev.id = profile.id;
        dev.defaultName = profile.name;
        dev.icon = profile.icon;
        dev.provider = providerType();
        dev.sourceId = profile.id;
        dev.defaultHubUrl = profile.hubUrl;
        for (const HidMatchRule &rule : profile.match) {
            for (uint16_t pid : rule.productIds) {
                claimedVidPids.insert((static_cast<uint32_t>(rule.vendorId) << 16) | pid);
                const QString vp = formatVidPidLower(rule.vendorId, pid);
                if (!dev.claimedVidPids.contains(vp)) {
                    dev.claimedVidPids.append(vp);
                }
            }
        }
        for (const MatchedNode &mn : matched) {
            claimedVidPids.insert((static_cast<uint32_t>(mn.node.vendorId) << 16) | mn.node.productId);
            const QString vp = formatVidPidLower(mn.node.vendorId, mn.node.productId);
            if (!dev.claimedVidPids.contains(vp)) {
                dev.claimedVidPids.append(vp);
            }
        }

        bool anyReadable = false;
        for (const MatchedNode &mn : matched) {
            if (mn.node.readableWritable) {
                anyReadable = true;
                break;
            }
        }

        if (!anyReadable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = formatUdevHint(matched.first().node.vendorId,
                                                matched.first().node.productId);
        } else {
            dev.connected = true;
            if (auto reading = pollDeviceLocked(profile.id, false)) {
                dev.batteryPercent = reading->batteryPercent;
            }
        }
        result.append(dev);
    }

    // Auto-discover any other CompX / ATK / VXE / Lamzu / Pulsar / Attack Shark / Scyrox / MCHOSE
    // wireless/wired mouse exposing Report ID 0x08 without requiring a manual JSON profile
    QMap<uint32_t, QList<HidNodeInfo>> autoByVidPid;
    for (const HidNodeInfo &node : allNodes) {
        if (!isKnownCompxAutoVendor(node.vendorId)) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        if (claimedVidPids.contains(key)) {
            continue;
        }
        if (!IHidTransport::descriptorHasReportId(node.reportDescriptor, compx::kReportId)) {
            continue;
        }
        if (isSharedKeyboardMouseVendor(node.vendorId)) {
            const bool hasVendorPage =
                IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF02) ||
                IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00) ||
                IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFFFF);
            if (!hasVendorPage || looksLikeKeyboardName(node.hidName)) {
                continue;
            }
        }
        const auto [canonicalPid, wiredPid] = pairedCompxAutoPids(node.vendorId, node.productId);
        Q_UNUSED(wiredPid);
        const uint32_t canonicalKey = (static_cast<uint32_t>(node.vendorId) << 16) | canonicalPid;
        autoByVidPid[canonicalKey].append(node);
    }

    for (auto it = autoByVidPid.constBegin(); it != autoByVidPid.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto [canonicalPid, wiredPid] = pairedCompxAutoPids(vid, pid);
        const QList<HidNodeInfo> &nodes = it.value();

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(canonicalPid, 4, 16, QLatin1Char('0'));
        const QString sourceId = QStringLiteral("compx-auto:%1:%2").arg(vidHex, pidHex);

        QString name = knownAutoCompxModelName(vid, canonicalPid);
        if (name.isEmpty()) {
            name = nodes.first().hidName.trimmed();
        }
        if (name.isEmpty()) {
            name = QStringLiteral("CompX Mouse (%1:%2)").arg(vidHex, pidHex);
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("compx-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = name;
        dev.icon = IconType::Mouse;
        dev.provider = providerType();
        dev.sourceId = sourceId;
        dev.defaultHubUrl = guessAutoCompxHubUrl(vid, name);
        dev.claimedVidPids.append(formatVidPidLower(vid, canonicalPid));
        if (wiredPid != 0) {
            dev.claimedVidPids.append(formatVidPidLower(vid, wiredPid));
        }

        bool anyReadable = false;
        for (const HidNodeInfo &n : nodes) {
            if (n.readableWritable) {
                anyReadable = true;
                break;
            }
        }
        if (!anyReadable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = formatUdevHint(vid, pid);
        } else {
            dev.connected = true;
            if (auto reading = pollDeviceLocked(sourceId, false)) {
                dev.batteryPercent = reading->batteryPercent;
            }
        }
        result.append(dev);
    }

    return result;
}

std::optional<DeviceReading> CompxHidProvider::pollDevice(const QString &sourceId,
                                                          bool forceSettingsRefresh) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return pollDeviceLocked(sourceId, forceSettingsRefresh);
}

std::optional<DeviceReading> CompxHidProvider::pollDeviceLocked(const QString &sourceId,
                                                                bool forceSettingsRefresh) {
    if (!m_transport) {
        return std::nullopt;
    }

    DeviceProfile profile;
    bool isAutoDetected = false;
    uint16_t autoVid = 0;
    uint16_t autoPid = 0;

    if (parseAutoSourceId(sourceId, autoVid, autoPid)) {
        isAutoDetected = true;
        profile.id = sourceId;
        profile.protocol = providerType();
        profile.pollSettingsSec = 60;
        const auto [canonicalPid, wiredPid] = pairedCompxAutoPids(autoVid, autoPid);
        HidMatchRule wirelessRule;
        wirelessRule.vendorId = autoVid;
        wirelessRule.productIds = {canonicalPid};
        wirelessRule.reportId = compx::kReportId;
        // Auto-detected CompX mice (ATK, VXE, Lamzu, Pulsar, etc.): skip 0x03 online gate because
        // many CompX OEM firmwares reply directly to 0x04 battery without implementing 0x03 online
        wirelessRule.skipOnlineCheck = true;
        profile.match.append(wirelessRule);
        if (wiredPid != 0) {
            HidMatchRule wiredRule;
            wiredRule.vendorId = autoVid;
            wiredRule.productIds = {wiredPid};
            wiredRule.reportId = compx::kReportId;
            wiredRule.wired = true;
            wiredRule.skipOnlineCheck = true;
            profile.match.append(wiredRule);
        }
    } else {
        const auto profileOpt = m_registry.findById(sourceId);
        if (!profileOpt.has_value() || profileOpt->protocol != providerType()) {
            return std::nullopt;
        }
        profile = *profileOpt;
    }

    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    const QList<MatchedNode> matched = findMatchingNodes(profile, allNodes);
    if (matched.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        m_meta[sourceId].lastState = DeviceState::Disconnected;
        return disc;
    }

    PollMeta &meta = m_meta[sourceId];
    const auto now = std::chrono::steady_clock::now();
    const bool intervalElapsed = !meta.hasSettingsOnce ||
        std::chrono::duration_cast<std::chrono::seconds>(now - meta.lastSettingsPoll).count() >=
            profile.pollSettingsSec;

    std::optional<DeviceReading> best;
    bool sawWiredPermissionDenied = false;

    for (const MatchedNode &mn : matched) {
        int err = 0;
        auto handle = m_transport->openNode(mn.node.devPath, &err);
        if (!handle) {
            if (mn.rule.wired && (err == EACCES || err == EPERM)) {
                sawWiredPermissionDenied = true;
            }
            continue; // Silently skip EACCES/ENOENT on secondary node
        }

        DeviceReading candidate;
        bool fatalIo = false;
        std::array<uint8_t, compx::kPacketSize> resp{};

        bool online = true;
        if (!mn.rule.skipOnlineCheck) {
            if (!xferCompx(*handle, compx::kCmdOnline, 0, 0, resp, fatalIo)) {
                candidate.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
                if (!best.has_value() || stateRank(candidate.state) > stateRank(best->state)) {
                    best = candidate;
                }
                continue;
            }
            const auto onlineOpt = compx::parseOnlineResponse(resp);
            online = onlineOpt.value_or(false);
        }

        if (!online) {
            candidate.state = DeviceState::Sleeping;
            if (!best.has_value() || stateRank(candidate.state) > stateRank(best->state)) {
                best = candidate;
            }
            continue;
        }

        // Awake -> query 0x04 battery
        if (xferCompx(*handle, compx::kCmdBattery, 0, 0, resp, fatalIo)) {
            if (auto batt = compx::parseBatteryResponse(resp)) {
                candidate.state = (batt->charging || mn.rule.wired)
                                      ? DeviceState::Charging
                                      : DeviceState::Active;
                candidate.batteryPercent = batt->percent;
                candidate.voltageMv = batt->voltageMv;
            } else {
                // Invalid / sleep-race frame -> treat as Sleeping without overwriting cached %
                candidate.state = DeviceState::Sleeping;
            }
        } else if (isAutoDetected && autoVid == 0x373B) {
            // Fallback for ATK Nordic 54L15 Protocol 2 mice (e.g., ATK Zero)
            if (auto atk2 = tryAtkProtocol2Battery(*handle, fatalIo)) {
                candidate = *atk2;
            } else {
                candidate.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
            }
        } else {
            candidate.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
        }

        // Read EEPROM only when Active/Charging and due (startup, wake transition, interval, or forced)
        const bool wokeUp = (meta.lastState == DeviceState::Sleeping ||
                             meta.lastState == DeviceState::Disconnected);
        const bool wantSettings = (candidate.state == DeviceState::Active ||
                                   candidate.state == DeviceState::Charging) &&
                                  (forceSettingsRefresh || wokeUp || intervalElapsed);
        if (wantSettings) {
            std::array<uint8_t, compx::kEepromReadLen> img{};
            if (readEepromImage(*handle, img, fatalIo)) {
                const auto settings = compx::parseEepromImage(img);
                candidate.pollingRateHz = settings.pollingRateHz;
                candidate.activeDpiX = settings.activeDpiX;
                candidate.activeDpiY = settings.activeDpiY;
                candidate.dpiStages = settings.dpiStages;
                meta.lastSettingsPoll = now;
                meta.hasSettingsOnce = true;
            }
        }

        if (!best.has_value() || stateRank(candidate.state) > stateRank(best->state)) {
            best = candidate;
        }
    }

    // If the wired USB node is physically connected in sysfs (VID:PID + report descriptor matched)
    // but hidraw permissions (udev) aren't granted yet, reflect Charging while preserving cached %
    // whenever no readable node is actively reporting Active/Charging.
    if (sawWiredPermissionDenied &&
        (!best.has_value() ||
         best->state == DeviceState::Sleeping ||
         best->state == DeviceState::Disconnected)) {
        DeviceReading wiredFallback;
        wiredFallback.state = DeviceState::Charging;
        best = wiredFallback;
    }

    if (!best.has_value()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        meta.lastState = DeviceState::Disconnected;
        return disc;
    }

    meta.lastState = best->state;
    return best;
}

} // namespace bw
