#include "ui/TrayController.h"

#include "core/UserProfileStore.h"

#include <QActionGroup>
#include <QIcon>

namespace bw {

TrayController::TrayController(DeviceManager *deviceManager, QObject *parent)
    : QObject(parent),
      m_deviceManager(deviceManager),
      m_tray(std::make_unique<QSystemTrayIcon>(this)),
      m_menu(std::make_unique<QMenu>()) {
    QIcon trayIcon;
    trayIcon.addFile(QStringLiteral(":/icons/app-icon-32.png"), QSize(32, 32));
    trayIcon.addFile(QStringLiteral(":/icons/app-icon-64.png"), QSize(64, 64));
    trayIcon.addFile(QStringLiteral(":/icons/app-icon-128.png"), QSize(128, 128));
    m_tray->setIcon(trayIcon);

    QMenu *modeMenu = m_menu->addMenu(QStringLiteral("Вигляд"));
    auto *modeGroup = new QActionGroup(modeMenu);
    modeGroup->setExclusive(true);

    m_detailedAction = modeMenu->addAction(QStringLiteral("Детальний"));
    m_detailedAction->setCheckable(true);
    modeGroup->addAction(m_detailedAction);
    connect(m_detailedAction, &QAction::triggered, this, [this]() {
        m_deviceManager->setMinimalMode(false);
    });

    m_minimalAction = modeMenu->addAction(QStringLiteral("Мінімалізм"));
    m_minimalAction->setCheckable(true);
    modeGroup->addAction(m_minimalAction);
    connect(m_minimalAction, &QAction::triggered, this, [this]() {
        m_deviceManager->setMinimalMode(true);
    });

    QAction *refreshAct = m_menu->addAction(QStringLiteral("Оновити зараз"));
    connect(refreshAct, &QAction::triggered, this, [this]() {
        if (m_deviceManager) {
            m_deviceManager->triggerPollNow(true);
        }
    });

    QAction *addAct = m_menu->addAction(QStringLiteral("Девайси…"));
    connect(addAct, &QAction::triggered, this, &TrayController::addDeviceRequested);

    QAction *appearAct = m_menu->addAction(QStringLiteral("Вигляд і тема…"));
    connect(appearAct, &QAction::triggered, this, &TrayController::appearanceRequested);

    m_profilesMenu = m_menu->addMenu(QStringLiteral("Профілі"));
    connect(m_profilesMenu, &QMenu::aboutToShow, this, &TrayController::rebuildProfilesMenu);
    connect(m_menu.get(), &QMenu::aboutToShow, this, &TrayController::rebuildProfilesMenu);
    rebuildProfilesMenu();

    m_menu->addSeparator();

    QAction *quitAct = m_menu->addAction(QStringLiteral("Вийти"));
    connect(quitAct, &QAction::triggered, this, &TrayController::quitRequested);

    m_tray->setContextMenu(m_menu.get());
    connect(m_deviceManager, &DeviceManager::traySummaryChanged, this, &TrayController::updateTooltip);
    connect(m_deviceManager, &DeviceManager::minimalModeChanged, this, &TrayController::syncModeActions);
    connect(m_deviceManager, &DeviceManager::hubLaunchFailed, this, [this](const QString &message) {
        if (m_tray) {
            m_tray->showMessage(QStringLiteral("BatteryWidget"), message, QSystemTrayIcon::Warning, 5000);
        }
    });
    syncModeActions();
    updateTooltip();
}

void TrayController::show() {
    m_tray->show();
}

void TrayController::updateTooltip() {
    m_tray->setToolTip(m_deviceManager->traySummary());
}

void TrayController::syncModeActions() {
    const bool minimal = m_deviceManager->minimalMode();
    if (m_detailedAction) {
        m_detailedAction->setChecked(!minimal);
    }
    if (m_minimalAction) {
        m_minimalAction->setChecked(minimal);
    }
}

void TrayController::rebuildProfilesMenu() {
    if (!m_profilesMenu) {
        return;
    }
    m_profilesMenu->clear();
    const UserProfileStore store;
    const QList<UserConfigProfile> profiles = store.listProfiles();
    for (const UserConfigProfile &prof : profiles) {
        QAction *act = m_profilesMenu->addAction(
            QStringLiteral("%1 (%2 дев.)").arg(prof.name).arg(prof.devices.size()));
        connect(act, &QAction::triggered, this, [this, prof]() {
            if (m_deviceManager) {
                m_deviceManager->applyUserProfile(prof);
            }
        });
    }
    if (!profiles.isEmpty()) {
        m_profilesMenu->addSeparator();
    }
    QAction *manageAct = m_profilesMenu->addAction(QStringLiteral("Керувати профілями…"));
    connect(manageAct, &QAction::triggered, this, &TrayController::profilesRequested);
}

} // namespace bw
