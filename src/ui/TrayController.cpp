#include "ui/TrayController.h"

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

} // namespace bw
