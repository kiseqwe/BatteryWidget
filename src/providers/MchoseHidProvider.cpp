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

bool isSharedByReceiver(uint16_t vid, uint16_t pid) {
    return (vid == kVendorCompxBy && (pid == kPidCompxByFa09 || pid == kPidCompxByFa08 || pid == kPidCompxByFb40)) ||
           (vid == kVendorAppleBy && pid == kPidAppleBy) ||
           (vid == kVendorByWired && pid == kPidByZ75S);
}

bool isDedicatedMchoseWireless(uint16_t vid, uint16_t pid, ProtocolKind kind) {
    if (kind == ProtocolKind::ByReceiver) {
        return !isSharedByReceiver(vid, pid);
    }
    if (kind == ProtocolKind::ModernKeyboard) {
        return vid == kVendorMchose && pid == 0x1015;
    }
    if (kind == ProtocolKind::Gmouse) {
        return vid == kVendorMchose && pid == 0x4245;
    }
    if (kind == ProtocolKind::A5Gen1Mouse) {
        return vid == kVendorA5Gen1 && (pid == 0xF013 || pid == 0xF015 || pid == 0xF018);
    }
    if (kind == ProtocolKind::HeadsetBlk || kind == ProtocolKind::HeadsetMc) {
        return true;
    }
    return false;
}

bool isRealtekA5UltraName(const QString &hidName) {
    const QString lower = hidName.trimmed().toLower();
    return lower == QLatin1String("a5 ultra") ||
           lower == QLatin1String("mchose a5 ultra") ||
           lower == QLatin1String("g3 mouse");
}

bool isA5V2CableName(const QString &hidName) {
    const QString lower = hidName.trimmed().toLower();
    return lower.contains(QLatin1String("mchose")) || lower.contains(QLatin1String("a5 v2"));
}

bool hasMchoseAppleByLayout(const QList<HidNodeInfo> &nodes) {
    bool hasByData = false;
    bool hasFeatureFf04 = false;
    for (const HidNodeInfo &n : nodes) {
        if (n.usagePage != 0) {
            if (n.usagePage == 0xFF02 && (n.usage == 0 || n.usage == 0x0002) &&
                n.inputReportLen == 20 && n.outputReportLen == 20 && !n.featureOnly) {
                hasByData = true;
            }
            if (n.usagePage == 0xFF04 && (n.usage == 0 || n.usage == 0x0002) &&
                n.featureReportLen > 0 && n.inputReportLen == 0 && n.outputReportLen == 0) {
                hasFeatureFf04 = true;
            }
        } else {
            if (IHidTransport::descriptorHasUsagePage(n.reportDescriptor, 0xFF02) &&
                IHidTransport::descriptorHasReportId(n.reportDescriptor, kByReportId)) {
                hasByData = true;
            }
            if (IHidTransport::descriptorHasUsagePage(n.reportDescriptor, 0xFF04)) {
                hasFeatureFf04 = true;
            }
        }
    }
    return hasByData && hasFeatureFf04;
}

int scoreNode(const HidNodeInfo &node, ProtocolKind kind) {
    int score = 0;
    if (node.readableWritable) {
        score += 100;
    }
    const bool isFeatureProto =
        (kind == ProtocolKind::ByWired ||
         kind == ProtocolKind::A5Gen1Mouse ||
         (kind == ProtocolKind::ClassicMouse &&
          !(node.vendorId == kVendorMchose && node.productId == 0x100A && node.usagePage == 0xFF00)));
    if (!isFeatureProto && !node.featureOnly) {
        score += 60;
    }

    const auto &desc = node.reportDescriptor;
    switch (kind) {
    case ProtocolKind::ByReceiver:
        if (node.usagePage == 0xFF02) score += 90;
        else if (IHidTransport::descriptorHasUsagePage(desc, 0xFF02)) score += 80;
        if (node.usage == 0x0002) score += 30;
        if (node.inputReportLen == 20 && node.outputReportLen == 20) score += 50;
        if (IHidTransport::descriptorHasReportId(desc, kByReportId)) score += 60;
        if (node.usagePage == 0xFF04) score += 20;
        break;
    case ProtocolKind::ByWired:
        if (node.usagePage == 0xFF00) score += 90;
        else if (IHidTransport::descriptorHasUsagePage(desc, 0xFF00)) score += 80;
        if (node.featureReportLen >= 520) score += 70;
        if (IHidTransport::descriptorHasReportId(desc, kByWiredReportA)) score += 50;
        if (IHidTransport::descriptorHasReportId(desc, kByWiredReportB)) score += 50;
        break;
    case ProtocolKind::GlwKeyboard:
        if (node.usagePage == 0xFF31) score += 95;
        else if (IHidTransport::descriptorHasUsagePage(desc, 0xFF31)) score += 80;
        if (node.usage == 0x0074) score += 30;
        if (node.usagePage == 0x0001 && node.usage == 0x0000) score += 85;
        else if (IHidTransport::descriptorHasUsagePage(desc, 0x0001)) score += 30;
        if (node.inputReportLen == 65 && node.outputReportLen == 65) score += 60;
        if (IHidTransport::descriptorHasUsagePage(desc, 0xFF00)) score += 25;
        break;
    case ProtocolKind::ModernKeyboard:
        if (node.usagePage == 0xFF80) score += 95;
        else if (IHidTransport::descriptorHasUsagePage(desc, 0xFF80)) score += 80;
        if (node.inputReportLen >= 64 && node.outputReportLen >= 64) score += 50;
        if (IHidTransport::descriptorHasReportId(desc, kModernReportId)) score += 60;
        break;
    case ProtocolKind::ModernMouse:
        if (node.usagePage == 0xFF01 && node.usage == 0x0001) score += 100;
        else if (node.usagePage == 0xFF01) score += 85;
        else if (IHidTransport::descriptorHasUsagePage(desc, 0xFF01)) score += 80;
        if (node.usagePage == 0xFF0B || IHidTransport::descriptorHasUsagePage(desc, 0xFF0B)) score += 65;
        if (node.outputReportLen >= 64 && node.inputReportLen >= 21) score += 50;
        if (IHidTransport::descriptorHasReportId(desc, kModernReportId)) score += 60;
        break;
    case ProtocolKind::ClassicMouse:
        if (node.usagePage == 0xFF01 && node.usage == 0x0001) score += 100;
        else if (node.usagePage == 0xFF01 || IHidTransport::descriptorHasUsagePage(desc, 0xFF01)) score += 85;
        if (node.usagePage == 0xFF0B || IHidTransport::descriptorHasUsagePage(desc, 0xFF0B)) score += 75;
        if (node.featureReportLen >= 65) score += 70;
        else if (node.featureReportLen >= 21) score += 55;
        if (IHidTransport::descriptorHasReportId(desc, kClassicReport12)) score += 45;
        if (IHidTransport::descriptorHasReportId(desc, kClassicReport11)) score += 45;
        if (node.usagePage == 0xFF00 && node.inputReportLen >= 60) score += 40;
        break;
    case ProtocolKind::Gmouse:
        if (node.usagePage == 0xFF01 && node.usage == 0x0010) score += 120;
        else if (IHidTransport::descriptorHasUsagePage(desc, 0xFF01)) score += 70;
        if (node.inputReportLen >= 65 && node.outputReportLen >= 65) score += 60;
        break;
    case ProtocolKind::A5Gen1Mouse:
        if (node.usagePage == 0xFFFF || IHidTransport::descriptorHasUsagePage(desc, 0xFFFF)) score += 90;
        if (node.featureReportLen >= 65) score += 60;
        if (node.devPath.contains(QLatin1String("mi_02"), Qt::CaseInsensitive)) score += 30;
        break;
    case ProtocolKind::HeadsetBlk:
        if (node.usagePage == 0xFF90 || IHidTransport::descriptorHasUsagePage(desc, 0xFF90)) score += 95;
        if (node.usagePage == 0xFF82 || IHidTransport::descriptorHasUsagePage(desc, 0xFF82)) score += 85;
        if (node.inputReportLen >= 64 && node.outputReportLen >= 64) score += 50;
        if (IHidTransport::descriptorHasReportId(desc, kHeadsetReportId)) score += 60;
        break;
    case ProtocolKind::HeadsetMc:
        if (node.usagePage == 0xFF07 || IHidTransport::descriptorHasUsagePage(desc, 0xFF07)) score += 95;
        if (node.usage == 0x0222) score += 40;
        if (node.inputReportLen >= 64 && node.outputReportLen >= 64) score += 50;
        if (IHidTransport::descriptorHasReportId(desc, kHeadsetReportId)) score += 60;
        break;
    case ProtocolKind::None:
        break;
    }
    return score;
}

bool isCandidateNode(const HidNodeInfo &node, ProtocolKind kind) {
    const auto &desc = node.reportDescriptor;
    const bool hasWinCaps = (node.usagePage != 0 ||
                             node.inputReportLen != 0 ||
                             node.outputReportLen != 0 ||
                             node.featureReportLen != 0);

    switch (kind) {
    case ProtocolKind::ByReceiver:
        if (hasWinCaps) {
            if (node.featureOnly || node.inputReportLen < 20 || node.outputReportLen < 20) {
                return false;
            }
            const bool strictFf02 =
                (node.vendorId == kVendorMchose || node.vendorId == kVendorByWired ||
                 node.vendorId == kVendorAppleBy);
            const bool pageOk = strictFf02
                                    ? (node.usagePage == 0xFF02)
                                    : (node.usagePage == 0xFF02 || node.usagePage == 0xFF04);
            const bool usageOk = (node.usage == 0 || node.usage == 0x0002);
            return pageOk && usageOk;
        }
        if (node.vendorId == kVendorAppleBy && node.productId == kPidAppleBy) {
            return IHidTransport::descriptorHasUsagePage(desc, 0xFF02) &&
                   IHidTransport::descriptorHasReportId(desc, kByReportId);
        }
        return desc.isEmpty() ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF02) ||
               IHidTransport::descriptorHasReportId(desc, kByReportId);

    case ProtocolKind::ByWired:
        if (hasWinCaps) {
            return node.usagePage == 0xFF00 && node.featureReportLen >= 520;
        }
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF00) &&
               (IHidTransport::descriptorHasReportId(desc, kByWiredReportA) ||
                IHidTransport::descriptorHasReportId(desc, kByWiredReportB));

    case ProtocolKind::GlwKeyboard:
        if (hasWinCaps) {
            if (node.featureOnly || node.inputReportLen != 65 || node.outputReportLen != 65) {
                return false;
            }
            return (node.usagePage == 0xFF31 && (node.usage == 0 || node.usage == 0x0074)) ||
                   (node.usagePage == 0x0001 && node.usage == 0x0000) ||
                   node.usagePage == 0xFF00;
        }
        return desc.isEmpty() ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF31) ||
               IHidTransport::descriptorHasUsagePage(desc, 0x0001) ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF00);

    case ProtocolKind::ModernKeyboard:
        if (hasWinCaps) {
            return !node.featureOnly &&
                   node.usagePage == 0xFF80 &&
                   (node.usage == 0 || node.usage == 0x0001) &&
                   node.inputReportLen >= 64 && node.outputReportLen >= 64;
        }
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF80) ||
               IHidTransport::descriptorHasReportId(desc, kModernReportId);

    case ProtocolKind::ModernMouse:
        if (hasWinCaps) {
            return !node.featureOnly &&
                   (node.usagePage == 0xFF01 || node.usagePage == 0xFF0B) &&
                   node.usage != 0x0010 &&
                   node.outputReportLen >= 64 && node.inputReportLen >= 21;
        }
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF01) ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF0B) ||
               IHidTransport::descriptorHasReportId(desc, kModernReportId);

    case ProtocolKind::ClassicMouse:
        if (hasWinCaps) {
            const bool featPath =
                (node.usagePage == 0xFF01 || node.usagePage == 0xFF0B) &&
                node.usage != 0x0010 &&
                node.featureReportLen >= 21;
            const bool e2Path =
                (node.vendorId == kVendorMchose && node.productId == 0x100A &&
                 !node.featureOnly && node.usagePage == 0xFF00 &&
                 node.inputReportLen >= 60 && node.outputReportLen >= 60);
            return featPath || e2Path;
        }
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF01) ||
               IHidTransport::descriptorHasUsagePage(desc, 0xFF0B) ||
               (node.vendorId == kVendorMchose && node.productId == 0x100A &&
                IHidTransport::descriptorHasUsagePage(desc, 0xFF00)) ||
               IHidTransport::descriptorHasReportId(desc, kClassicReport12) ||
               IHidTransport::descriptorHasReportId(desc, kClassicReport11);

    case ProtocolKind::Gmouse:
        if (hasWinCaps) {
            return !node.featureOnly &&
                   node.usagePage == 0xFF01 &&
                   node.usage == 0x0010 &&
                   node.inputReportLen >= 65 && node.outputReportLen >= 65;
        }
        return desc.isEmpty() || IHidTransport::descriptorHasUsagePage(desc, 0xFF01);

    case ProtocolKind::A5Gen1Mouse:
        if (hasWinCaps) {
            return node.usagePage == 0xFFFF && node.featureReportLen >= 65;
        }
        return desc.isEmpty() || IHidTransport::descriptorHasUsagePage(desc, 0xFFFF);

    case ProtocolKind::HeadsetBlk:
        if (hasWinCaps) {
            const bool pageOk =
                node.usagePage == 0xFF90 ||
                (node.vendorId == kVendorMchose && node.usagePage == 0xFF82);
            return !node.featureOnly &&
                   pageOk &&
                   (node.usage == 0 || node.usage == 0x0001) &&
                   node.inputReportLen >= 64 && node.outputReportLen >= 64;
        }
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF90) ||
               (node.vendorId == kVendorMchose && IHidTransport::descriptorHasUsagePage(desc, 0xFF82)) ||
               IHidTransport::descriptorHasReportId(desc, kHeadsetReportId);

    case ProtocolKind::HeadsetMc:
        if (hasWinCaps) {
            return !node.featureOnly &&
                   node.usagePage == 0xFF07 &&
                   (node.usage == 0 || node.usage == 0x0222) &&
                   node.inputReportLen >= 64 && node.outputReportLen >= 64;
        }
        return IHidTransport::descriptorHasUsagePage(desc, 0xFF07) ||
               IHidTransport::descriptorHasReportId(desc, kHeadsetReportId);

    case ProtocolKind::None:
        return false;
    }
    return false;
}

void drainInput(IHidHandle &handle) {
    std::array<uint8_t, 65> tmp{};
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

bool isAllZero(std::span<const uint8_t> bytes) {
    for (uint8_t b : bytes) {
        if (b != 0) {
            return false;
        }
    }
    return true;
}

} // namespace

ProtocolKind classifyDevice(uint16_t vid, uint16_t pid, const QString &hidName) {
    // 1) BY / V1 2.4 GHz Receivers
    if (vid == kVendorByReceiver && (pid == kPidByReceiver || pid == kPidByG98V2)) {
        return ProtocolKind::ByReceiver;
    }
    if (vid == kVendorCompxBy &&
        (pid == kPidCompxByFa09 || pid == kPidCompxByFa08 || pid == kPidCompxByFb40)) {
        return ProtocolKind::ByReceiver;
    }
    if (vid == kVendorAppleBy && pid == kPidAppleBy) {
        return ProtocolKind::ByReceiver;
    }
    if (vid == kVendorByWired && pid == kPidByZ75S) {
        return ProtocolKind::ByReceiver;
    }

    // 2) BY USB-C Wired
    if (vid == kVendorByWired && pid == kPidByWired) {
        return ProtocolKind::ByWired;
    }

    // 3) Modern MCHOSE VID (0x3837)
    if (vid == kVendorMchose) {
        switch (pid) {
        // BY/V1 receiver on 0x3837 (G87 V2)
        case 0x201B:
            return ProtocolKind::ByReceiver;

        // GLW / CZ keyboards (2.4G dongles & USB-C wired)
        case 0x3033:
        case 0x2010:
        case 0x300D:
        case 0x302C:
        case 0x200F:
        case 0x2015:
        case 0x2019:
        case 0x201F:
        case 0x2020:
        case 0x2021:
        case 0x2022:
            return ProtocolKind::GlwKeyboard;

        // V3 0x4D keyboards (receiver & USB-C wired: K87 V3, G98 V3, G87 V3)
        case 0x1015:
        case 0x2023:
        case 0x2024:
        case 0x2025:
        case 0x2026:
        case 0x2029:
        case 0x202A:
            return ProtocolKind::ModernKeyboard;

        // Modern 0x4D mice (receivers + all 23 wired mouse models)
        case 0x1014:
        case 0x1016:
        case 0x1018:
        case 0x101C:
        case 0x101D:
        case 0x102C:
        case 0x102D:
        case 0x4026:
        case 0x4027:
        case 0x4028:
        case 0x4029:
        case 0x402A:
        case 0x4030:
        case 0x4031:
        case 0x4032:
        case 0x4033:
        case 0x4034:
        case 0x4035:
        case 0x4036:
        case 0x4037:
        case 0x4038:
        case 0x403A:
        case 0x403B:
        case 0x403C:
        case 0x403D:
        case 0x403E:
        case 0x403F:
        case 0x4040:
        case 0x4041:
        case 0x4042:
            return ProtocolKind::ModernMouse;

        // Classic / Realtek inverted-feature mice on 0x3837
        case 0x1000:
        case 0x1001:
        case 0x1009:
        case 0x100A:
        case 0x100B:
        case 0x100C:
        case 0x1012:
        case 0x4010:
        case 0x4011:
        case 0x4015:
        case 0x4016:
        case 0x4018:
        case 0x4019:
        case 0x4021:
        case 0x4023:
        case 0x4110:
        case 0x4150:
            return ProtocolKind::ClassicMouse;

        // G3 V2 Gmouse (2.4G & wired)
        case 0x4245:
        case 0x418C:
            return ProtocolKind::Gmouse;

        // Wireless Headsets (BLK / Bare 55 65)
        case 0x6045:
        case 0x6009:
        case 0x600A:
        case 0x600D:
            return ProtocolKind::HeadsetBlk;

        // Wireless Headsets (MC 55 AA)
        case 0x6011:
        case 0x6013:
            return ProtocolKind::HeadsetMc;

        default:
            break;
        }
    }

    // 4) Classic MCHOSE mouse VID (0x5253: L7 / M7 / A7 / K7 families)
    if (vid == kVendorClassic) {
        return ProtocolKind::ClassicMouse;
    }

    // 5) A5 V2 Ultra wired USB-C (41E4:1101 / 1102)
    if (vid == kVendorByReceiver && (pid == 0x1101 || pid == 0x1102)) {
        if (hidName.isEmpty() || isA5V2CableName(hidName)) {
            return ProtocolKind::ClassicMouse;
        }
    }

    // 6) A5 Ultra / G3 Mouse on Realtek VID (0BDA:4762, strictly name-gated)
    if (vid == kVendorRealtek && pid == kPidRealtekA5U) {
        if (hidName.isEmpty() || isRealtekA5UltraName(hidName)) {
            return ProtocolKind::ClassicMouse;
        }
    }

    // 7) First-generation A5 Pro / A5 Pro Max mice (VID 0x2023)
    if (vid == kVendorA5Gen1) {
        switch (pid) {
        case 0xF013:
        case 0xF015:
        case 0xF017:
        case 0xF018:
        case 0xF019:
            return ProtocolKind::A5Gen1Mouse;
        default:
            break;
        }
    }

    // 8) First-generation wireless headsets (V9 / V9 Pro / S9 Pro / G9 Pro: 291D:385D)
    if (vid == kVendorHeadsetBlk && pid == kPidHeadsetV9Pro) {
        return ProtocolKind::HeadsetBlk;
    }

    return ProtocolKind::None;
}

bool isSupportedDevice(uint16_t vid, uint16_t pid, const QString &hidName) {
    return classifyDevice(vid, pid, hidName) != ProtocolKind::None;
}

IconType iconForKind(ProtocolKind kind) {
    switch (kind) {
    case ProtocolKind::ByReceiver:
    case ProtocolKind::ByWired:
    case ProtocolKind::GlwKeyboard:
    case ProtocolKind::ModernKeyboard:
        return IconType::Keyboard;
    case ProtocolKind::ModernMouse:
    case ProtocolKind::ClassicMouse:
    case ProtocolKind::Gmouse:
    case ProtocolKind::A5Gen1Mouse:
        return IconType::Mouse;
    case ProtocolKind::HeadsetBlk:
    case ProtocolKind::HeadsetMc:
        return IconType::Headphones;
    case ProtocolKind::None:
        return IconType::Generic;
    }
    return IconType::Generic;
}

QString fallbackModelName(uint16_t vid, uint16_t pid) {
    if (vid == kVendorByReceiver) {
        switch (pid) {
        case kPidByReceiver: return QStringLiteral("MCHOSE Keyboard");
        case kPidByG98V2:    return QStringLiteral("MCHOSE G98 V2");
        case 0x1101:
        case 0x1102:         return QStringLiteral("MCHOSE A5 V2 Ultra");
        default:             break;
        }
    }
    if (vid == kVendorCompxBy &&
        (pid == kPidCompxByFa09 || pid == kPidCompxByFa08 || pid == kPidCompxByFb40)) {
        return QStringLiteral("MCHOSE Keyboard");
    }
    if (vid == kVendorAppleBy && pid == kPidAppleBy) {
        return QStringLiteral("MCHOSE Keyboard");
    }
    if (vid == kVendorByWired) {
        if (pid == kPidByZ75S) return QStringLiteral("MCHOSE Z75S");
        if (pid == kPidByWired) return QStringLiteral("MCHOSE Keyboard");
    }
    if (vid == kVendorMchose) {
        if (const QString kb = modernKeyboardModelName(pid); !kb.isEmpty()) {
            return kb;
        }
        if (const QString mm = modernMouseModelName(pid); !mm.isEmpty()) {
            return mm;
        }
        if (const QString cm = classicMouseModelName(pid); !cm.isEmpty()) {
            return cm;
        }
        switch (pid) {
        case 0x201B: return QStringLiteral("MCHOSE G87 V2");
        case 0x3033:
        case 0x2010: return QStringLiteral("MCHOSE Keyboard");
        case 0x300D:
        case 0x302C: return QStringLiteral("MCHOSE Mix 87-III");
        case 0x200F: return QStringLiteral("MCHOSE K87S");
        case 0x2015:
        case 0x2019: return QStringLiteral("MCHOSE G87 V2");
        case 0x201F:
        case 0x2020: return QStringLiteral("MCHOSE K99 V3");
        case 0x2021:
        case 0x2022: return QStringLiteral("MCHOSE G75 V2");
        case 0x1015: return QStringLiteral("MCHOSE Keyboard");
        case 0x1001: return QStringLiteral("MCHOSE K7 Ultra");
        case 0x100A: return QStringLiteral("MCHOSE A7 V2 Pro");
        case 0x100B: return QStringLiteral("MCHOSE A7 V2 Ultra+");
        case 0x100C: return QStringLiteral("MCHOSE A5 V2 Ultra");
        case 0x4245:
        case 0x418C: return QStringLiteral("MCHOSE G3 V2");
        case 0x6045: return QStringLiteral("MCHOSE X9");
        case 0x600A: return QStringLiteral("MCHOSE V9 Turbo+");
        case 0x6009:
        case 0x600D: return QStringLiteral("MCHOSE V9 Turbo");
        case 0x6011: return QStringLiteral("MCHOSE V9 Pro 2");
        case 0x6013: return QStringLiteral("MCHOSE R9");
        default:     return QStringLiteral("MCHOSE Wireless Mouse");
        }
    }
    if (vid == kVendorClassic) {
        if (const QString cm = classicMouseModelName(pid); !cm.isEmpty()) {
            return cm;
        }
        return QStringLiteral("MCHOSE Wireless Mouse");
    }
    if (vid == kVendorRealtek && pid == kPidRealtekA5U) {
        return QStringLiteral("MCHOSE A5 Ultra");
    }
    if (vid == kVendorA5Gen1) {
        switch (pid) {
        case 0xF017: return QStringLiteral("MCHOSE A5 Pro");
        case 0xF018:
        case 0xF019: return QStringLiteral("MCHOSE A5 Pro Max");
        default:     return QStringLiteral("MCHOSE A5 Pro / Pro Max");
        }
    }
    if (vid == kVendorHeadsetBlk && pid == kPidHeadsetV9Pro) {
        return QStringLiteral("MCHOSE V9 Pro");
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
        lower == QLatin1String("wireless receiver") ||
        lower == QLatin1String("mchose 2.4g wireless") ||
        lower == QLatin1String("2.4g receiver")) {
        return fallback;
    }
    return name;
}

// --- Protocol 1: BY / V1 2.4 GHz Receiver ---

uint8_t byReceiverChecksum(std::span<const uint8_t> bytes) {
    uint32_t sum = 0;
    for (uint8_t b : bytes) {
        sum += b;
    }
    return static_cast<uint8_t>(sum & 0xFFu);
}

std::array<uint8_t, 20> buildByReceiverRequest(uint8_t command, uint8_t packetParam) {
    std::array<uint8_t, 20> frame{};
    frame[0] = kByReportId;
    frame[1] = command;
    frame[2] = packetParam;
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

    const uint8_t cmd = static_cast<uint8_t>(data[0] & 0x7Fu);
    const uint8_t count = data[1];
    const uint8_t seq = data[2];
    const uint8_t layerOrPage = static_cast<uint8_t>(data[3] >> 4);
    const uint8_t len = static_cast<uint8_t>(data[3] & 0x0Fu);

    if ((count == 0 && (seq != 0 || len != 0)) ||
        (count > 0 && seq >= count) ||
        len > kByChunkLen) {
        return std::nullopt;
    }

    // Reject echoes of host requests (all payload + length bytes zero)
    if (isAllZero(data.subspan(3, kByReportLen - 4))) {
        return std::nullopt;
    }

    const uint8_t expectedSum = static_cast<uint8_t>(
        (kByReportId + byReceiverChecksum(data.first(kByReportLen - 1))) & 0xFFu);
    const bool sumOk = (data[kByReportLen - 1] == expectedSum);
    // Verified MCHOSE BY firmware quirk: some firmwares leave the trailer byte at 0x00
    // on single-packet replies (count == 1 && seq == 0).
    const bool mchoseZeroTrailer = (data[kByReportLen - 1] == 0x00 && count == 1 && seq == 0);
    if (!sumOk && !mchoseZeroTrailer) {
        return std::nullopt;
    }

    if (expectedCommand.has_value() && cmd != (*expectedCommand & 0x7Fu)) {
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

std::optional<BatteryReply> parseByBatteryPayload(std::span<const uint8_t> payload,
                                                  bool g98V2ChargingQuirk) {
    if (payload.size() < 2) {
        return std::nullopt;
    }
    const uint8_t pct = payload[0];
    if (pct == 0 || pct > 100) {
        return std::nullopt;
    }
    const uint8_t status = payload[1];
    BatteryReply reply;
    reply.percent = static_cast<int>(pct);
    reply.charging = ((status & 0x10u) != 0);
    reply.full = (!reply.charging && (status & 0x0Fu) != 0 && pct == 100);
    reply.linked = true;

    // MCHOSE G98 V2 (41E4:2004) firmware reports a fixed 50% (0x32) placeholder while charging
    // with all remaining payload bytes zero; preserve charging state without overwriting real %.
    if (g98V2ChargingQuirk && reply.charging && pct == 50 &&
        (payload.size() <= 2 || isAllZero(payload.subspan(2)))) {
        reply.percentValid = false;
    }
    return reply;
}

std::optional<BatteryReply> parseByPushPacket(std::span<const uint8_t> raw) {
    // Unsolicited 0x0A push frame: [13][0A][01][00][04][type][payload][chargeFlag]...
    // Only type 0x05 carries battery; type 0x02 is a state notification (payload 0x00/0x01)
    // and MUST NOT be interpreted as battery percentage.
    for (size_t off : {size_t{0}, size_t{1}}) {
        if (raw.size() < off + 8) {
            continue;
        }
        if (raw[off] != kByReportId || (raw[off + 1] & 0x7Fu) != kByCmdPush) {
            continue;
        }
        const uint8_t pushType = raw[off + 5];
        if (pushType != 0x05) {
            return std::nullopt;
        }
        const uint8_t pct = raw[off + 6];
        const uint8_t flag = raw[off + 7];
        if (pct <= 1 || pct > 100) {
            return std::nullopt;
        }
        BatteryReply reply;
        reply.percent = static_cast<int>(pct);
        reply.charging = ((flag & 0x10u) != 0);
        reply.full = (!reply.charging && pct == 100);
        reply.linked = true;
        return reply;
    }
    return std::nullopt;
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

QString lookupBySessionAck(std::span<const uint8_t> raw) {
    // Session ACK frame: [13][05][01][00][len][sig 6 bytes...]
    // Some captures shift the 6-byte signature by 1 byte earlier (offset 4 after reportId).
    const bool hasReportId = (!raw.empty() && raw[0] == kByReportId);
    const std::span<const uint8_t> data = hasReportId ? raw.subspan(1) : raw;
    if (data.size() < 10 || (data[0] & 0x7Fu) != kByCmdSignature) {
        return {};
    }
    for (size_t off : {size_t{4}, size_t{3}, size_t{5}}) {
        if (off + 6 <= data.size()) {
            const QString model = lookupByWirelessSignature(data.subspan(off, 6));
            if (!model.isEmpty()) {
                return model;
            }
        }
    }
    return {};
}

// --- Protocol 2: BY USB-C Wired (258A:010C) ---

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

// --- Protocol 3: GLW / CZ Keyboards ---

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
    const bool sumOk = (static_cast<uint8_t>(sum & 0xFFu) == r[3]);
    const bool magicOk = (r[kGlwPayloadOffset + 2] == 0xAA && r[kGlwPayloadOffset + 3] == 0xBB);
    if (!sumOk && !magicOk) {
        return std::nullopt;
    }
    const uint8_t battByte = r[kGlwPayloadOffset + kGlwBatteryOffset];
    const int pct = static_cast<int>(battByte & 0x7Fu);
    if (pct == 0 || pct > 100) {
        return std::nullopt;
    }
    BatteryReply reply;
    reply.percent = pct;
    reply.charging = (battByte >> 7) != 0;
    reply.full = (!reply.charging && pct == 100);
    reply.linked = true;
    return reply;
}

// --- Protocol 4 & 5: QHW Modern 0x4D (V3 Keyboards & Modern Mice) ---

uint8_t xorRange(std::span<const uint8_t> buf, size_t from, size_t to) {
    uint8_t x = 0;
    for (size_t i = from; i <= to && i < buf.size(); ++i) {
        x ^= buf[i];
    }
    return x;
}

std::array<uint8_t, 64> buildModernDeviceInfoRequest(uint8_t flags) {
    std::array<uint8_t, 64> req{};
    req[0] = kModernReportId;
    req[1] = 0x01;
    req[2] = flags;
    req[3] = 0x00; // data len
    req[4] = static_cast<uint8_t>(kModernCmdInfo & 0xFFu);
    req[5] = static_cast<uint8_t>(kModernCmdInfo >> 8);
    req[6] = 0x00; // biz
    req[7] = 0x00; // seq
    if (flags == 0x01 || flags == 0x03) {
        req[kModernDataOffset] = xorRange(req, 2, 7);
    }
    return req;
}

std::optional<BatteryReply> parseModernDeviceInfoReply(std::span<const uint8_t> raw,
                                                       bool isKeyboard) {
    // Allow optional leading offset 0 or 1
    size_t base = 0;
    if (raw.size() >= kModernDataOffset + 2 && raw[0] == kModernReportId && raw[1] == 0x01) {
        base = 0;
    } else if (raw.size() >= kModernDataOffset + 3 && raw[1] == kModernReportId && raw[2] == 0x01) {
        base = 1;
    } else {
        return std::nullopt;
    }
    const std::span<const uint8_t> f = raw.subspan(base);

    const uint16_t cmd = static_cast<uint16_t>(f[4] | (static_cast<uint16_t>(f[5]) << 8));
    if (cmd != kModernCmdInfo) {
        return std::nullopt;
    }
    const size_t len = f[3];
    if (kModernDataOffset + len > f.size()) {
        return std::nullopt;
    }

    // Reject echoes of our 0-length request (len == 0)
    if (len == 0) {
        return std::nullopt;
    }

    // Off/asleep reply: receiver answers with len=1 and single 0xFF payload
    if (len < 14) {
        if (!isKeyboard || (len == 1 && f[kModernDataOffset] == 0xFF)) {
            BatteryReply asleep;
            asleep.linked = false;
            return asleep;
        }
        return std::nullopt;
    }

    // Official M HUB never rejects zeroed checksum bytes in 0x4D replies; verify XOR only
    // when flags bit 0 is set and the trailing checksum byte is present and non-zero.
    if (kModernDataOffset + len < f.size()) {
        const uint8_t rxChk = f[kModernDataOffset + len];
        if ((f[2] & 0x01u) != 0 && rxChk != 0x00 && rxChk != xorRange(f, 2, 7 + len)) {
            return std::nullopt;
        }
    }

    const uint16_t vid = static_cast<uint16_t>(
        f[kModernDataOffset] | (static_cast<uint16_t>(f[kModernDataOffset + 1]) << 8));
    if (vid != kVendorMchose) {
        return std::nullopt;
    }

    const uint16_t pairedModel = static_cast<uint16_t>(
        f[kModernDataOffset + 2] | (static_cast<uint16_t>(f[kModernDataOffset + 3]) << 8));
    if (pairedModel == 0) {
        return std::nullopt;
    }

    if (f[kModernDataOffset + 10] == 0) {
        BatteryReply asleep;
        asleep.linked = false;
        asleep.pairedVid = vid;
        asleep.pairedModelId = pairedModel;
        return asleep;
    }

    const uint8_t pct = f[kModernDataOffset + 12];
    if (pct == 0 || pct > 100) {
        return std::nullopt;
    }

    const uint8_t chgCode = f[kModernDataOffset + 11];
    BatteryReply reply;
    reply.percent = static_cast<int>(pct);
    if (isKeyboard) {
        // Keyboard V3 charge codes: 0=discharging, 1/3=charging, 4=full
        reply.charging = (chgCode == 1 || chgCode == 3);
        reply.full = (chgCode == 4 || (!reply.charging && pct == 100));
    } else {
        // Modern 0x4D mouse charge codes: 0=discharging, 1=charging, 2=full
        reply.charging = (chgCode == 1);
        reply.full = (chgCode == 2 || (!reply.charging && pct == 100));
    }
    reply.linked = true;
    reply.pairedVid = vid;
    reply.pairedModelId = pairedModel;
    return reply;
}

std::optional<BatteryReply> parseModernStatusEvent(std::span<const uint8_t> raw) {
    size_t base = 0;
    if (raw.size() >= kModernDataOffset + 4 && raw[0] == kModernReportId && raw[1] == 0x01) {
        base = 0;
    } else if (raw.size() >= kModernDataOffset + 5 && raw[1] == kModernReportId && raw[2] == 0x01) {
        base = 1;
    } else {
        return std::nullopt;
    }
    const std::span<const uint8_t> f = raw.subspan(base);
    const uint16_t cmd = static_cast<uint16_t>(f[4] | (static_cast<uint16_t>(f[5]) << 8));
    if (cmd != kModernCmdEvent) {
        return std::nullopt;
    }
    const size_t len = f[3];
    if (len < 4 || kModernDataOffset + len > f.size()) {
        return std::nullopt;
    }
    const uint8_t flagsLo = f[kModernDataOffset];
    const uint8_t flagsHi = f[kModernDataOffset + 1];
    if ((flagsLo & 0x02u) == 0) {
        return std::nullopt;
    }
    const uint8_t pct = f[kModernDataOffset + 3];
    if (pct == 0 || pct > 100) {
        return std::nullopt;
    }
    BatteryReply reply;
    reply.percent = static_cast<int>(pct);
    if ((flagsHi & 0x02u) != 0 && len > 12) {
        reply.charging = (f[kModernDataOffset + 12] == 1);
    }
    reply.linked = true;
    return reply;
}

QString modernKeyboardModelName(uint16_t modelId) {
    switch (modelId) {
    case 0x2023:
    case 0x2024: return QStringLiteral("MCHOSE K87 V3");
    case 0x2025:
    case 0x2026: return QStringLiteral("MCHOSE G98 V3");
    case 0x2029:
    case 0x202A: return QStringLiteral("MCHOSE G87 V3");
    default:     return {};
    }
}

QString modernMouseModelName(uint16_t modelId) {
    switch (modelId) {
    case 0x4026: return QStringLiteral("MCHOSE A5 V3 Ultra+");
    case 0x4027: return QStringLiteral("MCHOSE K7 V2 Pro+");
    case 0x4028: return QStringLiteral("MCHOSE K7 V2 Ultra+");
    case 0x4029: return QStringLiteral("MCHOSE G3 V3");
    case 0x402A: return QStringLiteral("MCHOSE V7");
    case 0x4030: return QStringLiteral("MCHOSE A7 V3");
    case 0x4031: return QStringLiteral("MCHOSE A7 V3 Pro");
    case 0x4032: return QStringLiteral("MCHOSE A7 V3 Pro+");
    case 0x4033: return QStringLiteral("MCHOSE A7 V3 Ultra+");
    case 0x4034: return QStringLiteral("MCHOSE A5 V3 Ultra+");
    case 0x4035: return QStringLiteral("MCHOSE A5 V3 Pro");
    case 0x4036: return QStringLiteral("MCHOSE R7 Ultra");
    case 0x4037: return QStringLiteral("MCHOSE K5 Pro");
    case 0x4038: return QStringLiteral("MCHOSE K5 Ultra");
    case 0x403A: return QStringLiteral("MCHOSE A7 V3-X");
    case 0x403B: return QStringLiteral("MCHOSE K7 V2 Pro");
    case 0x403C: return QStringLiteral("MCHOSE K7 V2 Ultra");
    case 0x403D: return QStringLiteral("MCHOSE A7 V3 Ultra");
    case 0x403E: return QStringLiteral("MCHOSE V7 Pro");
    case 0x403F: return QStringLiteral("MCHOSE A7 V3 Magnetic");
    case 0x4040: return QStringLiteral("MCHOSE K5 V2");
    case 0x4041: return QStringLiteral("MCHOSE G3 S");
    case 0x4042: return QStringLiteral("MCHOSE A5 V3 Ultra");
    default:     return {};
    }
}

// --- Protocol 6: Classic / Realtek Inverted-Feature Mice + E2 Passive ---

std::vector<uint8_t> buildClassicFeatureRequest(uint8_t reportId, size_t length) {
    const size_t n = std::max<size_t>(length, 21);
    std::vector<uint8_t> req(n, 0xFF); // inverted zero padding
    req[0] = reportId;
    req[1] = static_cast<uint8_t>(kClassicCmdStatus ^ 0xFFu); // 0xF9
    return req;
}

std::optional<BatteryReply> parseClassicFeatureReply(std::span<const uint8_t> raw,
                                                     uint8_t expectedReportId,
                                                     uint16_t usbVid,
                                                     uint16_t usbPid) {
    if (raw.size() < 13 || raw[0] != expectedReportId ||
        raw[1] != static_cast<uint8_t>(kClassicCmdStatus ^ 0xFFu)) {
        return std::nullopt;
    }

    std::array<uint8_t, 11> p{};
    bool allZero = true;
    for (size_t i = 0; i < p.size(); ++i) {
        p[i] = static_cast<uint8_t>(raw[2 + i] ^ 0xFFu);
        if (p[i] != 0) {
            allZero = false;
        }
    }
    if (allZero) {
        BatteryReply asleep;
        asleep.linked = false;
        return asleep;
    }

    const uint16_t pairedVid = static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
    const uint16_t pairedPid = static_cast<uint16_t>(p[2] | (static_cast<uint16_t>(p[3]) << 8));
    const uint8_t level = p[9];
    const uint8_t chg = p[10];

    if (usbVid == kVendorRealtek && usbPid == kPidRealtekA5U) {
        if ((pairedVid != 0x0001 && pairedVid != kVendorRealtek) || pairedPid != kPidRealtekA5U ||
            level > 100) {
            return std::nullopt;
        }
        if (level == 0) {
            BatteryReply asleep;
            asleep.linked = false;
            return asleep;
        }
    } else {
        const bool knownCrossVid =
            (usbVid == kVendorMchose && pairedVid == kVendorByReceiver) || // A5 V2 Ultra dongle 3837:100C -> 41E4:1101
            (usbVid == kVendorClassic && pairedVid == kVendorMchose);      // L7 Ultra+ / K7 Ultra on 5253:1020 -> 3837:4016/4150
        if (pairedPid == 0 || (pairedVid != usbVid && !knownCrossVid)) {
            return std::nullopt;
        }
        if (level > 100) {
            return std::nullopt;
        }
        const bool allowZeroPercent =
            (usbVid == kVendorMchose && usbPid == 0x100C) ||
            (pairedVid == kVendorByReceiver && (pairedPid == 0x1101 || pairedPid == 0x1102));
        if (level == 0 && !allowZeroPercent) {
            BatteryReply asleep;
            asleep.linked = false;
            asleep.pairedVid = pairedVid;
            asleep.pairedModelId = pairedPid;
            return asleep;
        }
    }

    BatteryReply reply;
    reply.percent = static_cast<int>(level);
    reply.charging = (chg == 1);
    reply.full = (chg == 2 || (!reply.charging && level == 100));
    reply.linked = true;
    reply.pairedVid = pairedVid;
    reply.pairedModelId = pairedPid;
    return reply;
}

std::optional<BatteryReply> parseMouseV2E2Frame(std::span<const uint8_t> raw) {
    // Passive / triggered E2 frame (A7 V2 Pro 3837:100A):
    // [0]=0x13 (report ID, not inverted), bytes [1..] XOR 0xFF -> [0]=0xE2, [3]=charging(1), [4]=percent
    size_t start = 0;
    if (raw.size() >= 6 && raw[0] == 0x13) {
        start = 1;
    } else if (raw.size() >= 5 && static_cast<uint8_t>(raw[0] ^ 0xFFu) == 0xE2) {
        start = 0;
    } else {
        return std::nullopt;
    }
    if (raw.size() < start + 5) {
        return std::nullopt;
    }
    const uint8_t marker = static_cast<uint8_t>(raw[start] ^ 0xFFu);
    if (marker != 0xE2) {
        return std::nullopt;
    }
    const uint8_t chg = static_cast<uint8_t>(raw[start + 3] ^ 0xFFu);
    const uint8_t pct = static_cast<uint8_t>(raw[start + 4] ^ 0xFFu);
    if (pct == 0 || pct > 100 || chg > 2) {
        return std::nullopt;
    }
    BatteryReply reply;
    reply.percent = static_cast<int>(pct);
    reply.charging = (chg == 1);
    reply.full = (!reply.charging && pct == 100);
    reply.linked = true;
    return reply;
}

QString classicMouseModelName(uint16_t modelId) {
    switch (modelId) {
    case 0x0010: return QStringLiteral("MCHOSE A7 Pro");
    case 0x0011: return QStringLiteral("MCHOSE A7 Ultra");
    case 0x0020: return QStringLiteral("MCHOSE M7");
    case 0x0030: return QStringLiteral("MCHOSE M7 Pro");
    case 0x0031: return QStringLiteral("MCHOSE M7 Ultra");
    case 0x0070: return QStringLiteral("MCHOSE A7");
    case 0x00A1: return QStringLiteral("MCHOSE AX5 V2");
    case 0x00B0: return QStringLiteral("MCHOSE L7 Pro");
    case 0x00B1: return QStringLiteral("MCHOSE L7 Ultra");
    case 0x00C0: return QStringLiteral("MCHOSE L7");
    case 0x1101:
    case 0x1102: return QStringLiteral("MCHOSE A5 V2 Ultra");
    case 0x4010: return QStringLiteral("MCHOSE AX5 V2");
    case 0x4011: return QStringLiteral("MCHOSE A7X Ultra");
    case 0x4015: return QStringLiteral("MCHOSE L7 Pro+");
    case 0x4016: return QStringLiteral("MCHOSE L7 Ultra+");
    case 0x4018: return QStringLiteral("MCHOSE A7 V2 Pro");
    case 0x4019: return QStringLiteral("MCHOSE A7 V2 Ultra");
    case 0x4021: return QStringLiteral("MCHOSE A7 V2 Ultra+");
    case 0x4023: return QStringLiteral("MCHOSE A7 V2 Pro+");
    case 0x4110: return QStringLiteral("MCHOSE A7 Ultra (RE)");
    case 0x4150: return QStringLiteral("MCHOSE K7 Ultra");
    default:     return {};
    }
}

// --- Protocol 7: Gmouse (MCHOSE G3 V2: 3837:4245 / 418C) ---

std::array<uint8_t, 65> buildGmouseBatteryRequest() {
    std::array<uint8_t, 65> req{};
    req[0] = 0x00;
    req[1] = 0x55;
    req[2] = 0x30;
    req[3] = 0xA5;
    req[4] = 0x0B;
    req[5] = 0x2E;
    req[6] = 0x01;
    req[7] = 0x01;
    req[8] = 0x01;
    return req;
}

std::optional<BatteryReply> parseGmouseBatteryReply(std::span<const uint8_t> raw) {
    for (size_t off : {size_t{0}, size_t{1}}) {
        if (raw.size() < off + 10) {
            continue;
        }
        if (raw[off] != 0xAA || raw[off + 1] != 0x30) {
            continue;
        }
        const uint8_t pct = raw[off + 8];
        if (pct < 1 || pct > 100) {
            return std::nullopt;
        }
        BatteryReply reply;
        reply.percent = static_cast<int>(pct);
        reply.charging = (raw[off + 9] != 0);
        reply.full = (!reply.charging && pct == 100);
        reply.linked = true;
        return reply;
    }
    return std::nullopt;
}

// --- Protocol 8: A5 Gen-1 Mice (2023:F013 / F015 / F017 / F018 / F019) ---

std::array<uint8_t, 65> buildA5Gen1BatteryRequest() {
    std::array<uint8_t, 65> req{};
    req[0] = 0x00; // Report ID 0
    req[3] = 0x02; // route = mouse
    req[4] = 0x02; // payload len
    req[5] = 0x00; // page 0
    req[6] = 0x83; // battery command
    return req;
}

std::optional<BatteryReply> parseA5Gen1BatteryReply(std::span<const uint8_t> raw) {
    if (raw.size() < 9) {
        return std::nullopt;
    }
    size_t at = 0;
    if (raw[1] == 0xA1) {
        at = 1;
    } else if (raw[0] == 0xA1) {
        at = 0;
    } else {
        return std::nullopt;
    }
    if (raw.size() < at + 8) {
        return std::nullopt;
    }
    if (raw[at + 4] != 0x00 || raw[at + 5] != 0x83) {
        return std::nullopt;
    }
    const uint8_t lv = raw[at + 7];
    if (lv == 0xFF) {
        return std::nullopt;
    }
    BatteryReply reply;
    reply.percent = (lv > 100) ? 100 : static_cast<int>(lv);
    reply.charging = (raw[at + 6] != 0);
    reply.full = (!reply.charging && reply.percent == 100);
    reply.linked = true;
    return reply;
}

// --- Protocol 9: Headsets BLK / Bare 0x55 0x65 (V9 Pro, X9, V9 Turbo) ---

std::array<uint8_t, 64> buildHeadsetBlkRequest() {
    std::array<uint8_t, 64> req{};
    req[0] = kHeadsetReportId;
    req[1] = kHeadsetBlkCmd;
    req[2] = 0x01;
    return req;
}

std::optional<BatteryReply> parseHeadsetBlkReply(std::span<const uint8_t> raw,
                                                 bool acceptUnsetState) {
    if (raw.size() >= 2 && raw[0] == kHeadsetReportId && raw[1] == kHeadsetBlkOff) {
        BatteryReply off;
        off.linked = false;
        return off;
    }
    if (raw.size() < 4 || raw[0] != kHeadsetReportId || raw[1] != kHeadsetBlkCmd) {
        return std::nullopt;
    }
    const uint8_t level = raw[2];
    const uint8_t state = raw[3];
    // Reject exact echo of request [55 65 01 00 ...]
    if (level == 0x01 && state == 0x00 && (raw.size() <= 4 || isAllZero(raw.subspan(4)))) {
        return std::nullopt;
    }
    if (state == 0x1A) {
        BatteryReply off;
        off.linked = false;
        return off;
    }
    const bool unsetValid = acceptUnsetState && state == 0x00 && level >= 1 && level <= 100;
    if (!unsetValid && state != 0x02 && state != 0x03 && state != 0x04) {
        return std::nullopt;
    }
    if (level > 100) {
        return std::nullopt;
    }
    BatteryReply reply;
    reply.percent = (state == 0x04 && level == 0) ? 100 : static_cast<int>(level);
    reply.charging = (state == 0x03);
    reply.full = (state == 0x04);
    reply.linked = true;
    return reply;
}

// --- Protocol 10: Headsets MC 0x55 0xAA (V9 Pro 2, R9) ---

std::array<uint8_t, 64> buildHeadsetMcRequest() {
    std::array<uint8_t, 64> req{};
    req[0] = kHeadsetReportId;
    req[1] = kHeadsetMcStart;
    req[2] = kHeadsetMcVer;
    req[3] = 0x00; // flags = 0
    req[4] = 0x01; // len = 1 (sub-command only)
    req[5] = 0x00; // msg type hi
    req[6] = 0x01; // msg type lo = request
    req[7] = kHeadsetMcReadBat;
    req[8] = 0x00; // checksum = 0
    return req;
}

std::optional<BatteryReply> parseHeadsetMcReply(std::span<const uint8_t> raw) {
    if (raw.size() < 9 || raw[0] != kHeadsetReportId) {
        return std::nullopt;
    }
    const std::span<const uint8_t> f = raw.subspan(1);
    if (f[0] != kHeadsetMcStart || f[1] != kHeadsetMcVer || f[4] != 0x00) {
        return std::nullopt;
    }
    const bool isReply = (f[5] == 0x01 && f[6] == kHeadsetMcReadBat);
    const bool isNotify = (f[5] == 0x04 && f[6] == kHeadsetMcNotify);
    if (!isReply && !isNotify) {
        return std::nullopt;
    }
    const size_t len = f[3];
    if (len < 3 || 6 + len >= f.size()) {
        return std::nullopt;
    }
    uint8_t check = 0;
    if (f[2] == 1) {
        check = static_cast<uint8_t>(f[2] ^ f[3] ^ f[4] ^ f[5]);
        for (size_t i = 0; i < len; ++i) {
            check ^= f[6 + i];
        }
    }
    if (f[6 + len] != check) {
        return std::nullopt;
    }
    const uint8_t online = f[7];
    if (online == 0) {
        BatteryReply off;
        off.linked = false;
        return off;
    }
    const uint8_t battByte = f[8];
    const int pct = static_cast<int>(battByte & 0x7Fu);
    if (pct > 100) {
        return std::nullopt;
    }
    BatteryReply reply;
    reply.percent = pct;
    reply.charging = (battByte & 0x80u) != 0;
    reply.full = (!reply.charging && pct == 100);
    reply.linked = true;
    return reply;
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

    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    QHash<uint32_t, QList<HidNodeInfo>> allByVidPid;
    QHash<uint32_t, QList<HidNodeInfo>> byVidPid;

    for (const HidNodeInfo &node : allNodes) {
        const auto kind = mchose::classifyDevice(node.vendorId, node.productId, node.hidName);
        if (kind == mchose::ProtocolKind::None) {
            continue;
        }
        const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
        allByVidPid[key].append(node);
        if (!mchose::isCandidateNode(node, kind)) {
            continue;
        }
        byVidPid[key].append(node);
    }

    for (auto it = byVidPid.constBegin(); it != byVidPid.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);

        // Apple VID 05AC:024F is shared with real Apple keyboards & SONiX dongles:
        // only proceed when the exact MCHOSE BY layout (FF02 20/20 + FF04 feature) is present.
        if (vid == mchose::kVendorAppleBy && pid == mchose::kPidAppleBy &&
            !mchose::hasMchoseAppleByLayout(allByVidPid.value(it.key()))) {
            continue;
        }

        QList<HidNodeInfo> nodes = it.value();
        const auto kind = mchose::classifyDevice(vid, pid, nodes.first().hidName);
        if (kind == mchose::ProtocolKind::None) {
            continue;
        }

        std::sort(nodes.begin(), nodes.end(), [kind](const HidNodeInfo &a, const HidNodeInfo &b) {
            return mchose::scoreNode(a, kind) > mchose::scoreNode(b, kind);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));
        const QString fallback = mchose::fallbackModelName(vid, pid);
        QString name = mchose::cleanDisplayName(nodes.first().hidName, fallback);

        DiscoveredDevice dev;
        dev.id = QStringLiteral("mchose-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = name;
        dev.icon = mchose::iconForKind(kind);
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("mchose:%1:%2").arg(vidHex, pidHex);
        dev.defaultHubUrl = QStringLiteral("https://www.mchose.com.cn/");
        dev.claimedVidPids = {formatVidPidLower(vid, pid)};

        if (!nodes.first().readableWritable) {
            // Do not emit permission-denied phantom entries on shared USB IDs
            if (!mchose::isDedicatedMchoseWireless(vid, pid, kind)) {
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
                reading = queryByReceiver(n, &detectedModel, fatalIo);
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
            case mchose::ProtocolKind::ClassicMouse:
                reading = queryClassicMouse(n, &detectedModel, fatalIo);
                break;
            case mchose::ProtocolKind::Gmouse:
                reading = queryGmouse(n, fatalIo);
                break;
            case mchose::ProtocolKind::A5Gen1Mouse:
                reading = queryA5Gen1Mouse(n, fatalIo);
                break;
            case mchose::ProtocolKind::HeadsetBlk:
                reading = queryHeadsetBlk(n, fatalIo);
                break;
            case mchose::ProtocolKind::HeadsetMc:
                reading = queryHeadsetMc(n, fatalIo);
                break;
            case mchose::ProtocolKind::None:
                break;
            }
            if (reading.has_value() || !detectedModel.isEmpty()) {
                break;
            }
        }

        // For shared USB IDs (3554:FA09, 258A:010C, 05AC:024F) and dual-protocol receivers
        // (3837:3033, ModernMouse, ClassicMouse), require either a verified protocol response
        // OR a verified MCHOSE wireless model signature before claiming the device.
        if (!reading.has_value() && detectedModel.isEmpty() &&
            !mchose::isDedicatedMchoseWireless(vid, pid, kind)) {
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

    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    QList<HidNodeInfo> sameVidPid;
    QList<HidNodeInfo> nodes;
    for (const HidNodeInfo &n : allNodes) {
        if (n.vendorId == vid && n.productId == pid) {
            sameVidPid.append(n);
            if (mchose::isCandidateNode(n, kind)) {
                nodes.append(n);
            }
        }
    }
    if (vid == mchose::kVendorAppleBy && pid == mchose::kPidAppleBy &&
        !mchose::hasMchoseAppleByLayout(sameVidPid)) {
        nodes.clear();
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
            reading = queryByReceiver(n, nullptr, fatalIo);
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
        case mchose::ProtocolKind::ClassicMouse:
            reading = queryClassicMouse(n, nullptr, fatalIo);
            break;
        case mchose::ProtocolKind::Gmouse:
            reading = queryGmouse(n, fatalIo);
            break;
        case mchose::ProtocolKind::A5Gen1Mouse:
            reading = queryA5Gen1Mouse(n, fatalIo);
            break;
        case mchose::ProtocolKind::HeadsetBlk:
            reading = queryHeadsetBlk(n, fatalIo);
            break;
        case mchose::ProtocolKind::HeadsetMc:
            reading = queryHeadsetMc(n, fatalIo);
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
                                                                bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    const bool isG98V2 = (node.vendorId == mchose::kVendorByReceiver &&
                          node.productId == mchose::kPidByG98V2);
    mchose::drainInput(*handle);

    std::optional<mchose::BatteryReply> battery;
    std::optional<mchose::BatteryReply> pushBattery;
    bool gotModel = false;

    // Step 1: Open BY session / query 6-byte wireless model signature (command 0x05) FIRST.
    // Verified hardware behavior: BY 2.4 GHz receivers (e.g. 41E4:2001, 3554:FA09, 3837:201B)
    // silently ignore 0x4A battery queries until a 0x05 session-open frame has been sent.
    {
        const auto sigReq = mchose::buildByReceiverRequest(mchose::kByCmdSignature, 0x01);
        const int wr = handle->writeReport(sigReq);
        if (wr < 0) {
            if (mchose::isFatalErrno(-wr)) {
                fatalIoOut = true;
                return std::nullopt;
            }
        } else {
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
                const auto span = std::span<const uint8_t>(rx.data(), static_cast<size_t>(n));
                if (auto push = mchose::parseByPushPacket(span)) {
                    pushBattery = push;
                    if (gotModel) {
                        break;
                    }
                    continue;
                }
                if (auto pkt = mchose::parseByReceiverPacket(span, mchose::kByCmdSignature)) {
                    const QString model = mchose::lookupBySessionAck(span);
                    if (!model.isEmpty() && detectedModelOut != nullptr) {
                        *detectedModelOut = model;
                    }
                    gotModel = true;
                    break;
                }
                // Some firmwares reply directly to 0x4A if a previous query was in flight
                if (auto pkt = mchose::parseByReceiverPacket(span, mchose::kByCmdBattery)) {
                    if (pkt->count >= 1) {
                        if (auto b = mchose::parseByBatteryPayload(
                                std::span<const uint8_t>(pkt->payload.data(), pkt->payloadLen), isG98V2)) {
                            battery = b;
                            break;
                        }
                    }
                }
            }
        }
    }

    // Step 2: Query battery (command 0x4A), alternating packetParam 0x01 / 0x00 across attempts
    // to cover both MCHOSE M HUB (0x01) and OEM BY (0x00) receiver firmware variants.
    for (int attempt = 0; attempt < 2 && !battery.has_value(); ++attempt) {
        const uint8_t param = (attempt == 0) ? 0x01 : 0x00;
        const auto battReq = mchose::buildByReceiverRequest(mchose::kByCmdBattery, param);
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
            const auto span = std::span<const uint8_t>(rx.data(), static_cast<size_t>(n));
            if (auto pkt = mchose::parseByReceiverPacket(span, mchose::kByCmdBattery)) {
                if (pkt->count >= 1) {
                    if (auto b = mchose::parseByBatteryPayload(
                            std::span<const uint8_t>(pkt->payload.data(), pkt->payloadLen), isG98V2)) {
                        battery = b;
                        break;
                    }
                }
            }
            if (!gotModel) {
                const QString model = mchose::lookupBySessionAck(span);
                if (!model.isEmpty()) {
                    if (detectedModelOut != nullptr) {
                        *detectedModelOut = model;
                    }
                    gotModel = true;
                }
            }
            if (!pushBattery.has_value()) {
                if (auto push = mchose::parseByPushPacket(span)) {
                    pushBattery = push;
                }
            }
        }
    }

    if (!battery.has_value()) {
        battery = pushBattery;
    }
    if (!battery.has_value()) {
        return std::nullopt;
    }

    DeviceReading r;
    r.state = battery->charging ? DeviceState::Charging : DeviceState::Active;
    if (battery->percentValid) {
        r.batteryPercent = battery->percent;
    }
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
        // Retry up to 4 times because the first wired feature reply can return stale data
        for (int attempt = 0; attempt < 4; ++attempt) {
            const int sr = handle->sendFeatureReport(req);
            if (sr < 0) {
                if (mchose::isFatalErrno(-sr)) {
                    fatalIoOut = true;
                    return std::nullopt;
                }
                break;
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
                break;
            }
            if (auto parsed = mchose::parseByWiredBatteryResponse(
                    reportId, std::span<const uint8_t>(resp.data(), static_cast<size_t>(gr)))) {
                DeviceReading r;
                r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
                r.batteryPercent = parsed->percent;
                return r;
            }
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

    // Keyboard V3 models use flags 0x01 (G98 V3 / K87 V3) or 0x03 (G87 V3);
    // Modern mice always use flags 0x01.
    std::array<uint8_t, 2> flagCandidates{0x01, 0x03};
    const size_t flagCount = isKeyboard ? 2 : 1;

    for (size_t fIdx = 0; fIdx < flagCount; ++fIdx) {
        const auto req = mchose::buildModernDeviceInfoRequest(flagCandidates[fIdx]);
        const int maxAttempts = isKeyboard ? 1 : 2;
        for (int attempt = 0; attempt < maxAttempts; ++attempt) {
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
                const auto span = std::span<const uint8_t>(rx.data(), static_cast<size_t>(n));
                if (auto parsed = mchose::parseModernDeviceInfoReply(span, isKeyboard)) {
                    if (detectedModelOut != nullptr && parsed->pairedModelId != 0) {
                        const QString model = isKeyboard
                                                  ? mchose::modernKeyboardModelName(parsed->pairedModelId)
                                                  : mchose::modernMouseModelName(parsed->pairedModelId);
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
                if (!isKeyboard) {
                    if (auto evt = mchose::parseModernStatusEvent(span)) {
                        DeviceReading r;
                        r.state = evt->charging ? DeviceState::Charging : DeviceState::Active;
                        r.batteryPercent = evt->percent;
                        return r;
                    }
                }
            }
        }
    }

    return std::nullopt;
}

std::optional<DeviceReading> MchoseHidProvider::queryClassicMouse(const HidNodeInfo &node,
                                                                  QString *detectedModelOut,
                                                                  bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    // Special E2 passive/poke path for A7 V2 Pro (3837:100A) on 0xFF00 in/out collection
    const bool isE2Node =
        (node.vendorId == mchose::kVendorMchose && node.productId == 0x100A &&
         !node.featureOnly &&
         (node.usagePage == 0xFF00 ||
          (node.usagePage == 0 && IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF00) &&
           !IHidTransport::descriptorHasUsagePage(node.reportDescriptor, 0xFF01))));

    if (isE2Node) {
        mchose::drainInput(*handle);
        const size_t outLen = (node.outputReportLen >= 21) ? static_cast<size_t>(node.outputReportLen) : 65;
        const auto poke = mchose::buildClassicFeatureRequest(mchose::kClassicReport11, outLen);
        const int wr = handle->writeReport(poke);
        if (wr < 0 && mchose::isFatalErrno(-wr)) {
            fatalIoOut = true;
            return std::nullopt;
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
            if (auto parsed = mchose::parseMouseV2E2Frame(
                    std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)))) {
                DeviceReading r;
                r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
                r.batteryPercent = parsed->percent;
                return r;
            }
        }
        return std::nullopt;
    }

    // Standard Classic / Realtek inverted feature report path (0x12 / 0x11)
    const bool preferReport11 =
        (node.vendorId == mchose::kVendorRealtek && node.productId == mchose::kPidRealtekA5U) ||
        (node.vendorId == mchose::kVendorMchose &&
         (node.productId == 0x100C || node.productId == 0x1001 || node.productId == 0x4150));

    std::array<uint8_t, 2> reports = preferReport11
                                         ? std::array<uint8_t, 2>{mchose::kClassicReport11, mchose::kClassicReport12}
                                         : std::array<uint8_t, 2>{mchose::kClassicReport12, mchose::kClassicReport11};
    const size_t reportCount =
        (node.vendorId == mchose::kVendorRealtek && node.productId == mchose::kPidRealtekA5U) ? 1 : 2;

    std::optional<DeviceReading> asleepCandidate;
    for (size_t rIdx = 0; rIdx < reportCount; ++rIdx) {
        const uint8_t reportId = reports[rIdx];
        const size_t featLen =
            (node.featureReportLen >= 21)
                ? static_cast<size_t>(node.featureReportLen)
                : ((reportId == mchose::kClassicReport11) ? size_t{21} : size_t{65});
        const auto req = mchose::buildClassicFeatureRequest(reportId, featLen);

        for (int attempt = 0; attempt < 3; ++attempt) {
            const int sr = handle->sendFeatureReport(req);
            if (sr < 0) {
                if (mchose::isFatalErrno(-sr)) {
                    fatalIoOut = true;
                    return std::nullopt;
                }
                break;
            }
            if (m_wiredSettleMs > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min(m_wiredSettleMs, 90)));
            }
            std::vector<uint8_t> resp(featLen, 0);
            resp[0] = reportId;
            const int gr = handle->getFeatureReport(resp);
            if (gr < 0) {
                if (mchose::isFatalErrno(-gr)) {
                    fatalIoOut = true;
                    return std::nullopt;
                }
                continue;
            }
            if (auto parsed = mchose::parseClassicFeatureReply(
                    std::span<const uint8_t>(resp.data(), static_cast<size_t>(gr)),
                    reportId, node.vendorId, node.productId)) {
                if (detectedModelOut != nullptr && parsed->pairedModelId != 0) {
                    const QString model = mchose::classicMouseModelName(parsed->pairedModelId);
                    if (!model.isEmpty()) {
                        *detectedModelOut = model;
                    }
                }
                if (!parsed->linked) {
                    DeviceReading slp;
                    slp.state = DeviceState::Sleeping;
                    asleepCandidate = slp;
                    continue;
                }
                DeviceReading r;
                r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
                r.batteryPercent = parsed->percent;
                return r;
            }
        }
    }

    return asleepCandidate;
}

std::optional<DeviceReading> MchoseHidProvider::queryGmouse(const HidNodeInfo &node,
                                                            bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    mchose::drainInput(*handle);
    const auto req = mchose::buildGmouseBatteryRequest();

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
            if (auto parsed = mchose::parseGmouseBatteryReply(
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

std::optional<DeviceReading> MchoseHidProvider::queryA5Gen1Mouse(const HidNodeInfo &node,
                                                                bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    const auto req = mchose::buildA5Gen1BatteryRequest();
    const int settleMs = (m_wiredSettleMs > 0) ? std::min(m_wiredSettleMs, 35) : 0;

    for (int attempt = 0; attempt < 6; ++attempt) {
        if (attempt == 0 || attempt == 3) {
            const int sr = handle->sendFeatureReport(req);
            if (sr < 0) {
                if (mchose::isFatalErrno(-sr)) {
                    fatalIoOut = true;
                }
                return std::nullopt;
            }
            if (settleMs > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(settleMs));
            }
        }
        std::array<uint8_t, 65> resp{};
        resp[0] = 0x00;
        const int gr = handle->getFeatureReport(resp);
        if (gr < 0) {
            if (mchose::isFatalErrno(-gr)) {
                fatalIoOut = true;
                return std::nullopt;
            }
        } else if (auto parsed = mchose::parseA5Gen1BatteryReply(
                       std::span<const uint8_t>(resp.data(), static_cast<size_t>(gr)))) {
            DeviceReading r;
            r.state = parsed->charging ? DeviceState::Charging : DeviceState::Active;
            r.batteryPercent = parsed->percent;
            return r;
        }
        if (settleMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(settleMs));
        }
    }

    return std::nullopt;
}

std::optional<DeviceReading> MchoseHidProvider::queryHeadsetBlk(const HidNodeInfo &node,
                                                                bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    const bool acceptUnset = (node.vendorId == mchose::kVendorHeadsetBlk &&
                              node.productId == mchose::kPidHeadsetV9Pro);
    const auto req = mchose::buildHeadsetBlkRequest();

    for (int attempt = 0; attempt < 2; ++attempt) {
        mchose::drainInput(*handle);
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
            if (auto parsed = mchose::parseHeadsetBlkReply(
                    std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)), acceptUnset)) {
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

std::optional<DeviceReading> MchoseHidProvider::queryHeadsetMc(const HidNodeInfo &node,
                                                               bool &fatalIoOut) {
    fatalIoOut = false;
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    mchose::drainInput(*handle);
    const auto req = mchose::buildHeadsetMcRequest();

    const int wr = handle->writeReport(req);
    if (wr < 0) {
        if (mchose::isFatalErrno(-wr)) {
            fatalIoOut = true;
        }
        return std::nullopt;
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
        if (auto parsed = mchose::parseHeadsetMcReply(
                std::span<const uint8_t>(rx.data(), static_cast<size_t>(n)))) {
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

    return std::nullopt;
}

} // namespace bw
