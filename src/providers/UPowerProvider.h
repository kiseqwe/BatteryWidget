#pragma once

#include "providers/IDeviceProvider.h"

#include <QDBusContext>
#include <QDBusObjectPath>
#include <QObject>
#include <QSet>
#include <QVariantMap>

namespace bw {

class UPowerProvider : public QObject, protected QDBusContext, public IDeviceProvider {
    Q_OBJECT
public:
    explicit UPowerProvider(QObject *parent = nullptr);
    ~UPowerProvider() override = default;

    QString providerType() const override { return QStringLiteral("upower"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

    void startWatching();

signals:
    void deviceUpdated(const QString &sourceId, const bw::DeviceReading &reading);
    void devicesChanged();

private slots:
    void onDeviceAdded(const QDBusObjectPath &path);
    void onDeviceRemoved(const QDBusObjectPath &path);
    void onPropertiesChanged(const QString &interfaceName,
                             const QVariantMap &changedProperties,
                             const QStringList &invalidatedProperties);

private:
    void subscribeDevice(const QString &objectPath);
    QVariantMap readDeviceProperties(const QString &objectPath) const;
    static IconType mapUPowerType(uint32_t upowerType);
    static std::optional<DeviceReading> parseUPowerProperties(const QVariantMap &props);

    QSet<QString> m_watchedPaths;
    bool m_watching = false;
};

} // namespace bw
