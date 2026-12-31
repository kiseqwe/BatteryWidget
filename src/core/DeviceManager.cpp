#include "core/DeviceManager.h"

#include "core/DiscoveryCatalog.h"
#include "core/I18n.h"

#include "core/WebHubLauncher.h"
#ifndef Q_OS_WIN
#include "providers/UPowerProvider.h"
#endif
#include "providers/UsbWiredProvider.h"

#include <QLocale>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <algorithm>
#include <atomic>

namespace bw {

namespace {

QString formatPollingHz(int hz) {
    if (hz >= 1000 && (hz % 1000) == 0) {
        return QStringLiteral("%1K Hz").arg(hz / 1000);
    }
    return QStringLiteral("%1 Hz").arg(hz);
}

QString formatDpi(int x, int y) {
    if (x == y || y <= 0) {
        return QStringLiteral("%1 DPI").arg(x);
    }
    return QStringLiteral("%1×%2 DPI").arg(x).arg(y);
}

QString formatVoltage(int mv) {
    return trText("%1 V", "%1 В").arg(QString::number(mv / 1000.0, 'f', 2));
}

QString formatLocalizedDate(const QDateTime &utc) {
    if (!utc.isValid()) {
        return {};
    }
    static const char *kMonthsEn[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    static const char *kMonthsUk[12] = {
        "січ", "лют", "бер", "кві", "тра", "чер",
        "лип", "сер", "вер", "жов", "лис", "гру"
    };
    const QDateTime local = utc.toLocalTime();
    const int m = local.date().month();
    const char *const *months = I18n::instance().isUkrainian() ? kMonthsUk : kMonthsEn;
    const QString monthStr = (m >= 1 && m <= 12) ? QString::fromUtf8(months[m - 1]) : QString();
    return QStringLiteral("%1 %2, %3")
        .arg(local.date().day())
        .arg(monthStr)
        .arg(local.time().toString(QStringLiteral("HH:mm")));
}

} // namespace

class PollWorker : public QObject {
    Q_OBJECT
public:
    explicit PollWorker(std::vector<std::shared_ptr<IDeviceProvider>> providers)
        : m_providers(std::move(providers)) {}

    void requestStop() { m_stopRequested.store(true, std::memory_order_relaxed); }

public slots:
    void start() {
        m_timer = new QTimer(this);
        m_timer->setInterval(5000);
        connect(m_timer, &QTimer::timeout, this, [this]() { pollAll(false); });
        m_timer->start();
        pollAll(true);
    }

    void stop() {
        requestStop();
        if (m_timer) {
            m_timer->stop();
        }
    }

    void setTargets(const QList<DeviceConfig> &targets) {
        QMutexLocker lock(&m_mu);
        m_targets = targets;
    }

    void pollAll(bool forceSettings) {
        if (m_stopRequested.load(std::memory_order_relaxed)) {
            return;
        }
        QList<DeviceConfig> snapshot;
        {
            QMutexLocker lock(&m_mu);
            snapshot = m_targets;
        }
        for (const DeviceConfig &cfg : snapshot) {
            if (m_stopRequested.load(std::memory_order_relaxed)) {
                return;
            }
            // UPower is event-driven via D-Bus signals (spec §4.1); do not poll it every 5s
            if (cfg.provider == QLatin1String("upower")) {
                continue;
            }
            for (const auto &prov : m_providers) {
                if (prov->providerType() == cfg.provider) {
                    if (auto reading = prov->pollDevice(cfg.sourceId, forceSettings)) {
                        emit readingReady(cfg.id, *reading);
                    }
                    break;
                }
            }
        }
    }

    void discoverAllAsync() {
        QList<DiscoveredDevice> out;
        for (const auto &prov : m_providers) {
            if (m_stopRequested.load(std::memory_order_relaxed)) {
                return;
            }
            out.append(prov->discover());
        }
        emit discoveryFinished(out);
    }

signals:
    void readingReady(const QString &deviceId, const bw::DeviceReading &reading);
    void discoveryFinished(const QList<bw::DiscoveredDevice> &devices);

private:
    std::vector<std::shared_ptr<IDeviceProvider>> m_providers;
    QMutex m_mu;
    QList<DeviceConfig> m_targets;
    QTimer *m_timer = nullptr;
    std::atomic<bool> m_stopRequested{false};
};

DeviceManager::DeviceManager(std::shared_ptr<ConfigStore> configStore,
                             std::shared_ptr<DischargeCycleTracker> cycleTracker,
                             std::vector<std::shared_ptr<IDeviceProvider>> providers,
                             QObject *parent)
    : QAbstractListModel(parent),
      m_configStore(std::move(configStore)),
      m_cycleTracker(std::move(cycleTracker)),
      m_providers(std::move(providers)) {
    qRegisterMetaType<bw::DeviceReading>("bw::DeviceReading");
    qRegisterMetaType<bw::DiscoveredDevice>("bw::DiscoveredDevice");
    qRegisterMetaType<QList<bw::DiscoveredDevice>>("QList<bw::DiscoveredDevice>");
}

DeviceManager::~DeviceManager() {
    shutdown();
}

int DeviceManager::rowCount(const QModelIndex &parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(m_items.size());
}

QHash<int, QByteArray> DeviceManager::roleNames() const {
    return {
        {IdRole, "deviceId"},
        {NameRole, "name"},
        {IconRole, "icon"},
        {StateRole, "state"},
        {StateLabelRole, "stateLabel"},
        {BatteryPercentRole, "batteryPercent"},
        {HasBatteryRole, "hasBattery"},
        {VoltageTextRole, "voltageText"},
        {PollingTextRole, "pollingText"},
        {DpiTextRole, "dpiText"},
        {ActiveTimeCompactRole, "activeTimeCompact"},
        {ActiveTimeDetailedRole, "activeTimeDetailed"},
        {CalendarTimeDetailedRole, "calendarTimeDetailed"},
        {CycleStartDateRole, "cycleStartDate"},
        {CycleDeltaTextRole, "cycleDeltaText"},
        {IsChargingRole, "isCharging"},
        {IsSleepingRole, "isSleeping"},
        {IsDisconnectedRole, "isDisconnected"},
        {HubUrlRole, "hubUrl"},
        {HasHubUrlRole, "hasHubUrl"},
        {HubHostRole, "hubHost"},
        {IsWiredOnlyRole, "isWiredOnly"},
        {ProviderRole, "provider"},
    };
}

QVariant DeviceManager::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size()) {
        return {};
    }
    const TrackedItem &item = m_items[index.row()];
    const bool wiredOnly = isWiredOnlyProvider(item.config.provider);
    const auto snap = (!wiredOnly && m_cycleTracker)
                          ? m_cycleTracker->snapshot(item.config.id)
                          : std::nullopt;
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();

    switch (role) {
    case IdRole:
        return item.config.id;
    case NameRole:
        return item.config.displayName;
    case IconRole:
        return iconTypeToString(item.config.icon);
    case StateRole:
        return static_cast<int>(item.state);
    case StateLabelRole:
        return deviceStateToLabel(item.state, wiredOnly);
    case BatteryPercentRole:
        return (snap && snap->lastKnownLevel.has_value()) ? *snap->lastKnownLevel : 0;
    case HasBatteryRole:
        return !wiredOnly && snap.has_value() && snap->lastKnownLevel.has_value();
    case VoltageTextRole:
        return (snap && snap->lastKnownVoltageMv.has_value() && *snap->lastKnownVoltageMv > 0)
                   ? formatVoltage(*snap->lastKnownVoltageMv)
                   : QString();
    case PollingTextRole:
        return (snap && snap->lastKnownPollingHz.has_value() && *snap->lastKnownPollingHz > 0)
                   ? formatPollingHz(*snap->lastKnownPollingHz)
                   : QString();
    case DpiTextRole:
        if (snap && snap->lastKnownDpiX.has_value() && *snap->lastKnownDpiX > 0) {
            return formatDpi(*snap->lastKnownDpiX, snap->lastKnownDpiY.value_or(*snap->lastKnownDpiX));
        }
        return QString();
    case ActiveTimeCompactRole:
        return snap ? DischargeCycleTracker::formatCompactDuration(snap->activeSeconds)
                    : DischargeCycleTracker::formatCompactDuration(0);
    case ActiveTimeDetailedRole:
        return snap ? DischargeCycleTracker::formatDetailedDuration(snap->activeSeconds)
                    : DischargeCycleTracker::formatDetailedDuration(0);
    case CalendarTimeDetailedRole:
        if (snap && snap->cycleStartedAt.isValid()) {
            const qint64 secs = std::max<qint64>(0, snap->cycleStartedAt.secsTo(nowUtc));
            return DischargeCycleTracker::formatDetailedDuration(static_cast<uint64_t>(secs));
        }
        return DischargeCycleTracker::formatDetailedDuration(0);
    case CycleStartDateRole:
        return (snap && snap->cycleStartedAt.isValid()) ? formatLocalizedDate(snap->cycleStartedAt) : QString();
    case CycleDeltaTextRole:
        if (snap && snap->cycleStartLevel >= 0 && snap->lastKnownLevel.has_value()) {
            const int diff = *snap->lastKnownLevel - snap->cycleStartLevel;
            if (diff < 0) {
                return QStringLiteral("−%1%").arg(-diff);
            }
            if (diff > 0) {
                return QStringLiteral("+%1%").arg(diff);
            }
            return QStringLiteral("0%");
        }
        return QString();
    case IsChargingRole:
        return !wiredOnly && item.state == DeviceState::Charging;
    case IsSleepingRole:
        return !wiredOnly && item.state == DeviceState::Sleeping;
    case IsDisconnectedRole:
        return item.state == DeviceState::Disconnected;
    case HubUrlRole:
        return item.config.hubUrl;
    case HasHubUrlRole:
        return !item.config.hubUrl.isEmpty();
    case HubHostRole:
        return WebHubLauncher::shortHostLabel(item.config.hubUrl);
    case IsWiredOnlyRole:
        return wiredOnly;
    case ProviderRole:
        return item.config.provider;
    default:
        return {};
    }
}

void DeviceManager::initialize() {
    if (m_initialized) {
        return;
    }
    m_initialized = true;
    m_shutDown = false;

    if (m_cycleTracker) {
        m_cycleTracker->load();
    }

    const bool hadConfig = m_configStore && m_configStore->exists();
    if (hadConfig) {
        m_config = m_configStore->load();
    } else {
        // First run: auto-discover and add connected wireless HID battery devices
        auto isAutoAddProvider = [](const QString &type) {
            return type == QLatin1String("compx_17b") ||
                   type == QLatin1String("logitech_hidpp") ||
                   type == QLatin1String("razer_hid") ||
                   type == QLatin1String("hyperx_hid") ||
                   type == QLatin1String("steelseries_hid") ||
                   type == QLatin1String("corsair_hid") ||
                   type == QLatin1String("asus_rog_hid") ||
                   type == QLatin1String("glorious_egg_hid") ||
                   type == QLatin1String("sony_hid") ||
                   type == QLatin1String("aurora_hid") ||
                   type == QLatin1String("keychron_hid") ||
                   type == QLatin1String("rongyuan_hid") ||
                   type == QLatin1String("mchose_hid");
        };
        for (const auto &prov : m_providers) {
            if (isAutoAddProvider(prov->providerType())) {
                for (const DiscoveredDevice &d : prov->discover()) {
                    if (d.permissionDenied) {
                        continue;
                    }
                    m_config.devices.append({
                        d.id,
                        d.provider,
                        d.sourceId,
                        d.defaultName,
                        d.icon,
                        WebHubLauncher::normalizeHubUrl(d.defaultHubUrl),
                    });
                }
            }
        }
        if (m_configStore) {
            m_configStore->saveAtomic(m_config);
        }
    }

    beginResetModel();
    m_items.clear();
    for (const DeviceConfig &dc : m_config.devices) {
        m_items.append({dc, DeviceState::Disconnected});
    }
    endResetModel();
    I18n::instance().setLanguageCode(m_config.language);
    emit countChanged();
    emit traySummaryChanged();
    emit minimalModeChanged();
    if (m_anyCharging) {
        m_anyCharging = false;
        emit anyChargingChanged();
    }

#ifndef Q_OS_WIN
    // Wire event-driven UPower signals if present and do one-shot initial read for tracked UPower devices
    for (const auto &prov : m_providers) {
        if (auto *up = dynamic_cast<UPowerProvider *>(prov.get())) {
            connect(up, &UPowerProvider::deviceUpdated,
                    this, &DeviceManager::onUPowerDeviceUpdated, Qt::QueuedConnection);
            up->startWatching();
        }
    }
    for (const DeviceConfig &dc : m_config.devices) {
        if (dc.provider == QLatin1String("upower")) {
            pollUPowerOnce(dc);
        }
    }
#endif

    // Start background worker thread for HID polling and async discovery
    m_worker = new PollWorker(m_providers);
    m_worker->moveToThread(&m_workerThread);
    connect(&m_workerThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &PollWorker::readingReady,
            this, &DeviceManager::onReadingArrived, Qt::QueuedConnection);
    connect(m_worker, &PollWorker::discoveryFinished,
            this, [this](const QList<bw::DiscoveredDevice> &devices) {
                for (const DiscoveredDevice &d : devices) {
                    if (!d.isWiredOnly && !isWiredOnlyProvider(d.provider)) {
                        for (const QString &vp : d.claimedVidPids) {
                            const QString lower = vp.trimmed().toLower();
                            if (!lower.isEmpty()) {
                                m_knownWirelessVidPids.insert(lower);
                            }
                        }
                    }
                }
                emit discoveryReady(devices);
            }, Qt::QueuedConnection);
    syncWorkerTargets();
    m_workerThread.start();
    QMetaObject::invokeMethod(m_worker, "start", Qt::QueuedConnection);

    // Periodic atomic state persistence (every 60s)
    m_saveTimer.setInterval(60000);
    connect(&m_saveTimer, &QTimer::timeout, this, &DeviceManager::onPeriodicSave);
    m_saveTimer.start();
}

void DeviceManager::shutdown() {
    if (m_shutDown) {
        return;
    }
    m_shutDown = true;
    m_saveTimer.stop();

    if (m_workerThread.isRunning()) {
        if (m_worker) {
            m_worker->requestStop();
            QMetaObject::invokeMethod(m_worker, "stop", Qt::QueuedConnection);
        }
        m_workerThread.quit();
        m_workerThread.wait();
        m_worker = nullptr;
    }

    if (m_cycleTracker) {
        m_cycleTracker->saveAtomic();
    }
    persistConfig();
}

QList<DiscoveredDevice> DeviceManager::discoverAll() {
    QList<DiscoveredDevice> out;
    for (const auto &prov : m_providers) {
        const QList<DiscoveredDevice> part = prov->discover();
        for (const DiscoveredDevice &d : part) {
            if (!d.isWiredOnly && !isWiredOnlyProvider(d.provider)) {
                for (const QString &vp : d.claimedVidPids) {
                    const QString lower = vp.trimmed().toLower();
                    if (!lower.isEmpty()) {
                        m_knownWirelessVidPids.insert(lower);
                    }
                }
            }
        }
        out.append(part);
    }
    return out;
}

QSet<QString> DeviceManager::trackedWirelessVidPids() const {
    QSet<QString> out = m_knownWirelessVidPids;
    for (const DeviceConfig &dc : m_config.devices) {
        if (!isWiredOnlyProvider(dc.provider)) {
            const QString vp = DiscoveryCatalog::extractVidPidFromSourceId(dc.provider, dc.sourceId);
            if (!vp.isEmpty()) {
                out.insert(vp);
            }
        }
    }
    return out;
}

QList<SystemHardwareDevice> DeviceManager::enumerateAllUsbAndHid() const {
    for (const auto &prov : m_providers) {
        if (const auto *usbProv = dynamic_cast<const UsbWiredProvider *>(prov.get())) {
            return usbProv->enumerateAllUsbAndHid();
        }
    }
    return {};
}

void DeviceManager::requestDiscovery() {
    if (m_worker && m_workerThread.isRunning()) {
        QMetaObject::invokeMethod(m_worker, "discoverAllAsync", Qt::QueuedConnection);
    } else {
        emit discoveryReady(discoverAll());
    }
}

bool DeviceManager::addDevice(const DeviceConfig &cfg) {
    if (cfg.id.isEmpty() || cfg.provider.isEmpty() || cfg.sourceId.isEmpty()) {
        return false;
    }
    if (indexOfDeviceId(cfg.id) >= 0) {
        return false;
    }
    DeviceConfig cleanCfg = cfg;
    cleanCfg.displayName = cleanCfg.displayName.trimmed().isEmpty() ? cleanCfg.id : cleanCfg.displayName.trimmed();
    cleanCfg.hubUrl = WebHubLauncher::normalizeHubUrl(cleanCfg.hubUrl);

    const int row = static_cast<int>(m_items.size());
    beginInsertRows(QModelIndex(), row, row);
    const DeviceState initialState =
        (isWiredOnlyProvider(cleanCfg.provider) &&
         cleanCfg.sourceId.compare(QLatin1String("manual"), Qt::CaseInsensitive) == 0)
            ? DeviceState::Active
            : DeviceState::Disconnected;
    m_items.append({cleanCfg, initialState});
    m_config.devices.append(cleanCfg);
    endInsertRows();

    persistConfig();
    syncWorkerTargets();
    emit countChanged();
    emit traySummaryChanged();
    if (cfg.provider == QLatin1String("upower")) {
        pollUPowerOnce(cfg);
    } else {
        triggerPollNow(true);
    }
    return true;
}

bool DeviceManager::removeDevice(const QString &deviceId) {
    const int row = indexOfDeviceId(deviceId);
    if (row < 0) {
        return false;
    }
    beginRemoveRows(QModelIndex(), row, row);
    m_items.removeAt(row);
    m_config.devices.removeAt(row);
    endRemoveRows();

    if (m_cycleTracker) {
        m_cycleTracker->removeDevice(deviceId);
        m_cycleTracker->saveAtomic();
    }
    m_chargingTrackers.remove(deviceId);
    persistConfig();
    syncWorkerTargets();
    emit countChanged();
    emit traySummaryChanged();
    const bool nowCharging = anyCharging();
    if (nowCharging != m_anyCharging) {
        m_anyCharging = nowCharging;
        emit anyChargingChanged();
    }
    return true;
}

bool DeviceManager::updateDeviceMeta(const QString &deviceId,
                                     const QString &displayName,
                                     IconType icon,
                                     const QString &hubUrl,
                                     bool updateHubUrl) {
    const int row = indexOfDeviceId(deviceId);
    if (row < 0 || displayName.trimmed().isEmpty()) {
        return false;
    }
    m_items[row].config.displayName = displayName.trimmed();
    m_items[row].config.icon = icon;
    if (updateHubUrl) {
        m_items[row].config.hubUrl = WebHubLauncher::normalizeHubUrl(hubUrl);
    }
    m_config.devices[row] = m_items[row].config;
    persistConfig();
    emitRowChanged(row);
    emit traySummaryChanged();
    return true;
}

void DeviceManager::resetDeviceCycle(const QString &deviceId) {
    const int row = indexOfDeviceId(deviceId);
    if (row < 0 || !m_cycleTracker || isWiredOnlyProvider(m_items[row].config.provider)) {
        return;
    }
    m_cycleTracker->resetCycle(deviceId, QDateTime::currentDateTimeUtc());
    m_cycleTracker->saveAtomic();
    emitRowChanged(row);
}

void DeviceManager::triggerPollNow(bool forceSettings) {
    if (m_worker && m_workerThread.isRunning()) {
        QMetaObject::invokeMethod(m_worker, "pollAll", Qt::QueuedConnection,
                                  Q_ARG(bool, forceSettings));
    }
}

bool DeviceManager::openDeviceHub(const QString &deviceId) {
    const int row = indexOfDeviceId(deviceId);
    if (row < 0) {
        return false;
    }
    const QString url = m_items[row].config.hubUrl;
    if (url.isEmpty()) {
        return false;
    }
    const HubLaunchResult res = WebHubLauncher::openInChromium(url);
    if (!res.ok) {
        qWarning("DeviceManager: failed to open hub for %s: %s",
                 qPrintable(deviceId), qPrintable(res.errorMessage));
        emit hubLaunchFailed(res.errorMessage);
        return false;
    }
    return true;
}

QList<DeviceConfig> DeviceManager::trackedDevices() const {
    return m_config.devices;
}

std::optional<DeviceConfig> DeviceManager::findTrackedDevice(const QString &deviceId) const {
    const int row = indexOfDeviceId(deviceId);
    if (row < 0) {
        return std::nullopt;
    }
    return m_items[row].config;
}

AppConfig DeviceManager::currentConfig() const {
    return m_config;
}

AppearanceConfig DeviceManager::appearance() const {
    return m_config.appearance;
}

void DeviceManager::setAppearance(const AppearanceConfig &appearance) {
    if (m_config.appearance == appearance) {
        return;
    }
    const bool layoutChanged = (m_config.appearance.layoutMode != appearance.layoutMode);
    const bool hadCustomSize = hasCustomWindowSize();
    m_config.appearance = appearance;
    if (layoutChanged && hadCustomSize) {
        m_config.windowWidth = 0;
        m_config.windowHeight = 0;
    }
    persistConfig();
    if (layoutChanged && hadCustomSize) {
        emit customWindowSizeChanged();
    }
    emit appearanceChanged();
}

void DeviceManager::setLayoutMode(const QString &layoutMode) {
    const QString lower = layoutMode.trimmed().toLower();
    const QString clean = (lower == QLatin1String("vertical") || lower == QLatin1String("grid"))
                              ? lower
                              : QStringLiteral("horizontal");
    const bool hadCustomSize = hasCustomWindowSize();
    const bool layoutChanged = (m_config.appearance.layoutMode != clean);
    if (!layoutChanged && !hadCustomSize) {
        return;
    }
    m_config.appearance.layoutMode = clean;
    m_config.windowWidth = 0;
    m_config.windowHeight = 0;
    persistConfig();
    if (hadCustomSize) {
        emit customWindowSizeChanged();
    }
    if (layoutChanged) {
        emit appearanceChanged();
    }
}

void DeviceManager::setWidgetScale(double scale) {
    AppearanceConfig next = m_config.appearance;
    next.widgetScale = std::clamp(scale, 0.80, 1.40);
    setAppearance(next);
}

bool DeviceManager::lockPosition() const {
    return m_config.lockPosition;
}

void DeviceManager::setLockPosition(bool locked) {
    if (m_config.lockPosition == locked) {
        return;
    }
    m_config.lockPosition = locked;
    persistConfig();
    emit lockPositionChanged();
}

QString DeviceManager::trayIconMode() const {
    return m_config.trayIconMode;
}

QString DeviceManager::trayDeviceId() const {
    return m_config.trayDeviceId;
}

void DeviceManager::setTrayIconConfig(const QString &mode, const QString &deviceId) {
    const QString lower = mode.trimmed().toLower();
    const QString cleanMode = (lower == QLatin1String("lowest") || lower == QLatin1String("device"))
                                  ? lower
                                  : QStringLiteral("default");
    const QString cleanDeviceId = (cleanMode == QLatin1String("device")) ? deviceId.trimmed() : QString();
    if (m_config.trayIconMode == cleanMode && m_config.trayDeviceId == cleanDeviceId) {
        return;
    }
    m_config.trayIconMode = cleanMode;
    m_config.trayDeviceId = cleanDeviceId;
    persistConfig();
    emit trayIconConfigChanged();
}

bool DeviceManager::autoSwitchProfiles() const {
    return m_config.autoSwitchProfiles;
}

void DeviceManager::setAutoSwitchProfiles(bool enabled) {
    if (m_config.autoSwitchProfiles == enabled) {
        return;
    }
    m_config.autoSwitchProfiles = enabled;
    persistConfig();
    emit autoSwitchProfilesChanged();
}

QString DeviceManager::activeProfileId() const {
    return m_config.activeProfileId;
}

void DeviceManager::notifyProfilesChanged() {
    emit profilesChanged();
}

bool DeviceManager::minimalMode() const {
    return m_config.minimalMode;
}

bool DeviceManager::anyCharging() const {
    for (const TrackedItem &item : m_items) {
        if (!isWiredOnlyProvider(item.config.provider) && item.state == DeviceState::Charging) {
            return true;
        }
    }
    return false;
}

void DeviceManager::setMinimalMode(bool minimal) {
    if (m_config.minimalMode == minimal) {
        return;
    }
    m_config.minimalMode = minimal;
    persistConfig();
    emit minimalModeChanged();
}

void DeviceManager::applyUserProfile(const UserConfigProfile &profile, bool manual) {
    QHash<QString, DeviceState> previousStates;
    for (const TrackedItem &item : m_items) {
        previousStates.insert(item.config.id, item.state);
    }

    const bool minimalChanged = (m_config.minimalMode != profile.minimalMode);
    const bool appearanceDiff = !(m_config.appearance == profile.appearance);
    const bool activeChanged = (m_config.activeProfileId != profile.id);
    const bool hadCustomSize = hasCustomWindowSize();

    beginResetModel();
    m_items.clear();
    m_config.devices.clear();
    m_chargingTrackers.clear();
    for (const DeviceConfig &raw : profile.devices) {
        if (raw.id.isEmpty() || raw.provider.isEmpty() || raw.sourceId.isEmpty()) {
            continue;
        }
        DeviceConfig dc = raw;
        dc.displayName = dc.displayName.trimmed().isEmpty() ? dc.id : dc.displayName.trimmed();
        dc.hubUrl = WebHubLauncher::normalizeHubUrl(dc.hubUrl);

        DeviceState state = DeviceState::Disconnected;
        if (previousStates.contains(dc.id)) {
            state = previousStates.value(dc.id);
        } else if (isWiredOnlyProvider(dc.provider) &&
                   dc.sourceId.compare(QLatin1String("manual"), Qt::CaseInsensitive) == 0) {
            state = DeviceState::Active;
        }
        m_items.append({dc, state});
        m_config.devices.append(dc);
    }
    m_config.minimalMode = profile.minimalMode;
    m_config.appearance = profile.appearance;
    m_config.activeProfileId = profile.id;
    m_config.windowWidth = 0;
    m_config.windowHeight = 0;
    endResetModel();

    persistConfig();
    syncWorkerTargets();

    emit countChanged();
    emit traySummaryChanged();
    if (hadCustomSize) {
        emit customWindowSizeChanged();
    }
    if (activeChanged) {
        emit activeProfileChanged();
    }
    if (manual) {
        emit profileAppliedManually(profile.id);
    }
    if (minimalChanged) {
        emit minimalModeChanged();
    }
    if (appearanceDiff) {
        emit appearanceChanged();
    }
    const bool nowCharging = anyCharging();
    if (nowCharging != m_anyCharging) {
        m_anyCharging = nowCharging;
        emit anyChargingChanged();
    }

    for (const DeviceConfig &dc : m_config.devices) {
        if (dc.provider == QLatin1String("upower")) {
            pollUPowerOnce(dc);
        }
    }
    triggerPollNow(true);
}

QSize DeviceManager::customWindowSize() const {
    return QSize(std::max(0, m_config.windowWidth), std::max(0, m_config.windowHeight));
}

bool DeviceManager::hasCustomWindowSize() const {
    return m_config.windowWidth > 0 && m_config.windowHeight > 0;
}

void DeviceManager::saveWindowGeometry(int x, int y, const QString &screenName,
                                       int customWidth, int customHeight) {
    bool sizeChanged = false;
    const QString cleanScreen = screenName.trimmed();
    const bool screenChanged = (m_config.screenName != cleanScreen);
    m_config.windowX = x;
    m_config.windowY = y;
    m_config.screenName = cleanScreen;
    if (customWidth >= 0 && customHeight >= 0) {
        const int cw = std::max(0, customWidth);
        const int ch = std::max(0, customHeight);
        if (m_config.windowWidth != cw || m_config.windowHeight != ch) {
            m_config.windowWidth = cw;
            m_config.windowHeight = ch;
            sizeChanged = true;
        }
    }
    persistConfig();
    if (sizeChanged) {
        emit customWindowSizeChanged();
    }
    if (screenChanged) {
        emit screenNameChanged();
    }
}

QString DeviceManager::screenName() const {
    return m_config.screenName;
}

void DeviceManager::setScreenName(const QString &screenName) {
    const QString clean = screenName.trimmed();
    if (m_config.screenName == clean) {
        return;
    }
    m_config.screenName = clean;
    persistConfig();
    emit screenNameChanged();
}

void DeviceManager::resetCustomWindowSize() {
    if (!hasCustomWindowSize()) {
        return;
    }
    m_config.windowWidth = 0;
    m_config.windowHeight = 0;
    persistConfig();
    emit customWindowSizeChanged();
}

bool DeviceManager::widgetVisible() const {
    return m_config.widgetVisible;
}

void DeviceManager::setWidgetVisible(bool visible) {
    if (m_config.widgetVisible == visible) {
        return;
    }
    m_config.widgetVisible = visible;
    persistConfig();
    emit widgetVisibleChanged();
}

int DeviceManager::liveWallpaperFpsLimit() const {
    return m_config.liveWallpaperFpsLimit;
}

void DeviceManager::setLiveWallpaperFpsLimit(int fps) {
    int clean = 0;
    if (fps == 15 || fps == 30 || fps == 60 || fps == 120) {
        clean = fps;
    }
    if (m_config.liveWallpaperFpsLimit == clean) {
        return;
    }
    m_config.liveWallpaperFpsLimit = clean;
    persistConfig();
    emit performanceSettingsChanged();
}

bool DeviceManager::liveWallpaperPaused() const {
    return m_config.liveWallpaperPaused;
}

void DeviceManager::setLiveWallpaperPaused(bool paused) {
    if (m_config.liveWallpaperPaused == paused) {
        return;
    }
    m_config.liveWallpaperPaused = paused;
    persistConfig();
    emit performanceSettingsChanged();
}

bool DeviceManager::pauseLiveOnFullscreen() const {
    return m_config.pauseLiveOnFullscreen;
}

void DeviceManager::setPauseLiveOnFullscreen(bool enabled) {
    if (m_config.pauseLiveOnFullscreen == enabled) {
        return;
    }
    m_config.pauseLiveOnFullscreen = enabled;
    persistConfig();
    emit performanceSettingsChanged();
}

QString DeviceManager::language() const {
    return I18n::normalizeLanguageCode(m_config.language);
}

void DeviceManager::setLanguage(const QString &code) {
    const QString norm = I18n::normalizeLanguageCode(code);
    const bool configChanged = (m_config.language != norm);
    m_config.language = norm;
    I18n::instance().setLanguageCode(norm);
    if (configChanged) {
        persistConfig();
        emit languageChanged();
    }
    emit traySummaryChanged();
    if (!m_items.isEmpty()) {
        emit dataChanged(index(0), index(static_cast<int>(m_items.size()) - 1));
    }
}

QString DeviceManager::traySummary() const {
    if (m_items.isEmpty()) {
        return trText("BatteryWidget — no devices added", "BatteryWidget — немає доданих девайсів");
    }
    QStringList parts;
    for (int i = 0; i < m_items.size(); ++i) {
        const auto &item = m_items[i];
        const bool wiredOnly = isWiredOnlyProvider(item.config.provider);
        if (wiredOnly) {
            parts.append(QStringLiteral("%1: %2 (USB)")
                             .arg(item.config.displayName, deviceStateToLabel(item.state, true)));
            continue;
        }
        const auto snap = m_cycleTracker ? m_cycleTracker->snapshot(item.config.id) : std::nullopt;
        if (snap && snap->lastKnownLevel.has_value()) {
            parts.append(QStringLiteral("%1: %2% (%3)")
                             .arg(item.config.displayName)
                             .arg(*snap->lastKnownLevel)
                             .arg(deviceStateToLabel(item.state)));
        } else {
            parts.append(QStringLiteral("%1: %2")
                             .arg(item.config.displayName)
                             .arg(deviceStateToLabel(item.state)));
        }
    }
    return parts.join(QLatin1Char('\n'));
}

QVariantMap DeviceManager::deviceTooltipData(int row) const {
    QVariantMap m;
    if (row < 0 || row >= m_items.size()) {
        return m;
    }
    const QModelIndex idx = index(row);
    m.insert(QStringLiteral("name"), data(idx, NameRole));
    m.insert(QStringLiteral("stateLabel"), data(idx, StateLabelRole));
    m.insert(QStringLiteral("batteryPercent"), data(idx, BatteryPercentRole));
    m.insert(QStringLiteral("hasBattery"), data(idx, HasBatteryRole));
    m.insert(QStringLiteral("voltageText"), data(idx, VoltageTextRole));
    m.insert(QStringLiteral("pollingText"), data(idx, PollingTextRole));
    m.insert(QStringLiteral("dpiText"), data(idx, DpiTextRole));
    m.insert(QStringLiteral("activeTimeDetailed"), data(idx, ActiveTimeDetailedRole));
    m.insert(QStringLiteral("calendarTimeDetailed"), data(idx, CalendarTimeDetailedRole));
    m.insert(QStringLiteral("cycleStartDate"), data(idx, CycleStartDateRole));
    m.insert(QStringLiteral("cycleDeltaText"), data(idx, CycleDeltaTextRole));
    m.insert(QStringLiteral("isWiredOnly"), data(idx, IsWiredOnlyRole));
    m.insert(QStringLiteral("hubUrl"), data(idx, HubUrlRole));
    m.insert(QStringLiteral("hubHost"), data(idx, HubHostRole));
    return m;
}

void DeviceManager::onReadingArrived(const QString &deviceId, const DeviceReading &rawReading) {
    const int row = indexOfDeviceId(deviceId);
    if (row < 0) {
        return;
    }
    const bool wiredOnly = isWiredOnlyProvider(m_items[row].config.provider);
    DeviceReading reading = rawReading;
    if (!wiredOnly) {
        if (reading.state == DeviceState::Sleeping || reading.state == DeviceState::Disconnected) {
            m_chargingTrackers[deviceId].reset();
        } else if (!reading.chargingStateKnown) {
            const int64_t nowMs = QDateTime::currentMSecsSinceEpoch();
            if (m_chargingTrackers[deviceId].update(reading, nowMs)) {
                reading.state = DeviceState::Charging;
            }
        } else if (reading.state == DeviceState::Charging) {
            m_chargingTrackers[deviceId].reset();
        }
    }
    m_items[row].state = reading.state;
    if (!wiredOnly && m_cycleTracker) {
        const auto prevSnap = m_cycleTracker->snapshot(deviceId);
        const std::optional<int> prevLevel = prevSnap ? prevSnap->lastKnownLevel : std::nullopt;
        m_cycleTracker->updateReading(deviceId, reading, QDateTime::currentDateTimeUtc());
        const auto newSnap = m_cycleTracker->snapshot(deviceId);
        const std::optional<int> newLevel = newSnap ? newSnap->lastKnownLevel : std::nullopt;
        if (newLevel != prevLevel) {
            m_cycleTracker->saveAtomic();
        }
    }
    emitRowChanged(row);
    emit traySummaryChanged();
    const bool nowCharging = anyCharging();
    if (nowCharging != m_anyCharging) {
        m_anyCharging = nowCharging;
        emit anyChargingChanged();
    }
}

void DeviceManager::onUPowerDeviceUpdated(const QString &sourceId, const DeviceReading &reading) {
    for (const TrackedItem &item : m_items) {
        if (item.config.provider == QLatin1String("upower") && item.config.sourceId == sourceId) {
            onReadingArrived(item.config.id, reading);
        }
    }
}

void DeviceManager::onPeriodicSave() {
    if (m_cycleTracker) {
        m_cycleTracker->saveAtomic();
    }
}

int DeviceManager::indexOfDeviceId(const QString &deviceId) const {
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].config.id == deviceId) {
            return i;
        }
    }
    return -1;
}

void DeviceManager::emitRowChanged(int row) {
    const QModelIndex idx = index(row);
    emit dataChanged(idx, idx);
}

void DeviceManager::syncWorkerTargets() {
    if (m_worker) {
        m_worker->setTargets(m_config.devices);
    }
}

void DeviceManager::persistConfig() {
    if (m_configStore) {
        m_configStore->saveAtomic(m_config);
    }
}

void DeviceManager::pollUPowerOnce(const DeviceConfig &cfg) {
    for (const auto &prov : m_providers) {
        if (prov->providerType() == QLatin1String("upower")) {
            if (auto reading = prov->pollDevice(cfg.sourceId, false)) {
                onReadingArrived(cfg.id, *reading);
            }
            break;
        }
    }
}

} // namespace bw

#include "DeviceManager.moc"
