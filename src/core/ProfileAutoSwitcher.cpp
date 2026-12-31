#include "core/ProfileAutoSwitcher.h"

#include "core/I18n.h"

#include "providers/UsbWiredProvider.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QScreen>

#include <cstring>
#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <QWindow>
#include <functional>
#include <windows.h>
#include <dbt.h>
#include <setupapi.h>
#else
#include <linux/netlink.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace bw {

namespace {

QString readTrimmedSmallFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(f.read(64)).trimmed();
}

#ifdef Q_OS_WIN
class WinDeviceChangeFilter : public QAbstractNativeEventFilter {
public:
    explicit WinDeviceChangeFilter(std::function<void()> onChanged)
        : m_onChanged(std::move(onChanged)) {}

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *) override {
        if (eventType != QByteArrayLiteral("windows_generic_MSG") || !message) {
            return false;
        }
        const auto *msg = static_cast<const MSG *>(message);
        if (msg->message == WM_DEVICECHANGE) {
            if (msg->wParam == DBT_DEVICEARRIVAL ||
                msg->wParam == DBT_DEVICEREMOVECOMPLETE ||
                msg->wParam == DBT_DEVNODES_CHANGED) {
                if (m_onChanged) {
                    m_onChanged();
                }
            }
        }
        return false;
    }

private:
    std::function<void()> m_onChanged;
};

void collectWindowsVidPids(const wchar_t *enumerator, QSet<QString> &out) {
    HDEVINFO devInfo = SetupDiGetClassDevsW(nullptr, enumerator, nullptr,
                                            DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return;
    }
    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(devData);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
        wchar_t instId[512]{};
        if (!SetupDiGetDeviceInstanceIdW(devInfo, &devData, instId, 512, nullptr)) {
            continue;
        }
        uint16_t vid = 0, pid = 0;
        if (UsbWiredProvider::parseWindowsDeviceInstanceVidPid(QString::fromWCharArray(instId), vid, pid) &&
            (vid != 0 || pid != 0)) {
            out.insert(UsbWiredProvider::formatVidPid(vid, pid));
        }
    }
    SetupDiDestroyDeviceInfoList(devInfo);
}
#endif

} // namespace

ProfileAutoSwitcher::ProfileAutoSwitcher(DeviceManager *deviceManager,
                                         UserProfileStore store,
                                         QObject *parent)
    : QObject(parent),
      m_deviceManager(deviceManager),
      m_store(std::move(store)) {
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(1200);
    connect(&m_debounceTimer, &QTimer::timeout, this, &ProfileAutoSwitcher::onDebounceTimeout);

    m_fallbackPollTimer.setInterval(5000);
    connect(&m_fallbackPollTimer, &QTimer::timeout, this, [this]() {
        if (m_running && m_deviceManager && m_deviceManager->autoSwitchProfiles()) {
            evaluateNow(false, false);
        }
    });

    if (m_deviceManager) {
        connect(m_deviceManager, &DeviceManager::autoSwitchProfilesChanged, this, [this]() {
            if (m_running && m_deviceManager->autoSwitchProfiles()) {
                m_manualOverride = false;
                evaluateNow(true, false);
            }
        });
        connect(m_deviceManager, &DeviceManager::profilesChanged, this, [this]() {
            if (m_running && m_deviceManager->autoSwitchProfiles()) {
                m_manualOverride = false;
                evaluateNow(true, false);
            }
        });
        connect(m_deviceManager, &DeviceManager::profileAppliedManually, this, [this](const QString &) {
            m_manualOverride = true;
            m_overrideEnv = captureEnvironment();
        });
    }

    if (auto *guiApp = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(guiApp, &QGuiApplication::screenAdded, this, &ProfileAutoSwitcher::scheduleEvaluate);
        connect(guiApp, &QGuiApplication::screenRemoved, this, &ProfileAutoSwitcher::scheduleEvaluate);
    }
}

ProfileAutoSwitcher::~ProfileAutoSwitcher() {
    stop();
}

void ProfileAutoSwitcher::start() {
    if (m_running) {
        return;
    }
    m_running = true;
    setupNetlinkMonitor();
    if (m_deviceManager && m_deviceManager->autoSwitchProfiles()) {
        // Silent initial check at startup so we match the current hardware seamlessly
        evaluateNow(true, true);
    }
}

void ProfileAutoSwitcher::stop() {
    m_running = false;
    m_debounceTimer.stop();
    m_fallbackPollTimer.stop();
    teardownNetlinkMonitor();
}

void ProfileAutoSwitcher::scheduleEvaluate() {
    if (!m_running || !m_deviceManager || !m_deviceManager->autoSwitchProfiles()) {
        return;
    }
    m_debounceTimer.start();
}

void ProfileAutoSwitcher::onDebounceTimeout() {
    if (!m_running || !m_deviceManager || !m_deviceManager->autoSwitchProfiles()) {
        return;
    }
    evaluateNow(false, false);
}

void ProfileAutoSwitcher::evaluateNow(bool ignoreManualOverride, bool silent) {
    if (!m_deviceManager || !m_deviceManager->autoSwitchProfiles()) {
        return;
    }

    const EnvironmentSnapshot env = captureEnvironment();
    if (m_manualOverride && !ignoreManualOverride) {
        if (env == m_overrideEnv) {
            return; // Respect manual profile choice until hardware actually changes
        }
        m_manualOverride = false;
    }

    const QList<UserConfigProfile> profiles = m_store.listProfiles();
    if (profiles.isEmpty()) {
        return;
    }

    const ProfileMatchDecision decision = evaluate(profiles, env);
    if (!decision.profile.has_value()) {
        return;
    }

    if (decision.profile->id == m_deviceManager->activeProfileId()) {
        return; // Already on the matching profile
    }

    m_deviceManager->applyUserProfile(*decision.profile, /*manual=*/false);
    if (!silent) {
        emit profileAutoSwitched(decision.profile->name, decision.reason);
    }
}

EnvironmentSnapshot ProfileAutoSwitcher::captureEnvironment(const QString &sysfsUsbRoot,
                                                            const QString &sysfsHidrawRoot) {
    EnvironmentSnapshot env;

    // 1. Connected monitors (only when QGuiApplication exists)
    if (qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        for (QScreen *screen : QGuiApplication::screens()) {
            if (screen && !screen->name().trimmed().isEmpty()) {
                env.monitors.insert(screen->name().trimmed());
            }
        }
    }

    QDir usbDir(sysfsUsbRoot);
    QDir hidDir(sysfsHidrawRoot);

#ifdef Q_OS_WIN
    if (!usbDir.exists() && !hidDir.exists()) {
        collectWindowsVidPids(L"USB", env.usbVidPids);
        collectWindowsVidPids(L"HID", env.usbVidPids);
        return env;
    }
#endif

    // 2. Connected USB devices (/sys/bus/usb/devices/*/idVendor + idProduct)
    if (usbDir.exists()) {
        const QStringList entries = usbDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &entry : entries) {
            if (entry.contains(QLatin1Char(':'))) {
                continue; // skip USB interface subdirs like "1-2:1.0"
            }
            const QString base = usbDir.filePath(entry);
            const QString vidStr = readTrimmedSmallFile(base + QStringLiteral("/idVendor")).toLower();
            const QString pidStr = readTrimmedSmallFile(base + QStringLiteral("/idProduct")).toLower();
            if (vidStr.size() == 4 && pidStr.size() == 4) {
                env.usbVidPids.insert(vidStr + QLatin1Char(':') + pidStr);
            }
        }
    }

    // 3. Connected HID devices (captures Bluetooth HID VID:PID too)
    if (hidDir.exists()) {
        static const QRegularExpression hidIdRe(
            QStringLiteral("HID_ID=[0-9A-Fa-f]{4}:([0-9A-Fa-f]{8}):([0-9A-Fa-f]{8})"));
        const QStringList entries = hidDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &entry : entries) {
            QFile uf(hidDir.filePath(entry) + QStringLiteral("/device/uevent"));
            if (!uf.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QString text = QString::fromUtf8(uf.read(1024));
            const QRegularExpressionMatch m = hidIdRe.match(text);
            if (m.hasMatch()) {
                const QString vid = m.captured(1).right(4).toLower();
                const QString pid = m.captured(2).right(4).toLower();
                if (vid != QLatin1String("0000") || pid != QLatin1String("0000")) {
                    env.usbVidPids.insert(vid + QLatin1Char(':') + pid);
                }
            }
        }
    }

    return env;
}

ProfileMatchDecision ProfileAutoSwitcher::evaluate(const QList<UserConfigProfile> &profiles,
                                                   const EnvironmentSnapshot &env) {
    QSet<QString> normUsb;
    normUsb.reserve(env.usbVidPids.size());
    for (const QString &vp : env.usbVidPids) {
        normUsb.insert(vp.trimmed().toLower());
    }

    struct Candidate {
        UserConfigProfile profile;
        int matchedCount = 0;
        bool isAllMode = false;
        int totalRules = 0;
        QString reason;
    };

    std::optional<Candidate> best;
    std::optional<UserConfigProfile> fallback;

    for (const UserConfigProfile &prof : profiles) {
        const ProfileAutoSwitchRule &rule = prof.autoSwitch;
        if (rule.isDefaultFallback && !fallback.has_value()) {
            fallback = prof;
        }
        if (!rule.enabled || !rule.hasTriggers()) {
            continue;
        }

        const bool requireAll = (rule.matchMode == QLatin1String("all"));
        QStringList matchedLabels;
        int matchedUsb = 0;
        for (const QString &vp : rule.usbVidPids) {
            const QString clean = vp.trimmed().toLower();
            if (normUsb.contains(clean)) {
                ++matchedUsb;
                matchedLabels.append(QStringLiteral("USB ") + clean);
            }
        }

        int matchedMon = 0;
        for (const QString &mon : rule.monitors) {
            const QString clean = mon.trimmed();
            if (env.monitors.contains(clean)) {
                ++matchedMon;
                matchedLabels.append(trText("Monitor ", "Монітор ") + clean);
            }
        }

        const int totalRules = rule.usbVidPids.size() + rule.monitors.size();
        const int matchedTotal = matchedUsb + matchedMon;
        const bool isMatch = requireAll ? (matchedTotal == totalRules) : (matchedTotal > 0);
        if (!isMatch) {
            continue;
        }

        Candidate cand;
        cand.profile = prof;
        cand.matchedCount = matchedTotal;
        cand.isAllMode = requireAll;
        cand.totalRules = totalRules;
        cand.reason = matchedLabels.mid(0, 2).join(QStringLiteral(" · "));

        bool better = !best.has_value();
        if (!better) {
            if (cand.matchedCount != best->matchedCount) {
                better = cand.matchedCount > best->matchedCount;
            } else if (cand.isAllMode != best->isAllMode) {
                better = cand.isAllMode;
            } else if (cand.totalRules != best->totalRules) {
                better = cand.totalRules > best->totalRules;
            } else {
                better = cand.profile.id < best->profile.id;
            }
        }
        if (better) {
            best = std::move(cand);
        }
    }

    if (best.has_value()) {
        return {best->profile, best->reason, false};
    }
    if (fallback.has_value()) {
        return {*fallback, trText("Default profile", "Профіль за замовчуванням"), true};
    }
    return {};
}

void ProfileAutoSwitcher::setupNetlinkMonitor() {
    teardownNetlinkMonitor();

#ifdef Q_OS_WIN
    auto *app = QCoreApplication::instance();
    if (!qobject_cast<QGuiApplication *>(app)) {
        m_fallbackPollTimer.start();
        return;
    }

    m_winNotifyWindow = std::make_unique<QWindow>();
    m_winNotifyWindow->setFlags(Qt::Tool | Qt::FramelessWindowHint);
    const HWND hwnd = reinterpret_cast<HWND>(m_winNotifyWindow->winId());
    if (!hwnd) {
        m_winNotifyWindow.reset();
        m_fallbackPollTimer.start();
        return;
    }

    constexpr GUID kGuidUsbDevice = {
        0xA5DCBF10, 0x6530, 0x11D2, {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};
    constexpr GUID kGuidHidDevice = {
        0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};

    DEV_BROADCAST_DEVICEINTERFACE_W usbFilter{};
    usbFilter.dbcc_size = sizeof(usbFilter);
    usbFilter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    usbFilter.dbcc_classguid = kGuidUsbDevice;
    m_winUsbNotify = RegisterDeviceNotificationW(hwnd, &usbFilter, DEVICE_NOTIFY_WINDOW_HANDLE);

    DEV_BROADCAST_DEVICEINTERFACE_W hidFilter{};
    hidFilter.dbcc_size = sizeof(hidFilter);
    hidFilter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    hidFilter.dbcc_classguid = kGuidHidDevice;
    m_winHidNotify = RegisterDeviceNotificationW(hwnd, &hidFilter, DEVICE_NOTIFY_WINDOW_HANDLE);

    if (!m_winUsbNotify && !m_winHidNotify) {
        m_winNotifyWindow.reset();
        m_fallbackPollTimer.start();
        return;
    }

    m_winEventFilter = std::make_unique<WinDeviceChangeFilter>([this]() {
        scheduleEvaluate();
    });
    app->installNativeEventFilter(m_winEventFilter.get());
#else
    const int fd = ::socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0) {
        m_fallbackPollTimer.start();
        return;
    }

    struct sockaddr_nl addr{};
    addr.nl_family = AF_NETLINK;
    addr.nl_pid = static_cast<__u32>(::getpid());
    addr.nl_groups = 1; // kernel uevents

    if (::bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        m_fallbackPollTimer.start();
        return;
    }

    m_netlinkFd = fd;
    m_netlinkNotifier = new QSocketNotifier(m_netlinkFd, QSocketNotifier::Read, this);
    connect(m_netlinkNotifier, &QSocketNotifier::activated, this, &ProfileAutoSwitcher::onNetlinkActivated);
#endif
}

void ProfileAutoSwitcher::teardownNetlinkMonitor() {
#ifdef Q_OS_WIN
    if (m_winEventFilter) {
        if (auto *app = QCoreApplication::instance()) {
            app->removeNativeEventFilter(m_winEventFilter.get());
        }
        m_winEventFilter.reset();
    }
    if (m_winUsbNotify) {
        UnregisterDeviceNotification(static_cast<HDEVNOTIFY>(m_winUsbNotify));
        m_winUsbNotify = nullptr;
    }
    if (m_winHidNotify) {
        UnregisterDeviceNotification(static_cast<HDEVNOTIFY>(m_winHidNotify));
        m_winHidNotify = nullptr;
    }
    m_winNotifyWindow.reset();
#else
    if (m_netlinkNotifier) {
        m_netlinkNotifier->setEnabled(false);
        m_netlinkNotifier->deleteLater();
        m_netlinkNotifier = nullptr;
    }
    if (m_netlinkFd >= 0) {
        ::close(m_netlinkFd);
        m_netlinkFd = -1;
    }
#endif
}

#ifndef Q_OS_WIN
void ProfileAutoSwitcher::onNetlinkActivated() {
    if (m_netlinkFd < 0) {
        return;
    }
    bool relevant = false;
    char buf[4096];
    for (;;) {
        const ssize_t n = ::recv(m_netlinkFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (n <= 0) {
            break;
        }
        buf[n] = '\0';
        // Uevent payload contains NUL-separated key=value strings; scan for usb/hid add/remove
        bool hasAction = false;
        bool hasSubsystem = false;
        ssize_t pos = 0;
        while (pos < n) {
            const char *line = buf + pos;
            const size_t len = std::strlen(line);
            if (std::strncmp(line, "ACTION=add", 10) == 0 ||
                std::strncmp(line, "ACTION=remove", 13) == 0) {
                hasAction = true;
            } else if (std::strncmp(line, "SUBSYSTEM=usb", 13) == 0 ||
                       std::strncmp(line, "SUBSYSTEM=hid", 13) == 0 ||
                       std::strncmp(line, "SUBSYSTEM=hidraw", 16) == 0) {
                hasSubsystem = true;
            }
            pos += static_cast<ssize_t>(len) + 1;
        }
        if (hasAction && hasSubsystem) {
            relevant = true;
        }
    }

    if (relevant) {
        scheduleEvaluate();
    }
}
#endif

} // namespace bw
