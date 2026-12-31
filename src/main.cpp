#include "core/ConfigStore.h"
#include "core/DeviceManager.h"
#include "core/DischargeCycleTracker.h"
#include "core/I18n.h"
#include "core/ProfileAutoSwitcher.h"
#include "core/ProfileRegistry.h"
#include "core/ThemeEngine.h"
#include "providers/AsusRogHidProvider.h"
#include "providers/AuroraHidProvider.h"
#include "providers/CompxHidProvider.h"
#include "providers/CorsairHidProvider.h"
#include "providers/GloriousEndgameHidProvider.h"
#include "providers/HidTemplateProvider.h"
#include "providers/HyperXHidProvider.h"
#include "providers/KeychronHidProvider.h"
#ifdef Q_OS_WIN
#include "providers/WindowsHidTransport.h"
#include "providers/WindowsPowerProvider.h"
#else
#include "providers/LinuxHidTransport.h"
#include "providers/UPowerProvider.h"
#endif
#include "providers/LogitechHidppProvider.h"
#include "providers/MchoseHidProvider.h"
#include "providers/RazerHidProvider.h"
#include "providers/RongyuanHidProvider.h"
#include "providers/SonyHidProvider.h"
#include "providers/SteelSeriesHidProvider.h"
#include "providers/UsbWiredProvider.h"
#include "ui/DesktopWidgetWindow.h"
#include "ui/SettingsWindow.h"
#include "ui/TrayController.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QIcon>
#include <QPointer>
#ifndef Q_OS_WIN
#include <QSocketNotifier>
#endif
#include <QTimer>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace {

#ifdef Q_OS_WIN
void attachParentConsoleForCli() {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
#ifdef _MSC_VER
        FILE *fpOut = nullptr;
        FILE *fpErr = nullptr;
        freopen_s(&fpOut, "CONOUT$", "w", stdout);
        freopen_s(&fpErr, "CONOUT$", "w", stderr);
#else
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
#endif
        SetConsoleOutputCP(CP_UTF8);
    }
}

void installSignalHandlers(QCoreApplication &) {}

class InstanceLock {
public:
    ~InstanceLock() {
        release();
    }

    bool tryAcquire() {
        m_mutex = CreateMutexW(nullptr, TRUE, L"Local\\BatteryWidgetSingleInstanceMutex");
        if (!m_mutex) {
            return true;
        }
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(m_mutex);
            m_mutex = nullptr;
            return false;
        }
        return true;
    }

    void release() {
        if (m_mutex) {
            ReleaseMutex(m_mutex);
            CloseHandle(m_mutex);
            m_mutex = nullptr;
        }
    }

private:
    HANDLE m_mutex = nullptr;
};
#else
int g_sigPipe[2] = {-1, -1};

void posixSignalHandler(int) {
    const char byte = 1;
    if (g_sigPipe[0] >= 0) {
        [[maybe_unused]] ssize_t ignored = ::write(g_sigPipe[0], &byte, sizeof(byte));
    }
}

void installSignalHandlers(QCoreApplication &app) {
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_sigPipe) != 0) {
        return;
    }
    auto *notifier = new QSocketNotifier(g_sigPipe[1], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier, &app]() {
        notifier->setEnabled(false);
        char tmp = 0;
        [[maybe_unused]] ssize_t ignored = ::read(g_sigPipe[1], &tmp, sizeof(tmp));
        app.quit();
    });

    struct sigaction sa{};
    sa.sa_handler = posixSignalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
}

class InstanceLock {
public:
    ~InstanceLock() {
        release();
    }

    bool tryAcquire() {
        const QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
        const QString user = qEnvironmentVariable("USER", QStringLiteral("default"));
        const QString lockPath = !runtimeDir.isEmpty()
                                     ? (runtimeDir + QStringLiteral("/battery-widget.lock"))
                                     : (QStringLiteral("/tmp/battery-widget-") + user + QStringLiteral(".lock"));
        const QByteArray nativePath = QFile::encodeName(lockPath);
        m_fd = ::open(nativePath.constData(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (m_fd < 0) {
            return true; // Fail-open if filesystem is read-only
        }
        if (::flock(m_fd, LOCK_EX | LOCK_NB) != 0) {
            ::close(m_fd);
            m_fd = -1;
            return false;
        }
        return true;
    }

    void release() {
        if (m_fd >= 0) {
            ::flock(m_fd, LOCK_UN);
            ::close(m_fd);
            m_fd = -1;
        }
    }

private:
    int m_fd = -1;
};
#endif

QString stateToCliString(bw::DeviceState state) {
    switch (state) {
    case bw::DeviceState::Active:       return bw::trText("active", "активний");
    case bw::DeviceState::Charging:     return bw::trText("charging", "заряджається");
    case bw::DeviceState::Sleeping:     return bw::trText("sleeping", "спить");
    case bw::DeviceState::Disconnected: return bw::trText("disconnected", "відключено");
    }
    return bw::trText("unknown", "невідомо");
}

void printCliHelp() {
    std::printf(
        "BatteryWidget — desktop battery monitor for wireless and wired peripherals\n\n"
        "Usage:\n"
        "  battery-widget                  Launch the desktop widget\n"
        "  battery-widget --once           Check battery levels of all detected devices once and exit\n"
        "  battery-widget --probe          Alias for --once\n"
        "  battery-widget --once --debug   Probe with detailed HID protocol log on stderr\n"
        "  battery-widget -h, --help       Show this help message\n\n"
        "Environment variables:\n"
        "  BW_DEBUG=1                      Enable detailed HID logging (CLI and GUI)\n");
}

int runCliProbe(int argc, char *argv[], bool debug) {
    if (debug) {
        qputenv("BW_DEBUG", "1");
    }

    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("BatteryWidget"));
    app.setOrganizationName(QStringLiteral("BatteryWidget"));

    bw::ProfileRegistry profiles;
    const QString exeDir = QCoreApplication::applicationDirPath();
    profiles.loadFromDirectories({
        QStringLiteral(":/profiles"),
        exeDir + QStringLiteral("/../share/battery-widget/profiles"),
        exeDir + QStringLiteral("/profiles"),
        bw::ProfileRegistry::userProfilesDir(),
    });

#ifdef Q_OS_WIN
    std::shared_ptr<bw::IHidTransport> hidTransport = std::make_shared<bw::WindowsHidTransport>();
#else
    std::shared_ptr<bw::IHidTransport> hidTransport = std::make_shared<bw::LinuxHidTransport>();
#endif
    if (debug) {
        const auto nodes = hidTransport->enumerateNodes();
#ifdef Q_OS_WIN
        std::fprintf(stderr, "[probe] found %d HID nodes:\n", static_cast<int>(nodes.size()));
#else
        std::fprintf(stderr, "[probe] found %d /dev/hidraw nodes:\n", static_cast<int>(nodes.size()));
#endif
        for (const auto &n : nodes) {
            std::fprintf(stderr, "  %s  %04x:%04x  [%s]  up=%04x:%04x in=%u out=%u feat=%u desc=%dB  \"%s\"\n",
                         n.devPath.toUtf8().constData(),
                         n.vendorId,
                         n.productId,
                         n.readableWritable ? (n.featureOnly ? "feat" : "rw") : "NO-PERM",
                         static_cast<unsigned>(n.usagePage),
                         static_cast<unsigned>(n.usage),
                         static_cast<unsigned>(n.inputReportLen),
                         static_cast<unsigned>(n.outputReportLen),
                         static_cast<unsigned>(n.featureReportLen),
                         static_cast<int>(n.reportDescriptor.size()),
                         n.hidName.toUtf8().constData());
        }
    }

    const std::vector<std::shared_ptr<bw::IDeviceProvider>> providers{
        std::make_shared<bw::CompxHidProvider>(profiles, hidTransport),
        std::make_shared<bw::LogitechHidppProvider>(hidTransport),
        std::make_shared<bw::RazerHidProvider>(hidTransport),
        std::make_shared<bw::HyperXHidProvider>(hidTransport),
        std::make_shared<bw::SteelSeriesHidProvider>(hidTransport),
        std::make_shared<bw::CorsairHidProvider>(hidTransport),
        std::make_shared<bw::AsusRogHidProvider>(hidTransport),
        std::make_shared<bw::GloriousEndgameHidProvider>(hidTransport),
        std::make_shared<bw::SonyHidProvider>(hidTransport),
        std::make_shared<bw::AuroraHidProvider>(hidTransport),
        std::make_shared<bw::KeychronHidProvider>(hidTransport),
        std::make_shared<bw::RongyuanHidProvider>(hidTransport),
        std::make_shared<bw::MchoseHidProvider>(hidTransport),
        std::make_shared<bw::HidTemplateProvider>(profiles, hidTransport),
#ifdef Q_OS_WIN
        std::make_shared<bw::WindowsPowerProvider>(),
#else
        std::make_shared<bw::UPowerProvider>(),
#endif
    };

    int foundCount = 0;
    int okCount = 0;

    for (const auto &prov : providers) {
        const QList<bw::DiscoveredDevice> devices = prov->discover();
        for (const bw::DiscoveredDevice &dev : devices) {
            ++foundCount;
            if (dev.permissionDenied) {
                std::printf("%s [%s | %s]: PERMISSION DENIED\n",
                            dev.defaultName.toUtf8().constData(),
                            dev.provider.toUtf8().constData(),
                            dev.sourceId.toUtf8().constData());
                if (!dev.permissionHint.isEmpty()) {
                    std::printf("  %s\n", dev.permissionHint.toUtf8().constData());
                }
                continue;
            }

            const auto reading = prov->pollDevice(dev.sourceId, true);
            std::optional<int> pct = dev.batteryPercent;
            std::optional<int> mv;
            std::optional<int> hz;
            std::optional<int> dpiX;
            bw::DeviceState state = dev.connected ? bw::DeviceState::Active : bw::DeviceState::Disconnected;
            if (reading.has_value()) {
                state = reading->state;
                if (reading->batteryPercent.has_value()) {
                    pct = reading->batteryPercent;
                }
                mv = reading->voltageMv;
                hz = reading->pollingRateHz;
                dpiX = reading->activeDpiX;
            }

            QStringList details;
            if (pct.has_value()) {
                ++okCount;
                QString batt = QStringLiteral("%1%").arg(*pct);
                if (mv.has_value()) {
                    batt += QStringLiteral(" (%1 mV)").arg(*mv);
                }
                details.append(batt);
            } else {
                details.append(bw::trText("no data", "немає даних"));
            }
            details.append(stateToCliString(state));
            if (hz.has_value() && *hz > 0) {
                details.append(QStringLiteral("%1 Hz").arg(*hz));
            }
            if (dpiX.has_value() && *dpiX > 0) {
                details.append(QStringLiteral("%1 DPI").arg(*dpiX));
            }

            std::printf("%s [%s | %s]: %s\n",
                        dev.defaultName.toUtf8().constData(),
                        dev.provider.toUtf8().constData(),
                        dev.sourceId.toUtf8().constData(),
                        details.join(QStringLiteral(" · ")).toUtf8().constData());
        }
    }

    if (foundCount == 0) {
        std::printf("No supported wireless devices found.\n");
#ifdef Q_OS_WIN
        std::printf("Tip: run with --debug to inspect all HID nodes.\n");
#else
        std::printf("Tip: run with --debug to inspect all /dev/hidraw nodes.\n");
#endif
        return 1;
    }
    return okCount > 0 ? 0 : 1;
}

} // namespace

int main(int argc, char *argv[]) {
    bool cliHelp = false;
    bool cliOnce = false;
    bool cliDebug = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            cliHelp = true;
        } else if (std::strcmp(argv[i], "--once") == 0 || std::strcmp(argv[i], "--probe") == 0) {
            cliOnce = true;
        } else if (std::strcmp(argv[i], "--debug") == 0) {
            cliDebug = true;
        }
    }
#ifdef Q_OS_WIN
    if (cliHelp || cliOnce || cliDebug) {
        attachParentConsoleForCli();
    }
#endif
    if (cliHelp) {
        printCliHelp();
        return 0;
    }
    if (cliOnce) {
        return runCliProbe(argc, argv, cliDebug);
    }
    if (cliDebug) {
        qputenv("BW_DEBUG", "1");
    }

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("BatteryWidget"));
    app.setOrganizationName(QStringLiteral("BatteryWidget"));
#ifndef Q_OS_WIN
    app.setDesktopFileName(QStringLiteral("battery-widget"));
#endif
    QIcon appIcon;
    appIcon.addFile(QStringLiteral(":/icons/app-icon-32.png"), QSize(32, 32));
    appIcon.addFile(QStringLiteral(":/icons/app-icon-64.png"), QSize(64, 64));
    appIcon.addFile(QStringLiteral(":/icons/app-icon-128.png"), QSize(128, 128));
    appIcon.addFile(QStringLiteral(":/icons/app-icon-256.png"), QSize(256, 256));
    app.setWindowIcon(appIcon);
    QFont appFont = app.font();
    appFont.setFamilies({
        QStringLiteral("JetBrainsMono Nerd Font"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("Consolas"),
        QStringLiteral("monospace"),
    });
    app.setFont(appFont);
    app.setQuitOnLastWindowClosed(false);

    InstanceLock instanceLock;
    if (!instanceLock.tryAcquire()) {
        qInfo("BatteryWidget is already running.");
        return 0;
    }

    installSignalHandlers(app);

    // Load device profiles: embedded built-in -> installed share -> local exe dir -> user overrides
    bw::ProfileRegistry profiles;
    const QString exeDir = QCoreApplication::applicationDirPath();
    profiles.loadFromDirectories({
        QStringLiteral(":/profiles"),
        exeDir + QStringLiteral("/../share/battery-widget/profiles"),
        exeDir + QStringLiteral("/profiles"),
        bw::ProfileRegistry::userProfilesDir(),
    });

    auto configStore = std::make_shared<bw::ConfigStore>(bw::ConfigStore::defaultConfigPath());
    auto cycleTracker = std::make_shared<bw::DischargeCycleTracker>(bw::ConfigStore::defaultStatePath());
#ifdef Q_OS_WIN
    std::shared_ptr<bw::IHidTransport> hidTransport = std::make_shared<bw::WindowsHidTransport>();
#else
    std::shared_ptr<bw::IHidTransport> hidTransport = std::make_shared<bw::LinuxHidTransport>();
#endif

    auto compxProvider = std::make_shared<bw::CompxHidProvider>(profiles, hidTransport);
    auto logitechProvider = std::make_shared<bw::LogitechHidppProvider>(hidTransport);
    auto razerProvider = std::make_shared<bw::RazerHidProvider>(hidTransport);
    auto hyperxProvider = std::make_shared<bw::HyperXHidProvider>(hidTransport);
    auto steelseriesProvider = std::make_shared<bw::SteelSeriesHidProvider>(hidTransport);
    auto corsairProvider = std::make_shared<bw::CorsairHidProvider>(hidTransport);
    auto asusRogProvider = std::make_shared<bw::AsusRogHidProvider>(hidTransport);
    auto gloriousEggProvider = std::make_shared<bw::GloriousEndgameHidProvider>(hidTransport);
    auto sonyProvider = std::make_shared<bw::SonyHidProvider>(hidTransport);
    auto auroraProvider = std::make_shared<bw::AuroraHidProvider>(hidTransport);
    auto keychronProvider = std::make_shared<bw::KeychronHidProvider>(hidTransport);
    auto rongyuanProvider = std::make_shared<bw::RongyuanHidProvider>(hidTransport);
    auto mchoseProvider = std::make_shared<bw::MchoseHidProvider>(hidTransport);
    auto templateProvider = std::make_shared<bw::HidTemplateProvider>(profiles, hidTransport);
#ifdef Q_OS_WIN
    std::shared_ptr<bw::IDeviceProvider> systemPowerProvider = std::make_shared<bw::WindowsPowerProvider>();
#else
    std::shared_ptr<bw::IDeviceProvider> systemPowerProvider = std::make_shared<bw::UPowerProvider>();
#endif
    auto usbWiredProvider = std::make_shared<bw::UsbWiredProvider>(profiles);

    bw::DeviceManager deviceManager(configStore, cycleTracker,
                                    {compxProvider, logitechProvider, razerProvider, hyperxProvider,
                                     steelseriesProvider, corsairProvider, asusRogProvider,
                                     gloriousEggProvider, sonyProvider,
                                     auroraProvider, keychronProvider, rongyuanProvider,
                                     mchoseProvider, templateProvider, systemPowerProvider,
                                     usbWiredProvider});
    deviceManager.initialize();

    bw::ThemeEngine themeEngine;
    themeEngine.setAppearance(deviceManager.appearance());
    themeEngine.setPerformanceSettings(
        deviceManager.liveWallpaperFpsLimit(),
        deviceManager.liveWallpaperPaused(),
        deviceManager.pauseLiveOnFullscreen());
    QObject::connect(&deviceManager, &bw::DeviceManager::appearanceChanged, &themeEngine, [&]() {
        themeEngine.setAppearance(deviceManager.appearance());
    });
    QObject::connect(&deviceManager, &bw::DeviceManager::performanceSettingsChanged, &themeEngine, [&]() {
        themeEngine.setPerformanceSettings(
            deviceManager.liveWallpaperFpsLimit(),
            deviceManager.liveWallpaperPaused(),
            deviceManager.pauseLiveOnFullscreen());
    });

    bw::DesktopWidgetWindow desktopWindow(&deviceManager, &themeEngine);
    bw::TrayController tray(&deviceManager, &themeEngine);
    bw::ProfileAutoSwitcher autoSwitcher(&deviceManager);
    QObject::connect(&autoSwitcher, &bw::ProfileAutoSwitcher::profileAutoSwitched,
                     &tray, &bw::TrayController::showProfileAutoSwitched);

    QPointer<bw::SettingsWindow> settingsWin;
    auto openSettingsSection = [&](int sectionIndex) {
        if (!settingsWin) {
            settingsWin = new bw::SettingsWindow(&deviceManager, &themeEngine);
            settingsWin->setAttribute(Qt::WA_DeleteOnClose, true);
            QObject::connect(settingsWin, &QObject::destroyed, &app, [&app]() {
#ifdef __GLIBC__
                QTimer::singleShot(150, &app, []() { ::malloc_trim(0); });
#else
                Q_UNUSED(app);
#endif
            });
        }
        settingsWin->refreshLists();
        settingsWin->openSection(sectionIndex);
        settingsWin->show();
        settingsWin->raise();
        settingsWin->activateWindow();
    };

    QObject::connect(&bw::I18n::instance(), &bw::I18n::languageChanged, &app, [&]() {
        if (!settingsWin) {
            return;
        }
        const QRect geom = settingsWin->geometry();
        const int section = settingsWin->currentSection();
        const bool wasVisible = settingsWin->isVisible();
        QTimer::singleShot(0, &app, [&, geom, section, wasVisible]() {
            if (settingsWin) {
                settingsWin->close();
                settingsWin->deleteLater();
                settingsWin.clear();
            }
            if (wasVisible) {
                openSettingsSection(section);
                if (settingsWin && geom.isValid()) {
                    settingsWin->setGeometry(geom);
                }
            }
        });
    });

    QObject::connect(&tray, &bw::TrayController::settingsRequested, &app, [&](int section) { openSettingsSection(section); });
    QObject::connect(&tray, &bw::TrayController::toggleVisibilityRequested, &app, [&]() {
        deviceManager.setWidgetVisible(!deviceManager.widgetVisible());
    });
    QObject::connect(&desktopWindow, &bw::DesktopWidgetWindow::settingsRequested, &app, [&](int section) { openSettingsSection(section); });
    QObject::connect(&desktopWindow, &bw::DesktopWidgetWindow::hideWidgetRequested, &app, [&]() {
        deviceManager.setWidgetVisible(false);
    });
    QObject::connect(&desktopWindow, &bw::DesktopWidgetWindow::addDeviceRequested, &app, [&]() {
        openSettingsSection(bw::SettingsWindow::SectionDevices);
        if (settingsWin) settingsWin->openAddDeviceSubView();
    });
    QObject::connect(&desktopWindow, &bw::DesktopWidgetWindow::appearanceRequested, &app, [&]() {
        openSettingsSection(bw::SettingsWindow::SectionAppearance);
    });
    QObject::connect(&desktopWindow, &bw::DesktopWidgetWindow::profilesRequested, &app, [&]() {
        openSettingsSection(bw::SettingsWindow::SectionProfiles);
    });
    QObject::connect(&tray, &bw::TrayController::quitRequested, &app, &QCoreApplication::quit);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, [&]() {
        autoSwitcher.stop();
        desktopWindow.close();
        deviceManager.shutdown();
    });

    if (deviceManager.widgetVisible()) {
        desktopWindow.show();
    } else {
        themeEngine.setWidgetVisible(false);
    }
    tray.show();
    autoSwitcher.start();

    return app.exec();
}
