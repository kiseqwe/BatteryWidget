#include "providers/UPowerProvider.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <algorithm>
#include <cmath>

namespace bw {

namespace {

constexpr auto kUPowerService = "org.freedesktop.UPower";
constexpr auto kUPowerPath = "/org/freedesktop/UPower";
constexpr auto kUPowerIface = "org.freedesktop.UPower";
constexpr auto kUPowerDeviceIface = "org.freedesktop.UPower.Device";
constexpr auto kDbusPropsIface = "org.freedesktop.DBus.Properties";

} // namespace

UPowerProvider::UPowerProvider(QObject *parent) : QObject(parent) {}

IconType UPowerProvider::mapUPowerType(uint32_t upowerType) {
    // UPower.Device Type enum:
    // 0 Unknown, 1 LinePower, 2 Battery (Laptop), 3 UPS, 4 Monitor, 5 Mouse, 6 Keyboard,
    // 7 PDA, 8 Phone, 9 MediaPlayer, 10 Tablet, 11 Computer, 12 GamingInput,
    // 16 Headset, 17 Speakers, 18 Headphones, 19 Video, 20 OtherAudio, 26 Earbuds
    switch (upowerType) {
    case 2:  return IconType::Laptop;
    case 5:  return IconType::Mouse;
    case 6:  return IconType::Keyboard;
    case 12: return IconType::Gamepad;
    case 16:
    case 17:
    case 18:
    case 19:
    case 20:
    case 26: return IconType::Headphones;
    default: return IconType::Generic;
    }
}

QVariantMap UPowerProvider::readDeviceProperties(const QString &objectPath) const {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return {};
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QLatin1String(kUPowerService), objectPath,
        QLatin1String(kDbusPropsIface), QStringLiteral("GetAll"));
    call << QLatin1String(kUPowerDeviceIface);
    QDBusReply<QVariantMap> reply = bus.call(call, QDBus::Block, 1500);
    if (!reply.isValid()) {
        return {};
    }
    return reply.value();
}

std::optional<DeviceReading> UPowerProvider::parseUPowerProperties(const QVariantMap &props) {
    if (props.isEmpty()) {
        return std::nullopt;
    }
    const uint32_t type = props.value(QStringLiteral("Type")).toUInt();
    if (type == 0 || type == 1) { // Unknown/DisplayDevice or LinePower
        return std::nullopt;
    }
    if (!props.value(QStringLiteral("IsPresent"), false).toBool()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    DeviceReading reading;
    // UPower State: 0=Unknown, 1=Charging, 2=Discharging, 3=Empty, 4=FullyCharged, 5=PendingCharge, 6=PendingDischarge
    const uint32_t state = props.value(QStringLiteral("State")).toUInt();
    const bool explicitCharging = (state == 1 || state == 5);
    reading.state = explicitCharging ? DeviceState::Charging : DeviceState::Active;
    // Bluetooth peripherals (Type >= 5: mouse, keyboard, headset, gamepad, etc.) frequently
    // omit charging state in GATT Battery Service (reporting Unknown/Discharging while plugged in).
    const bool isPeripheral = (type >= 5);
    reading.chargingStateKnown = explicitCharging || !isPeripheral;

    if (props.contains(QStringLiteral("Percentage"))) {
        const double pct = props.value(QStringLiteral("Percentage")).toDouble();
        reading.batteryPercent = std::clamp<int>(static_cast<int>(std::lround(pct)), 0, 100);
    }
    if (props.contains(QStringLiteral("Voltage"))) {
        const double volts = props.value(QStringLiteral("Voltage")).toDouble();
        if (volts > 0.1) {
            reading.voltageMv = static_cast<int>(std::lround(volts * 1000.0));
        }
    }
    return reading;
}

QList<DiscoveredDevice> UPowerProvider::discover() {
    QList<DiscoveredDevice> result;
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return result;
    }

    QDBusInterface upower(QLatin1String(kUPowerService), QLatin1String(kUPowerPath),
                          QLatin1String(kUPowerIface), bus);
    if (!upower.isValid()) {
        return result;
    }

    QDBusReply<QList<QDBusObjectPath>> reply = upower.call(QStringLiteral("EnumerateDevices"));
    if (!reply.isValid()) {
        return result;
    }

    for (const QDBusObjectPath &objPath : reply.value()) {
        const QString path = objPath.path();
        if (path.endsWith(QLatin1String("DisplayDevice"))) {
            continue;
        }
        const QVariantMap props = readDeviceProperties(path);
        const uint32_t type = props.value(QStringLiteral("Type")).toUInt();
        const bool present = props.value(QStringLiteral("IsPresent"), false).toBool();
        if (type == 0 || type == 1 || !present) {
            continue;
        }

        const QString model = props.value(QStringLiteral("Model")).toString().trimmed();
        const QString vendor = props.value(QStringLiteral("Vendor")).toString().trimmed();
        QString name = model;
        if (name.isEmpty()) {
            name = vendor.isEmpty() ? path.section(QLatin1Char('/'), -1) : vendor;
        } else if (!vendor.isEmpty() && !name.startsWith(vendor, Qt::CaseInsensitive)) {
            name = vendor + QLatin1Char(' ') + name;
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("upower:") + path.section(QLatin1Char('/'), -1);
        dev.defaultName = name;
        dev.icon = mapUPowerType(type);
        dev.provider = providerType();
        dev.sourceId = path;
        dev.connected = true;
        if (auto r = parseUPowerProperties(props)) {
            dev.batteryPercent = r->batteryPercent;
        }
        result.append(dev);
    }
    return result;
}

std::optional<DeviceReading> UPowerProvider::pollDevice(const QString &sourceId, bool) {
    const QVariantMap props = readDeviceProperties(sourceId);
    if (props.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }
    return parseUPowerProperties(props);
}

void UPowerProvider::startWatching() {
    if (m_watching) {
        return;
    }
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return;
    }
    m_watching = true;
    bus.connect(QLatin1String(kUPowerService), QLatin1String(kUPowerPath),
                QLatin1String(kUPowerIface), QStringLiteral("DeviceAdded"),
                this, SLOT(onDeviceAdded(QDBusObjectPath)));
    bus.connect(QLatin1String(kUPowerService), QLatin1String(kUPowerPath),
                QLatin1String(kUPowerIface), QStringLiteral("DeviceRemoved"),
                this, SLOT(onDeviceRemoved(QDBusObjectPath)));

    for (const DiscoveredDevice &d : discover()) {
        subscribeDevice(d.sourceId);
    }
}

void UPowerProvider::subscribeDevice(const QString &objectPath) {
    if (m_watchedPaths.contains(objectPath)) {
        return;
    }
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return;
    }
    bus.connect(QLatin1String(kUPowerService), objectPath,
                QLatin1String(kDbusPropsIface), QStringLiteral("PropertiesChanged"),
                this, SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));
    m_watchedPaths.insert(objectPath);
}

void UPowerProvider::onDeviceAdded(const QDBusObjectPath &path) {
    const QString objPath = path.path();
    if (objPath.endsWith(QLatin1String("DisplayDevice"))) {
        return;
    }
    const QVariantMap props = readDeviceProperties(objPath);
    const uint32_t type = props.value(QStringLiteral("Type")).toUInt();
    const bool present = props.value(QStringLiteral("IsPresent"), false).toBool();
    if (type == 0 || type == 1 || !present) {
        return;
    }
    subscribeDevice(objPath);
    if (auto reading = parseUPowerProperties(props)) {
        emit deviceUpdated(objPath, *reading);
    }
    emit devicesChanged();
}

void UPowerProvider::onDeviceRemoved(const QDBusObjectPath &path) {
    m_watchedPaths.remove(path.path());
    DeviceReading disc;
    disc.state = DeviceState::Disconnected;
    emit deviceUpdated(path.path(), disc);
    emit devicesChanged();
}

void UPowerProvider::onPropertiesChanged(const QString &interfaceName,
                                         const QVariantMap &,
                                         const QStringList &) {
    if (interfaceName != QLatin1String(kUPowerDeviceIface)) {
        return;
    }
    if (calledFromDBus()) {
        const QString senderPath = message().path();
        if (!senderPath.isEmpty()) {
            if (auto reading = pollDevice(senderPath, false)) {
                emit deviceUpdated(senderPath, *reading);
            }
            return;
        }
    }
    for (const QString &path : std::as_const(m_watchedPaths)) {
        if (auto reading = pollDevice(path, false)) {
            emit deviceUpdated(path, *reading);
        }
    }
}

} // namespace bw
