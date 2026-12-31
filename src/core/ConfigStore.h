#pragma once

#include "core/DeviceTypes.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace bw {

struct AppConfig {
    int windowX = -1;
    int windowY = -1;
    int windowWidth = 0;  // 0 = auto-size
    int windowHeight = 0; // 0 = auto-size
    bool widgetVisible = true;
    QString screenName;
    bool lockPosition = false;
    bool minimalMode = false;
    int liveWallpaperFpsLimit = 0; // 0 = Auto (monitor Hz, clamped 30..120), else 15|30|60|120
    bool liveWallpaperPaused = false;
    bool pauseLiveOnFullscreen = true;
    QString trayIconMode = QStringLiteral("default"); // "default" | "lowest" | "device"
    QString trayDeviceId;
    QString language = QStringLiteral("en"); // "en" | "uk"
    bool autoSwitchProfiles = false;
    QString activeProfileId;
    AppearanceConfig appearance;
    QList<DeviceConfig> devices;
};

class ConfigStore {
public:
    explicit ConfigStore(QString configFilePath);

    bool exists() const;
    AppConfig load() const;
    bool saveAtomic(const AppConfig &config) const;

    static AppearanceConfig parseAppearance(const QJsonObject &ap);
    static QJsonObject serializeAppearance(const AppearanceConfig &appearance);
    static QList<DeviceConfig> parseDevices(const QJsonArray &devArr);
    static QJsonArray serializeDevices(const QList<DeviceConfig> &devices);

    static QString defaultConfigPath();
    static QString defaultStatePath();

private:
    QString m_configFilePath;
};

} // namespace bw
