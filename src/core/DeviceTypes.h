#pragma once

#include <QByteArray>
#include <QDateTime>
#include "core/I18n.h"

#include <QList>
#include <QMap>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <optional>

namespace bw {

enum class DeviceState {
    Active,
    Sleeping,
    Charging,
    Disconnected,
};

enum class IconType {
    Mouse,
    Headphones,
    Keyboard,
    Microphone,
    Webcam,
    Gamepad,
    Laptop,
    Generic,
};

enum class HidTransportMode {
    OutputInput,
    Feature,
};

enum class ChecksumKind {
    None,
    Compx55,
    Xor,
};

inline QString iconTypeToString(IconType type) {
    switch (type) {
    case IconType::Mouse:      return QStringLiteral("mouse");
    case IconType::Headphones: return QStringLiteral("headphones");
    case IconType::Keyboard:   return QStringLiteral("keyboard");
    case IconType::Microphone: return QStringLiteral("microphone");
    case IconType::Webcam:     return QStringLiteral("webcam");
    case IconType::Gamepad:    return QStringLiteral("gamepad");
    case IconType::Laptop:     return QStringLiteral("laptop");
    case IconType::Generic:    return QStringLiteral("generic");
    }
    return QStringLiteral("generic");
}

inline IconType iconTypeFromString(const QString &str) {
    const QString lower = str.trimmed().toLower();
    if (lower == QLatin1String("mouse"))      return IconType::Mouse;
    if (lower == QLatin1String("headphones")) return IconType::Headphones;
    if (lower == QLatin1String("keyboard"))   return IconType::Keyboard;
    if (lower == QLatin1String("microphone") || lower == QLatin1String("mic"))
        return IconType::Microphone;
    if (lower == QLatin1String("webcam") || lower == QLatin1String("camera"))
        return IconType::Webcam;
    if (lower == QLatin1String("gamepad"))    return IconType::Gamepad;
    if (lower == QLatin1String("laptop"))     return IconType::Laptop;
    return IconType::Generic;
}

inline bool isWiredOnlyProvider(const QString &provider) {
    return provider == QLatin1String("usb_wired");
}

inline QString formatVidPidLower(uint16_t vid, uint16_t pid) {
    return QStringLiteral("%1:%2")
        .arg(vid, 4, 16, QLatin1Char('0'))
        .arg(pid, 4, 16, QLatin1Char('0'))
        .toLower();
}

inline QString deviceStateToLabel(DeviceState state, bool wiredOnly = false) {
    if (wiredOnly) {
        return (state == DeviceState::Disconnected)
                   ? trText("Disconnected", "Відключено")
                   : trText("Connected", "Підключено");
    }
    switch (state) {
    case DeviceState::Active:       return trText("Active", "Активна");
    case DeviceState::Sleeping:     return trText("Sleeping", "Спить");
    case DeviceState::Charging:     return trText("Charging", "Заряджається");
    case DeviceState::Disconnected: return trText("Disconnected", "Відключено");
    }
    return trText("Disconnected", "Відключено");
}

struct DeviceReading {
    DeviceState state = DeviceState::Disconnected;
    std::optional<int> batteryPercent;
    std::optional<int> voltageMv;
    std::optional<int> pollingRateHz;
    std::optional<int> activeDpiX;
    std::optional<int> activeDpiY;
    QList<int> dpiStages;
    bool chargingStateKnown = true;
};

struct HidMatchRule {
    uint16_t vendorId = 0;
    QList<uint16_t> productIds;
    uint8_t reportId = 0;
    std::optional<uint16_t> usagePage;
    bool wired = false;
    bool skipOnlineCheck = false;
};

struct DeviceProfile {
    QString id;
    QString name;
    IconType icon = IconType::Generic;
    QString protocol; // "compx_17b" or "hid_template"
    QList<HidMatchRule> match;
    QStringList capabilities;
    QString hubUrl;
    int pollBatterySec = 5;
    int pollSettingsSec = 15;

    // hid_template specific fields
    HidTransportMode transport = HidTransportMode::OutputInput;
    QByteArray requestBytes;
    ChecksumKind checksum = ChecksumKind::None;
    int responseMinLen = 0;
    QMap<int, uint8_t> responseMatchBytes;
    std::optional<int> onlineOffset;
    std::optional<uint8_t> onlineValue;
    int batteryOffset = -1;
    std::optional<int> chargingOffset;
    uint8_t chargingMask = 0xFF;
    std::optional<int> voltageBeOffset;
    std::optional<int> voltageLeOffset;
};

struct DeviceConfig {
    QString id;
    QString provider;
    QString sourceId;
    QString displayName;
    IconType icon = IconType::Generic;
    QString hubUrl;
};

struct AppearanceConfig {
    QString themeMode = QStringLiteral("system");       // "system" | "wallpaper" | "dark" | "light"
    QString glassStyle = QStringLiteral("liquid");      // "liquid" | "classic"
    double refraction = 0.65;                           // 0.0 .. 1.0 (optical bevel refraction & dispersion)
    QString borderStyle = QStringLiteral("subtle");     // "off" | "subtle" | "vivid"
    QString gradientSource = QStringLiteral("preset");  // "system" | "wallpaper" | "preset" | "custom"
    QString gradientPreset = QStringLiteral("emerald"); // "emerald" | "graphite" | "cyan" | "indigo" | "amber" | "rose" | "aurora"
    QString customColor1 = QStringLiteral("#62b87e");
    QString customColor2 = QStringLiteral("#38bdf8");
    double glassOpacity = 0.60;                         // 0.15 .. 0.90
    QString layoutMode = QStringLiteral("horizontal");  // "horizontal" | "vertical" | "grid"
    double widgetScale = 1.0;                           // 0.80 .. 1.40

    bool operator==(const AppearanceConfig &other) const = default;
};

struct DiscoveredDevice {
    QString id;
    QString defaultName;
    IconType icon = IconType::Generic;
    QString provider;
    QString sourceId;
    std::optional<int> batteryPercent;
    bool connected = false;
    bool permissionDenied = false;
    QString permissionHint;
    QString defaultHubUrl;
    bool isWiredOnly = false;
    QStringList claimedVidPids;
};

struct SystemHardwareDevice {
    QString vidPid;
    QString displayName;
    QString busLabel;
    QString detailLabel;
    IconType suggestedIcon = IconType::Generic;
    QString defaultHubUrl;
    bool hasUsb = false;
    bool hasHid = false;
    bool isBluetoothHid = false;
};

struct CycleSnapshot {
    QDateTime cycleStartedAt;
    int cycleStartLevel = -1;
    int minLevelInCycle = 100;
    uint64_t activeSeconds = 0;
    std::optional<int> lastKnownLevel;
    std::optional<int> lastKnownVoltageMv;
    std::optional<int> lastKnownPollingHz;
    std::optional<int> lastKnownDpiX;
    std::optional<int> lastKnownDpiY;
    QDateTime lastSeenAt;
};

} // namespace bw

Q_DECLARE_METATYPE(bw::DeviceReading)
Q_DECLARE_METATYPE(bw::DiscoveredDevice)
Q_DECLARE_METATYPE(QList<bw::DiscoveredDevice>)
