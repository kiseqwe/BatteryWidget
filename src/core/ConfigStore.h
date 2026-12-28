#pragma once

#include "core/DeviceTypes.h"

#include <QList>
#include <QString>

namespace bw {

struct AppConfig {
    int windowX = -1;
    int windowY = -1;
    QString screenName;
    bool minimalMode = false;
    AppearanceConfig appearance;
    QList<DeviceConfig> devices;
};

class ConfigStore {
public:
    explicit ConfigStore(QString configFilePath);

    bool exists() const;
    AppConfig load() const;
    bool saveAtomic(const AppConfig &config) const;

    static QString defaultConfigPath();
    static QString defaultStatePath();

private:
    QString m_configFilePath;
};

} // namespace bw
