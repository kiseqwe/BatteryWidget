#pragma once

#include "core/ChargingInferenceTracker.h"
#include "core/ConfigStore.h"
#include "core/DeviceTypes.h"
#include "core/DischargeCycleTracker.h"
#include "core/UserProfileStore.h"
#include "providers/IDeviceProvider.h"

#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <QSize>
#include <QThread>
#include <QTimer>
#include <memory>
#include <vector>

namespace bw {

class PollWorker;

class DeviceManager : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(QString traySummary READ traySummary NOTIFY traySummaryChanged)
    Q_PROPERTY(bool minimalMode READ minimalMode WRITE setMinimalMode NOTIFY minimalModeChanged)
    Q_PROPERTY(bool lockPosition READ lockPosition WRITE setLockPosition NOTIFY lockPositionChanged)
    Q_PROPERTY(QString trayIconMode READ trayIconMode NOTIFY trayIconConfigChanged)
    Q_PROPERTY(QString trayDeviceId READ trayDeviceId NOTIFY trayIconConfigChanged)
    Q_PROPERTY(bool autoSwitchProfiles READ autoSwitchProfiles WRITE setAutoSwitchProfiles NOTIFY autoSwitchProfilesChanged)
    Q_PROPERTY(QString activeProfileId READ activeProfileId NOTIFY activeProfileChanged)
    Q_PROPERTY(bool anyCharging READ anyCharging NOTIFY anyChargingChanged)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        NameRole,
        IconRole,
        StateRole,
        StateLabelRole,
        BatteryPercentRole,
        HasBatteryRole,
        VoltageTextRole,
        PollingTextRole,
        DpiTextRole,
        ActiveTimeCompactRole,
        ActiveTimeDetailedRole,
        CalendarTimeDetailedRole,
        CycleStartDateRole,
        CycleDeltaTextRole,
        IsChargingRole,
        IsSleepingRole,
        IsDisconnectedRole,
        HubUrlRole,
        HasHubUrlRole,
        HubHostRole,
        IsWiredOnlyRole,
        ProviderRole,
    };
    Q_ENUM(Roles)

    DeviceManager(std::shared_ptr<ConfigStore> configStore,
                  std::shared_ptr<DischargeCycleTracker> cycleTracker,
                  std::vector<std::shared_ptr<IDeviceProvider>> providers,
                  QObject *parent = nullptr);
    ~DeviceManager() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void initialize();
    void shutdown();

    QList<DiscoveredDevice> discoverAll();
    QList<SystemHardwareDevice> enumerateAllUsbAndHid() const;
    QSet<QString> trackedWirelessVidPids() const;
    Q_INVOKABLE void requestDiscovery();
    bool addDevice(const DeviceConfig &cfg);
    bool removeDevice(const QString &deviceId);
    bool updateDeviceMeta(const QString &deviceId,
                          const QString &displayName,
                          IconType icon,
                          const QString &hubUrl = QString(),
                          bool updateHubUrl = false);
    Q_INVOKABLE void resetDeviceCycle(const QString &deviceId);
    Q_INVOKABLE void triggerPollNow(bool forceSettings = false);
    Q_INVOKABLE bool openDeviceHub(const QString &deviceId);

    QList<DeviceConfig> trackedDevices() const;
    std::optional<DeviceConfig> findTrackedDevice(const QString &deviceId) const;
    AppConfig currentConfig() const;
    AppearanceConfig appearance() const;
    void setAppearance(const AppearanceConfig &appearance);
    void setLayoutMode(const QString &layoutMode);
    void setWidgetScale(double scale);
    bool lockPosition() const;
    Q_INVOKABLE void setLockPosition(bool locked);
    QString trayIconMode() const;
    QString trayDeviceId() const;
    void setTrayIconConfig(const QString &mode, const QString &deviceId = QString());
    bool autoSwitchProfiles() const;
    void setAutoSwitchProfiles(bool enabled);
    QString activeProfileId() const;
    void notifyProfilesChanged();
    bool minimalMode() const;
    Q_INVOKABLE void setMinimalMode(bool minimal);
    void applyUserProfile(const UserConfigProfile &profile, bool manual = true);
    bool anyCharging() const;
    QSize customWindowSize() const;
    bool hasCustomWindowSize() const;
    void saveWindowGeometry(int x, int y, const QString &screenName,
                            int customWidth = -1, int customHeight = -1);
    Q_INVOKABLE void resetCustomWindowSize();
    bool widgetVisible() const;
    Q_INVOKABLE void setWidgetVisible(bool visible);
    int liveWallpaperFpsLimit() const;
    void setLiveWallpaperFpsLimit(int fps);
    bool liveWallpaperPaused() const;
    Q_INVOKABLE void setLiveWallpaperPaused(bool paused);
    bool pauseLiveOnFullscreen() const;
    void setPauseLiveOnFullscreen(bool enabled);
    QString language() const;
    void setLanguage(const QString &code);
    QString screenName() const;
    Q_INVOKABLE void setScreenName(const QString &screenName);
    QString traySummary() const;

    // Convenience for Tooltip HTML / C++ callers
    QVariantMap deviceTooltipData(int row) const;

signals:
    void countChanged();
    void traySummaryChanged();
    void minimalModeChanged();
    void lockPositionChanged();
    void trayIconConfigChanged();
    void autoSwitchProfilesChanged();
    void activeProfileChanged();
    void profileAppliedManually(const QString &profileId);
    void profilesChanged();
    void appearanceChanged();
    void customWindowSizeChanged();
    void widgetVisibleChanged();
    void performanceSettingsChanged();
    void languageChanged();
    void screenNameChanged();
    void anyChargingChanged();
    void discoveryReady(const QList<bw::DiscoveredDevice> &devices);
    void hubLaunchFailed(const QString &message);

private slots:
    void onReadingArrived(const QString &deviceId, const bw::DeviceReading &reading);
    void onUPowerDeviceUpdated(const QString &sourceId, const bw::DeviceReading &reading);
    void onPeriodicSave();

private:
    struct TrackedItem {
        DeviceConfig config;
        DeviceState state = DeviceState::Disconnected;
    };

    int indexOfDeviceId(const QString &deviceId) const;
    void emitRowChanged(int row);
    void syncWorkerTargets();
    void persistConfig();
    void pollUPowerOnce(const DeviceConfig &cfg);

    std::shared_ptr<ConfigStore> m_configStore;
    std::shared_ptr<DischargeCycleTracker> m_cycleTracker;
    std::vector<std::shared_ptr<IDeviceProvider>> m_providers;

    AppConfig m_config;
    QList<TrackedItem> m_items;
    QSet<QString> m_knownWirelessVidPids;
    QHash<QString, ChargingInferenceTracker> m_chargingTrackers;

    QThread m_workerThread;
    PollWorker *m_worker = nullptr;
    QTimer m_saveTimer;
    bool m_initialized = false;
    bool m_shutDown = false;
    bool m_anyCharging = false;
};

} // namespace bw
