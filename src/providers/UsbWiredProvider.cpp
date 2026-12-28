#include "providers/UsbWiredProvider.h"

#include <QDir>
#include <QFile>
#include <QMap>
#include <QSet>
#include <QTextStream>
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

bool parseHidIdLine(const QString &val, uint16_t &busOut, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: BBBB:VVVVVVVV:PPPPPPPP
    const QStringList parts = val.trimmed().split(QLatin1Char(':'));
    if (parts.size() != 3) {
        return false;
    }
    bool okBus = false, okVid = false, okPid = false;
    const uint bus = parts[0].toUInt(&okBus, 16);
    const uint vid = parts[1].toUInt(&okVid, 16);
    const uint pid = parts[2].toUInt(&okPid, 16);
    if (!okBus || !okVid || !okPid || bus > 0xFFFF || vid > 0xFFFF || pid > 0xFFFF) {
        return false;
    }
    busOut = static_cast<uint16_t>(bus);
    vidOut = static_cast<uint16_t>(vid);
    pidOut = static_cast<uint16_t>(pid);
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
        {0x3554, 0xf505, "VGN Dragonfly", IconType::Mouse, "https://hub.atk.pro/"},
        {0x3554, 0xf506, "VGN Dragonfly", IconType::Mouse, "https://hub.atk.pro/"},
    };
    for (const auto &p : kPresets) {
        if (p.vid == vid && p.pid == pid) {
            return &p;
        }
    }
    return nullptr;
}

IconType inferHardwareIcon(const QString &nameLower,
                           bool hasKeyboardProto,
                           bool hasMouseProto,
                           bool hasAudioClass,
                           bool hasVideoClass) {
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
        nameLower.contains(QLatin1String("dragonfly")) ||
        nameLower.contains(QLatin1String("deathadder")) ||
        nameLower.contains(QLatin1String("basilisk")) ||
        nameLower.contains(QLatin1String("orochi")) ||
        nameLower.contains(QLatin1String("naga")) ||
        nameLower.contains(QLatin1String("g pro")) ||
        nameLower.contains(QLatin1String("g305")) ||
        nameLower.contains(QLatin1String("g502")) ||
        nameLower.contains(QLatin1String("g703")) ||
        nameLower.contains(QLatin1String("g903")) ||
        nameLower.contains(QLatin1String("mx master")) ||
        nameLower.contains(QLatin1String("mx anywhere")) ||
        nameLower.contains(QLatin1String("mx vertical")) ||
        nameLower.contains(QLatin1String("lamzu")) ||
        nameLower.contains(QLatin1String("pulsar")) ||
        nameLower.contains(QLatin1String("vxe")) ||
        nameLower.contains(QLatin1String("atk ")) ||
        nameLower.contains(QLatin1String("aerox")) ||
        nameLower.contains(QLatin1String("zowie")) ||
        nameLower.contains(QLatin1String("scyrox")) ||
        nameLower.contains(QLatin1String("wlmouse")) ||
        nameLower.contains(QLatin1String("finalmouse")) ||
        nameLower.contains(QLatin1String("mchose")) ||
        nameLower.contains(QLatin1String("zaopin")) ||
        nameLower.contains(QLatin1String("incott")) ||
        nameLower.contains(QLatin1String("xm2")) ||
        nameLower.contains(QLatin1String("op1"))) {
        return IconType::Mouse;
    }
    if (hasVideoClass ||
        nameLower.contains(QLatin1String("webcam")) ||
        nameLower.contains(QLatin1String("camera")) ||
        nameLower.contains(QLatin1String("facecam")) ||
        nameLower.contains(QLatin1String("brio")) ||
        nameLower.contains(QLatin1String("kiyo"))) {
        return IconType::Webcam;
    }
    if (nameLower.contains(QLatin1String("microphone")) ||
        nameLower.contains(QLatin1String("quadcast")) ||
        nameLower.contains(QLatin1String("solocast")) ||
        nameLower.contains(QLatin1String("fifine")) ||
        nameLower.contains(QLatin1String("yeti")) ||
        nameLower.contains(QLatin1String("podmic")) ||
        nameLower.contains(QLatin1String("at2020")) ||
        nameLower.contains(QLatin1String("shure")) ||
        nameLower.contains(QLatin1String("rode")) ||
        nameLower.contains(QLatin1String("wave:")) ||
        nameLower.contains(QLatin1String(" mic")) ||
        nameLower.endsWith(QLatin1String("mic"))) {
        return IconType::Microphone;
    }
    if (nameLower.contains(QLatin1String("headset")) ||
        nameLower.contains(QLatin1String("headphone")) ||
        nameLower.contains(QLatin1String("audio")) ||
        nameLower.contains(QLatin1String("earbud")) ||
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
    if (hasAudioClass) {
        return IconType::Headphones;
    }
    return IconType::Generic;
}

QString interfaceClassLabel(const QString &ifaceClass) {
    if (ifaceClass == QLatin1String("01")) return QStringLiteral("Audio");
    if (ifaceClass == QLatin1String("03")) return QStringLiteral("HID");
    if (ifaceClass == QLatin1String("08")) return QStringLiteral("Storage");
    if (ifaceClass == QLatin1String("0e")) return QStringLiteral("Video");
    if (ifaceClass == QLatin1String("e0")) return QStringLiteral("Wireless");
    if (ifaceClass == QLatin1String("ff")) return QStringLiteral("Vendor");
    return {};
}

} // namespace

UsbWiredProvider::UsbWiredProvider(const ProfileRegistry &registry,
                                   QString sysfsUsbRoot,
                                   QString sysfsHidrawRoot,
                                   QString usbIdsPath)
    : m_registry(registry),
      m_sysfsUsbRoot(std::move(sysfsUsbRoot)),
      m_sysfsHidrawRoot(std::move(sysfsHidrawRoot)),
      m_usbIdsPath(std::move(usbIdsPath)) {}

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

bool UsbWiredProvider::isHidDevicePresent(uint16_t vid, uint16_t pid) const {
    QDir root(m_sysfsHidrawRoot);
    if (!root.exists()) {
        return false;
    }
    const QStringList entries = root.entryList({QStringLiteral("hidraw*")},
                                               QDir::Dirs | QDir::NoDotAndDotDot,
                                               QDir::Name);
    for (const QString &entry : entries) {
        const QString uevent = readTrimmedFile(root.filePath(entry) + QStringLiteral("/device/uevent"));
        for (const QString &line : uevent.split(QLatin1Char('\n'))) {
            if (line.startsWith(QLatin1String("HID_ID="))) {
                uint16_t bus = 0, dVid = 0, dPid = 0;
                if (parseHidIdLine(line.mid(7), bus, dVid, dPid) && dVid == vid && dPid == pid) {
                    return true;
                }
            }
        }
    }
    return false;
}

QString UsbWiredProvider::lookupUsbIdsName(uint16_t vid, uint16_t pid) const {
    if (m_usbIdsPath.isEmpty()) {
        return {};
    }
    QFile f(m_usbIdsPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }

    const QString targetVid = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
    const QString targetPid = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

    QString vendorName;
    bool inVendor = false;

    QTextStream ts(&f);
    while (!ts.atEnd()) {
        const QString line = ts.readLine();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        // USB class section begins with "C " after device list
        if (line.startsWith(QLatin1String("C "))) {
            break;
        }
        if (!line.startsWith(QLatin1Char('\t'))) {
            if (inVendor) {
                break; // Passed target vendor block without matching PID
            }
            if (line.size() >= 6 &&
                line.left(4).compare(targetVid, Qt::CaseInsensitive) == 0 &&
                line[4] == QLatin1Char(' ')) {
                vendorName = line.mid(4).trimmed();
                inVendor = true;
            }
        } else if (inVendor && !line.startsWith(QLatin1String("\t\t"))) {
            const QString sub = line.mid(1);
            if (sub.size() >= 6 &&
                sub.left(4).compare(targetPid, Qt::CaseInsensitive) == 0 &&
                sub[4] == QLatin1Char(' ')) {
                const QString prodName = sub.mid(4).trimmed();
                if (!vendorName.isEmpty() &&
                    !prodName.startsWith(vendorName, Qt::CaseInsensitive)) {
                    return vendorName + QLatin1Char(' ') + prodName;
                }
                return prodName;
            }
        }
    }
    return vendorName;
}

QList<SystemHardwareDevice> UsbWiredProvider::enumerateAllUsbAndHid() const {
    struct EntryAccum {
        uint16_t vid = 0;
        uint16_t pid = 0;
        QString vidPid;
        QString manufacturer;
        QString product;
        QString hidName;
        QStringList hidNodes;
        QStringList ifaceLabels;
        bool hasUsb = false;
        bool hasHid = false;
        bool hasKeyboardProto = false;
        bool hasMouseProto = false;
        bool hasAudioClass = false;
        bool hasVideoClass = false;
        bool isBluetoothHid = false;
    };

    QMap<QString, EntryAccum> byVidPid;

    // 1. Scan all non-hub USB devices from /sys/bus/usb/devices
    QDir usbRoot(m_sysfsUsbRoot);
    if (usbRoot.exists()) {
        const QStringList entries = usbRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString &entry : entries) {
            if (entry.contains(QLatin1Char(':'))) {
                continue;
            }
            const QString devDir = usbRoot.filePath(entry);
            uint16_t vid = 0;
            uint16_t pid = 0;
            if (!parseHex16(readTrimmedFile(devDir + QStringLiteral("/idVendor")), vid) ||
                !parseHex16(readTrimmedFile(devDir + QStringLiteral("/idProduct")), pid)) {
                continue;
            }
            const QString devClass = readTrimmedFile(devDir + QStringLiteral("/bDeviceClass")).toLower();
            if (devClass == QLatin1String("09")) {
                continue; // Skip USB hubs
            }

            const QString vidPid = formatVidPid(vid, pid);
            EntryAccum &acc = byVidPid[vidPid];
            acc.vid = vid;
            acc.pid = pid;
            acc.vidPid = vidPid;
            acc.hasUsb = true;

            const QString man = readTrimmedFile(devDir + QStringLiteral("/manufacturer"));
            const QString prod = readTrimmedFile(devDir + QStringLiteral("/product"));
            if (!man.isEmpty() && acc.manufacturer.isEmpty()) acc.manufacturer = man;
            if (!prod.isEmpty() && acc.product.isEmpty()) acc.product = prod;

            QDir devDirObj(devDir);
            const QStringList subDirs = devDirObj.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for (const QString &sub : subDirs) {
                if (!sub.contains(QLatin1Char(':'))) {
                    continue;
                }
                const QString ifaceDir = devDirObj.filePath(sub);
                const QString ifaceClass = readTrimmedFile(ifaceDir + QStringLiteral("/bInterfaceClass")).toLower();
                const QString lbl = interfaceClassLabel(ifaceClass);
                if (!lbl.isEmpty() && !acc.ifaceLabels.contains(lbl)) {
                    acc.ifaceLabels.append(lbl);
                }
                if (ifaceClass == QLatin1String("01")) {
                    acc.hasAudioClass = true;
                } else if (ifaceClass == QLatin1String("0e")) {
                    acc.hasVideoClass = true;
                } else if (ifaceClass == QLatin1String("03")) {
                    acc.hasHid = true;
                    const QString proto = readTrimmedFile(ifaceDir + QStringLiteral("/bInterfaceProtocol")).toLower();
                    if (proto == QLatin1String("01")) {
                        acc.hasKeyboardProto = true;
                    } else if (proto == QLatin1String("02")) {
                        acc.hasMouseProto = true;
                    }
                }
            }
        }
    }

    // 2. Scan all HID devices from /sys/class/hidraw (covers USB HID, Bluetooth HID, etc.)
    QDir hidRoot(m_sysfsHidrawRoot);
    if (hidRoot.exists()) {
        const QStringList entries = hidRoot.entryList({QStringLiteral("hidraw*")},
                                                      QDir::Dirs | QDir::NoDotAndDotDot,
                                                      QDir::Name);
        for (const QString &entry : entries) {
            const QString uevent = readTrimmedFile(hidRoot.filePath(entry) + QStringLiteral("/device/uevent"));
            uint16_t bus = 0, vid = 0, pid = 0;
            bool hasId = false;
            QString hidName;
            for (const QString &line : uevent.split(QLatin1Char('\n'))) {
                if (line.startsWith(QLatin1String("HID_ID="))) {
                    hasId = parseHidIdLine(line.mid(7), bus, vid, pid);
                } else if (line.startsWith(QLatin1String("HID_NAME="))) {
                    hidName = line.mid(9).trimmed();
                }
            }
            if (!hasId || (vid == 0 && pid == 0)) {
                continue;
            }

            const QString vidPid = formatVidPid(vid, pid);
            EntryAccum &acc = byVidPid[vidPid];
            acc.vid = vid;
            acc.pid = pid;
            acc.vidPid = vidPid;
            acc.hasHid = true;
            if (bus == 0x0005) {
                acc.isBluetoothHid = true;
            }
            if (!hidName.isEmpty() && acc.hidName.isEmpty()) {
                acc.hidName = hidName;
            }
            if (!acc.hidNodes.contains(entry)) {
                acc.hidNodes.append(entry);
            }
        }
    }

    QList<SystemHardwareDevice> out;
    out.reserve(byVidPid.size());
    for (auto it = byVidPid.constBegin(); it != byVidPid.constEnd(); ++it) {
        const EntryAccum &acc = it.value();
        SystemHardwareDevice dev;
        dev.vidPid = acc.vidPid;
        dev.hasUsb = acc.hasUsb;
        dev.hasHid = acc.hasHid;
        dev.isBluetoothHid = acc.isBluetoothHid;

        if (acc.hasUsb && acc.hasHid) {
            dev.busLabel = QStringLiteral("USB + HID");
        } else if (acc.isBluetoothHid) {
            dev.busLabel = QStringLiteral("HID (Bluetooth)");
        } else if (acc.hasHid) {
            dev.busLabel = QStringLiteral("HID");
        } else {
            dev.busLabel = QStringLiteral("USB");
        }

        QStringList details;
        if (!acc.hidNodes.isEmpty()) {
            if (acc.hidNodes.size() <= 2) {
                details.append(acc.hidNodes.join(QStringLiteral(", ")));
            } else {
                details.append(QStringLiteral("%1..%2 (%3)")
                                   .arg(acc.hidNodes.first(), acc.hidNodes.last())
                                   .arg(acc.hidNodes.size()));
            }
        }
        for (const QString &il : acc.ifaceLabels) {
            if (il != QLatin1String("HID")) {
                details.append(il);
            }
        }
        dev.detailLabel = details.join(QStringLiteral(" · "));

        if (const KnownWiredPreset *preset = findKnownPreset(acc.vid, acc.pid)) {
            dev.displayName = QString::fromUtf8(preset->name);
            dev.suggestedIcon = preset->icon;
            dev.defaultHubUrl = QString::fromUtf8(preset->hubUrl);
        } else {
            if (!acc.product.isEmpty()) {
                if (!acc.manufacturer.isEmpty() &&
                    !acc.product.startsWith(acc.manufacturer, Qt::CaseInsensitive)) {
                    dev.displayName = acc.manufacturer + QLatin1Char(' ') + acc.product;
                } else {
                    dev.displayName = acc.product;
                }
            } else if (!acc.hidName.isEmpty()) {
                dev.displayName = acc.hidName;
            } else {
                const QString fromDb = lookupUsbIdsName(acc.vid, acc.pid);
                if (!fromDb.isEmpty()) {
                    dev.displayName = fromDb;
                } else if (!acc.manufacturer.isEmpty()) {
                    dev.displayName = QStringLiteral("%1 (%2)").arg(acc.manufacturer, acc.vidPid);
                } else {
                    dev.displayName = QStringLiteral("Пристрій %1").arg(acc.vidPid.toUpper());
                }
            }
            const QString combinedLower =
                (acc.manufacturer + QLatin1Char(' ') + acc.product + QLatin1Char(' ') +
                 acc.hidName + QLatin1Char(' ') + dev.displayName)
                    .toLower();
            dev.suggestedIcon = inferHardwareIcon(combinedLower,
                                                  acc.hasKeyboardProto,
                                                  acc.hasMouseProto,
                                                  acc.hasAudioClass,
                                                  acc.hasVideoClass);
        }

        out.append(dev);
    }

    // Sort HID devices first, then by display name / VID:PID for quick browsing
    std::sort(out.begin(), out.end(), [](const SystemHardwareDevice &a, const SystemHardwareDevice &b) {
        if (a.hasHid != b.hasHid) {
            return a.hasHid && !b.hasHid;
        }
        return a.vidPid < b.vidPid;
    });
    return out;
}

QList<DiscoveredDevice> UsbWiredProvider::discover() {
    QList<DiscoveredDevice> result;
    const QList<SystemHardwareDevice> all = enumerateAllUsbAndHid();

    for (const SystemHardwareDevice &hw : all) {
        if (!hw.hasUsb || !hw.hasHid) {
            continue;
        }
        uint16_t vid = 0;
        uint16_t pid = 0;
        if (!parseVidPid(hw.vidPid, vid, pid)) {
            continue;
        }
        if (isClaimedByProfile(vid, pid)) {
            continue;
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("usb:") + hw.vidPid;
        dev.defaultName = hw.displayName;
        dev.icon = hw.suggestedIcon;
        dev.provider = providerType();
        dev.sourceId = hw.vidPid;
        dev.connected = true;
        dev.isWiredOnly = true;
        dev.defaultHubUrl = hw.defaultHubUrl;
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

    const bool present = isUsbDevicePresent(vid, pid) || isHidDevicePresent(vid, pid);
    reading.state = present ? DeviceState::Active : DeviceState::Disconnected;
    return reading;
}

} // namespace bw
