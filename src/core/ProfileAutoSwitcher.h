#pragma once

#include "core/DeviceManager.h"
#include "core/UserProfileStore.h"

#include <QObject>
#include <QSet>
#ifndef Q_OS_WIN
#include <QSocketNotifier>
#endif
#include <QString>
#include <QTimer>
#include <memory>
#include <optional>

#ifdef Q_OS_WIN
class QAbstractNativeEventFilter;
class QWindow;
#endif

namespace bw {

struct EnvironmentSnapshot {
    QSet<QString> usbVidPids; // lowercase "vvvv:pppp"
    QSet<QString> monitors;   // QScreen::name()

    bool operator==(const EnvironmentSnapshot &o) const {
        return usbVidPids == o.usbVidPids && monitors == o.monitors;
    }
    bool operator!=(const EnvironmentSnapshot &o) const {
        return !(*this == o);
    }
};

struct ProfileMatchDecision {
    std::optional<UserConfigProfile> profile;
    QString reason;
    bool isFallback = false;
};

class ProfileAutoSwitcher : public QObject {
    Q_OBJECT
public:
    explicit ProfileAutoSwitcher(DeviceManager *deviceManager,
                                 UserProfileStore store = UserProfileStore(),
                                 QObject *parent = nullptr);
    ~ProfileAutoSwitcher() override;

    void start();
    void stop();
    void evaluateNow(bool ignoreManualOverride = false, bool silent = false);

    static EnvironmentSnapshot captureEnvironment(
        const QString &sysfsUsbRoot = QStringLiteral("/sys/bus/usb/devices"),
        const QString &sysfsHidrawRoot = QStringLiteral("/sys/class/hidraw"));

    static ProfileMatchDecision evaluate(const QList<UserConfigProfile> &profiles,
                                         const EnvironmentSnapshot &env);

signals:
    void profileAutoSwitched(const QString &profileName, const QString &reason);

private slots:
    void scheduleEvaluate();
    void onDebounceTimeout();
#ifndef Q_OS_WIN
    void onNetlinkActivated();
#endif

private:
    void setupNetlinkMonitor();
    void teardownNetlinkMonitor();

    DeviceManager *m_deviceManager = nullptr;
    UserProfileStore m_store;
    QTimer m_debounceTimer;
    QTimer m_fallbackPollTimer;
#ifdef Q_OS_WIN
    std::unique_ptr<QWindow> m_winNotifyWindow;
    std::unique_ptr<QAbstractNativeEventFilter> m_winEventFilter;
    void *m_winUsbNotify = nullptr;
    void *m_winHidNotify = nullptr;
#else
    int m_netlinkFd = -1;
    QSocketNotifier *m_netlinkNotifier = nullptr;
#endif
    bool m_running = false;
    bool m_manualOverride = false;
    EnvironmentSnapshot m_overrideEnv;
};

} // namespace bw
