#include "providers/UsbWiredProvider.h"

#include <QDir>
#include <QFile>
#include <QSet>
#include <algorithm>

namespace bw {

namespace {

QString readTrimmedFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.readAll()).trimmed();
}

bool parseHex16(const QString &raw, uint16_t &out) {
    QString s = raw.trimmed();
    if (s.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        s = s.mid(2);
    }
    if (s.isEmpty() || s.size() > 4) {
        return false;
    }
    bool ok = false;
    const uint val = s.toUInt(&ok, 16);
    if (!ok || val > 0xFFFF) {
        return false;
    }
    out = static_cast<uint16_t>(val);
    return true;
}

struct KnownWiredPreset {
    uint16_t vid;
    uint16_t pid;
    const char *name;
    IconType icon;
    const char *hubUrl;
};

const KnownWiredPreset *findKnownPreset(uint16_t vid, uint16_t pid) {
    static const KnownWiredPreset kPresets[] = {
        {0x19f5, 0xfe24, "Magger 68HE", IconType::Keyboard, "https://luminkey.club/"},
    };
    for (const auto &p : kPresets) {
        if (p.vid == vid && p.pid == pid) {
            return &p;
        }
    }
    return nullptr;
}

IconType inferUsbIcon(const QString &nameLower, bool hasKeyboardProto, bool hasMouseProto) {
    if (nameLower.contains(QLatin1String("keyboard")) ||
        nameLower.contains(QLatin1String("keyb")) ||
        nameLower.contains(QLatin1String("magger")) ||
        nameLower.contains(QLatin1String("wooting")) ||
        nameLower.contains(QLatin1String("keychron")) ||
        nameLower.contains(QLatin1String("akko")) ||
        nameLower.contains(QLatin1String("luminkey")) ||
        nameLower.contains(QLatin1String("kbd")) ||
        nameLower.contains(QLatin1String("68he")) ||
        nameLower.contains(QLatin1String("60he"))) {
        return IconType::Keyboard;
    }
    if (nameLower.contains(QLatin1String("mouse")) ||
        nameLower.contains(QLatin1String("viper")) ||
        nameLower.contains(QLatin1String("superlight")) ||
        nameLower.contains(QLatin1String("deathadder"))) {
        return IconType::Mouse;
    }
    if (nameLower.contains(QLatin1String("headset")) ||
        nameLower.contains(QLatin1String("headphone")) ||
        nameLower.contains(QLatin1String("audio")) ||
        nameLower.contains(QLatin1String("dac"))) {
        return IconType::Headphones;
    }
    if (nameLower.contains(QLatin1String("gamepad")) ||
        nameLower.contains(QLatin1String("controller")) ||
        nameLower.contains(QLatin1String("dualsense")) ||
        nameLower.contains(QLatin1String("xbox"))) {
        return IconType::Gamepad;
    }
    if (hasMouseProto) {
        return IconType::Mouse;
    }
    if (hasKeyboardProto) {
        return IconType::Keyboard;
    }
    return IconType::Generic;
}

} // namespace

UsbWiredProvider::UsbWiredProvider(const ProfileRegistry &registry, QString sysfsUsbRoot)
    : m_registry(registry), m_sysfsUsbRoot(std::move(sysfsUsbRoot)) {}

bool UsbWiredProvider::parseVidPid(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    const QStringList parts = sourceId.trimmed().split(QLatin1Char(':'));
    if (parts.size() != 2) {
        return false;
    }
    return parseHex16(parts[0], vidOut) && parseHex16(parts[1], pidOut);
}

QString UsbWiredProvider::formatVidPid(uint16_t vid, uint16_t pid) {
    return QStringLiteral("%1:%2")
        .arg(vid, 4, 16, QLatin1Char('0'))
        .arg(pid, 4, 16, QLatin1Char('0'));
}

bool UsbWiredProvider::isClaimedByProfile(uint16_t vid, uint16_t pid) const {
    for (const DeviceProfile &profile : m_registry.allProfiles()) {
        for (const HidMatchRule &rule : profile.match) {
            if (rule.vendorId == vid && rule.productIds.contains(pid)) {
                return true;
            }
        }
    }
    return false;
}

bool UsbWiredProvider::isUsbDevicePresent(uint16_t vid, uint16_t pid) const {
    QDir root(m_sysfsUsbRoot);
    if (!root.exists()) {
        return false;
    }
    const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : entries) {
        if (entry.contains(QLatin1Char(':'))) {
            continue;
        }
        const QString devDir = root.filePath(entry);
        uint16_t dVid = 0;
        uint16_t dPid = 0;
        if (parseHex16(readTrimmedFile(devDir + QStringLiteral("/idVendor")), dVid) &&
            parseHex16(readTrimmedFile(devDir + QStringLiteral("/idProduct")), dPid)) {
            if (dVid == vid && dPid == pid) {
                return true;
            }
        }
    }
    return false;
}

QList<DiscoveredDevice> UsbWiredProvider::discover() {
    QList<DiscoveredDevice> result;
    QDir root(m_sysfsUsbRoot);
    if (!root.exists()) {
        return result;
    }

    QSet<QString> seenVidPid;
    const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : entries) {
        if (entry.contains(QLatin1Char(':'))) {
            continue; // Interface node, not a USB device
        }
        const QString devDir = root.filePath(entry);
        uint16_t vid = 0;
        uint16_t pid = 0;
        if (!parseHex16(readTrimmedFile(devDir + QStringLiteral("/idVendor")), vid) ||
            !parseHex16(readTrimmedFile(devDir + QStringLiteral("/idProduct")), pid)) {
            continue;
        }

        // Skip USB root hubs and hubs (class 09)
        const QString devClass = readTrimmedFile(devDir + QStringLiteral("/bDeviceClass")).toLower();
        if (devClass == QLatin1String("09")) {
            continue;
        }

        if (isClaimedByProfile(vid, pid)) {
            continue;
        }

        const QString vidPid = formatVidPid(vid, pid);
        if (seenVidPid.contains(vidPid)) {
            continue;
        }

        // Inspect USB interfaces to focus on HID peripherals (keyboards, wired mice, gamepads, etc.)
        bool hasHidInterface = false;
        bool hasKeyboardProto = false;
        bool hasMouseProto = false;
        QDir devDirObj(devDir);
        const QStringList subDirs = devDirObj.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString &sub : subDirs) {
            if (!sub.contains(QLatin1Char(':'))) {
                continue;
            }
            const QString ifaceDir = devDirObj.filePath(sub);
            const QString ifaceClass = readTrimmedFile(ifaceDir + QStringLiteral("/bInterfaceClass")).toLower();
            if (ifaceClass == QLatin1String("03")) {
                hasHidInterface = true;
                const QString proto = readTrimmedFile(ifaceDir + QStringLiteral("/bInterfaceProtocol")).toLower();
                if (proto == QLatin1String("01")) {
                    hasKeyboardProto = true;
                } else if (proto == QLatin1String("02")) {
                    hasMouseProto = true;
                }
            }
        }

        if (!hasHidInterface) {
            continue;
        }

        seenVidPid.insert(vidPid);

        const QString manufacturer = readTrimmedFile(devDir + QStringLiteral("/manufacturer"));
        const QString product = readTrimmedFile(devDir + QStringLiteral("/product"));

        DiscoveredDevice dev;
        dev.id = QStringLiteral("usb:") + vidPid;
        dev.provider = providerType();
        dev.sourceId = vidPid;
        dev.connected = true;
        dev.isWiredOnly = true;

        if (const KnownWiredPreset *preset = findKnownPreset(vid, pid)) {
            dev.defaultName = QString::fromUtf8(preset->name);
            dev.icon = preset->icon;
            dev.defaultHubUrl = QString::fromUtf8(preset->hubUrl);
        } else {
            if (!product.isEmpty()) {
                dev.defaultName = product;
            } else if (!manufacturer.isEmpty()) {
                dev.defaultName = QStringLiteral("%1 (%2)").arg(manufacturer, vidPid);
            } else {
                dev.defaultName = QStringLiteral("USB %1").arg(vidPid.toUpper());
            }
            const QString combinedLower = (manufacturer + QLatin1Char(' ') + product).toLower();
            dev.icon = inferUsbIcon(combinedLower, hasKeyboardProto, hasMouseProto);
        }

        result.append(dev);
    }

    std::sort(result.begin(), result.end(), [](const DiscoveredDevice &a, const DiscoveredDevice &b) {
        return a.sourceId < b.sourceId;
    });
    return result;
}

std::optional<DeviceReading> UsbWiredProvider::pollDevice(const QString &sourceId, bool) {
    DeviceReading reading;
    if (sourceId.trimmed().compare(QLatin1String("manual"), Qt::CaseInsensitive) == 0) {
        reading.state = DeviceState::Active;
        return reading;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!parseVidPid(sourceId, vid, pid)) {
        reading.state = DeviceState::Disconnected;
        return reading;
    }

    reading.state = isUsbDevicePresent(vid, pid) ? DeviceState::Active : DeviceState::Disconnected;
    return reading;
}

} // namespace bw
