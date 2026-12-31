#include "providers/WindowsPowerProvider.h"

#include "core/I18n.h"

#ifdef Q_OS_WIN

#include <QMap>
#include <QRegularExpression>
#include <QStringList>

#include <windows.h>
#include <objbase.h>
#include <setupapi.h>
#include <devpropdef.h>

#include <algorithm>
#include <optional>
#include <vector>

namespace bw {

namespace {

// Standard Windows PnP / Bluetooth DEVPROPKEY definitions (avoids INITGUID ordering hazards)
constexpr DEVPROPKEY kPkeyBluetoothBattery = {
    {0x104EA319, 0x6EE2, 0x4701, {0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5}}, 2};
constexpr DEVPROPKEY kPkeyDeviceContainerId = {
    {0x8C7ED206, 0x3F8A, 0x4827, {0xB3, 0xAB, 0xAE, 0x9E, 0x1F, 0xAE, 0xFC, 0x6C}}, 2};
constexpr DEVPROPKEY kPkeyDeviceIsConnected = {
    {0x83DA6326, 0x97A6, 0x4088, {0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29}}, 15};
constexpr DEVPROPKEY kPkeyDeviceFriendlyName = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};
constexpr DEVPROPKEY kPkeyDeviceDesc = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 2};
constexpr DEVPROPKEY kPkeyDeviceClass = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 9};

QString readDevPropString(HDEVINFO devInfo, SP_DEVINFO_DATA *devData, const DEVPROPKEY &key) {
    DEVPROPTYPE propType = 0;
    DWORD required = 0;
    SetupDiGetDevicePropertyW(devInfo, devData, &key, &propType, nullptr, 0, &required, 0);
    if (required < sizeof(wchar_t) || propType != DEVPROP_TYPE_STRING) {
        return {};
    }
    std::vector<BYTE> buf(required, 0);
    if (!SetupDiGetDevicePropertyW(devInfo, devData, &key, &propType, buf.data(), required, nullptr, 0)) {
        return {};
    }
    return QString::fromWCharArray(reinterpret_cast<const wchar_t *>(buf.data())).trimmed();
}

bool readDevPropByte(HDEVINFO devInfo, SP_DEVINFO_DATA *devData, const DEVPROPKEY &key, uint8_t &out) {
    DEVPROPTYPE propType = 0;
    BYTE val = 0;
    DWORD required = 0;
    if (!SetupDiGetDevicePropertyW(devInfo, devData, &key, &propType, &val, sizeof(val), &required, 0)) {
        return false;
    }
    if (propType != DEVPROP_TYPE_BYTE || required < 1) {
        return false;
    }
    out = static_cast<uint8_t>(val);
    return true;
}

std::optional<bool> readDevPropBool(HDEVINFO devInfo, SP_DEVINFO_DATA *devData, const DEVPROPKEY &key) {
    DEVPROPTYPE propType = 0;
    DEVPROP_BOOLEAN val = DEVPROP_FALSE;
    DWORD required = 0;
    if (!SetupDiGetDevicePropertyW(devInfo, devData, &key, &propType,
                                   reinterpret_cast<PBYTE>(&val), sizeof(val), &required, 0)) {
        return std::nullopt;
    }
    if (propType != DEVPROP_TYPE_BOOLEAN) {
        return std::nullopt;
    }
    return val != DEVPROP_FALSE;
}

QString readDevPropGuidString(HDEVINFO devInfo, SP_DEVINFO_DATA *devData, const DEVPROPKEY &key) {
    DEVPROPTYPE propType = 0;
    GUID g{};
    DWORD required = 0;
    if (!SetupDiGetDevicePropertyW(devInfo, devData, &key, &propType,
                                   reinterpret_cast<PBYTE>(&g), sizeof(g), &required, 0)) {
        return {};
    }
    if (propType != DEVPROP_TYPE_GUID) {
        return {};
    }
    wchar_t buf[64]{};
    if (StringFromGUID2(g, buf, 64) <= 0) {
        return {};
    }
    QString s = QString::fromWCharArray(buf).trimmed().toLower();
    s.remove(QLatin1Char('{'));
    s.remove(QLatin1Char('}'));
    return s;
}

QString cleanBluetoothDeviceName(QString name) {
    name = name.trimmed();
    static const QStringList kSuffixes = {
        QStringLiteral(" Hands-Free AG Audio"),
        QStringLiteral(" Hands-Free HF Audio"),
        QStringLiteral(" Hands-Free"),
        QStringLiteral(" Avrcp Transport"),
        QStringLiteral(" Stereo"),
        QStringLiteral(" Battery Service"),
        QStringLiteral(" LE"),
    };
    for (const QString &suffix : kSuffixes) {
        if (name.endsWith(suffix, Qt::CaseInsensitive) && name.size() > suffix.size() + 2) {
            name.chop(suffix.size());
            name = name.trimmed();
        }
    }
    return name;
}

IconType guessBluetoothIcon(const QString &name, const QString &devClass) {
    const QString lower = name.toLower();
    const QString cls = devClass.toLower();
    if (cls == QLatin1String("mouse") ||
        lower.contains(QLatin1String("mouse")) ||
        lower.contains(QLatin1String("mx master")) ||
        lower.contains(QLatin1String("mx anywhere")) ||
        lower.contains(QLatin1String("superlight")) ||
        lower.contains(QLatin1String("viper")) ||
        lower.contains(QLatin1String("deathadder")) ||
        lower.contains(QLatin1String("basilisk")) ||
        lower.contains(QLatin1String("orochi")) ||
        lower.contains(QLatin1String("dragonfly"))) {
        return IconType::Mouse;
    }
    if (cls == QLatin1String("keyboard") ||
        lower.contains(QLatin1String("keyboard")) ||
        lower.contains(QLatin1String("keychron")) ||
        lower.contains(QLatin1String("lemokey")) ||
        lower.contains(QLatin1String("mx keys")) ||
        lower.contains(QLatin1String("akko")) ||
        lower.contains(QLatin1String("monsgeek")) ||
        lower.contains(QLatin1String("lofree")) ||
        lower.contains(QLatin1String("aula")) ||
        lower.contains(QLatin1String("melgeek")) ||
        (lower.contains(QLatin1String("mchose")) &&
         (lower.contains(QLatin1String("x75")) || lower.contains(QLatin1String("g75")) ||
          lower.contains(QLatin1String("g87")) || lower.contains(QLatin1String("g98")) ||
          lower.contains(QLatin1String("gx87")) || lower.contains(QLatin1String("k87")) ||
          lower.contains(QLatin1String("k99")) || lower.contains(QLatin1String("kx75")) ||
          lower.contains(QLatin1String("z75")) || lower.contains(QLatin1String("ut98")) ||
          lower.contains(QLatin1String("mix")) || lower.contains(QLatin1String("ace")) ||
          lower.contains(QLatin1String("jet"))))) {
        return IconType::Keyboard;
    }
    if (lower.contains(QLatin1String("controller")) ||
        lower.contains(QLatin1String("gamepad")) ||
        lower.contains(QLatin1String("dualsense")) ||
        lower.contains(QLatin1String("dualshock")) ||
        lower.contains(QLatin1String("xbox")) ||
        lower.contains(QLatin1String("pro controller"))) {
        return IconType::Gamepad;
    }
    if (cls == QLatin1String("audioendpoint") ||
        cls == QLatin1String("media") ||
        lower.contains(QLatin1String("headphone")) ||
        lower.contains(QLatin1String("headset")) ||
        lower.contains(QLatin1String("airpods")) ||
        lower.contains(QLatin1String("buds")) ||
        lower.contains(QLatin1String("wh-1000")) ||
        lower.contains(QLatin1String("wf-1000")) ||
        lower.contains(QLatin1String("quietcomfort")) ||
        lower.contains(QLatin1String("bose")) ||
        lower.contains(QLatin1String("jbl")) ||
        lower.contains(QLatin1String("sennheiser")) ||
        lower.contains(QLatin1String("marshall")) ||
        lower.contains(QLatin1String("beats")) ||
        lower.contains(QLatin1String("moondrop")) ||
        lower.contains(QLatin1String("fiio")) ||
        lower.contains(QLatin1String("earbud")) ||
        lower.contains(QLatin1String("audio")) ||
        lower.contains(QLatin1String("hands-free"))) {
        return IconType::Headphones;
    }
    return IconType::Generic;
}

struct BtBatteryEntry {
    QString key; // container GUID or instance ID
    QString name;
    QString devClass;
    int percent = -1;
    bool connected = true;
};

QMap<QString, BtBatteryEntry> enumerateBluetoothBatteries() {
    QMap<QString, BtBatteryEntry> entries;
    static const wchar_t *kEnumerators[] = {L"BTHENUM", L"BTHLE", L"BTHLEDevice"};

    for (const wchar_t *enumerator : kEnumerators) {
        HDEVINFO devInfo = SetupDiGetClassDevsW(nullptr, enumerator, nullptr,
                                                DIGCF_ALLCLASSES | DIGCF_PRESENT);
        if (devInfo == INVALID_HANDLE_VALUE) {
            continue;
        }

        SP_DEVINFO_DATA devData{};
        devData.cbSize = sizeof(devData);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
            uint8_t level = 255;
            if (!readDevPropByte(devInfo, &devData, kPkeyBluetoothBattery, level) || level > 100) {
                continue;
            }

            QString key = readDevPropGuidString(devInfo, &devData, kPkeyDeviceContainerId);
            if (key.isEmpty()) {
                wchar_t instId[512]{};
                if (SetupDiGetDeviceInstanceIdW(devInfo, &devData, instId, 512, nullptr)) {
                    key = QString::fromWCharArray(instId).trimmed().toLower();
                }
            }
            if (key.isEmpty()) {
                continue;
            }

            const std::optional<bool> isConn = readDevPropBool(devInfo, &devData, kPkeyDeviceIsConnected);
            const bool connected = isConn.value_or(true);

            QString rawName = readDevPropString(devInfo, &devData, kPkeyDeviceFriendlyName);
            if (rawName.isEmpty()) {
                rawName = readDevPropString(devInfo, &devData, kPkeyDeviceDesc);
            }
            const QString cleanName = cleanBluetoothDeviceName(rawName);
            const QString devClass = readDevPropString(devInfo, &devData, kPkeyDeviceClass);

            auto it = entries.find(key);
            const QString defaultBtName = trText("Bluetooth Device", "Bluetooth-пристрій");
            if (it == entries.end()) {
                BtBatteryEntry e;
                e.key = key;
                e.name = cleanName.isEmpty() ? defaultBtName : cleanName;
                e.devClass = devClass;
                e.percent = static_cast<int>(level);
                e.connected = connected;
                entries.insert(key, e);
            } else {
                if (connected && !it->connected) {
                    it->connected = true;
                    it->percent = static_cast<int>(level);
                } else if (connected == it->connected) {
                    it->percent = static_cast<int>(level);
                }
                if (!cleanName.isEmpty() &&
                    (it->name == defaultBtName ||
                     cleanName.size() < it->name.size())) {
                    it->name = cleanName;
                }
                if (it->devClass.isEmpty() && !devClass.isEmpty()) {
                    it->devClass = devClass;
                }
            }
        }

        SetupDiDestroyDeviceInfoList(devInfo);
    }

    return entries;
}

std::optional<DeviceReading> pollSystemBattery() {
    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps)) {
        return std::nullopt;
    }
    if ((sps.BatteryFlag & 128) != 0 || sps.BatteryFlag == 255) {
        return std::nullopt;
    }
    DeviceReading r;
    r.state = ((sps.BatteryFlag & 8) != 0) ? DeviceState::Charging : DeviceState::Active;
    if (sps.BatteryLifePercent <= 100) {
        r.batteryPercent = std::clamp<int>(static_cast<int>(sps.BatteryLifePercent), 0, 100);
    }
    return r;
}

} // namespace

QList<DiscoveredDevice> WindowsPowerProvider::discover() {
    QList<DiscoveredDevice> result;

    // 1. Laptop / UPS system battery
    if (const auto sysBat = pollSystemBattery()) {
        DiscoveredDevice dev;
        dev.id = QStringLiteral("win_power:sys_battery");
        dev.defaultName = trText("Laptop Battery", "Акумулятор ноутбука");
        dev.icon = IconType::Laptop;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("sys:battery");
        dev.connected = true;
        dev.batteryPercent = sysBat->batteryPercent;
        result.append(dev);
    }

    // 2. Connected Bluetooth Classic (HFP) & BLE (GATT) devices with Windows battery reporting
    const QMap<QString, BtBatteryEntry> btDevices = enumerateBluetoothBatteries();
    for (auto it = btDevices.constBegin(); it != btDevices.constEnd(); ++it) {
        const BtBatteryEntry &entry = it.value();
        if (!entry.connected) {
            continue;
        }
        DiscoveredDevice dev;
        dev.id = QStringLiteral("win_power:bt:") + entry.key;
        dev.defaultName = entry.name;
        dev.icon = guessBluetoothIcon(entry.name, entry.devClass);
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("bt:") + entry.key;
        dev.connected = true;
        if (entry.percent >= 0 && entry.percent <= 100) {
            dev.batteryPercent = entry.percent;
        }
        result.append(dev);
    }

    return result;
}

std::optional<DeviceReading> WindowsPowerProvider::pollDevice(const QString &sourceId, bool) {
    if (sourceId == QLatin1String("sys:battery")) {
        if (auto r = pollSystemBattery()) {
            return r;
        }
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    if (sourceId.startsWith(QLatin1String("bt:"))) {
        const QString key = sourceId.mid(3).trimmed().toLower();
        const QMap<QString, BtBatteryEntry> btDevices = enumerateBluetoothBatteries();
        const auto it = btDevices.constFind(key);
        if (it == btDevices.constEnd() || !it->connected) {
            DeviceReading disc;
            disc.state = DeviceState::Disconnected;
            return disc;
        }
        DeviceReading r;
        r.state = DeviceState::Active;
        r.chargingStateKnown = false;
        if (it->percent >= 0 && it->percent <= 100) {
            r.batteryPercent = it->percent;
        }
        return r;
    }

    return std::nullopt;
}

} // namespace bw

#endif // Q_OS_WIN
