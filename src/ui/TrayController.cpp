#include "ui/TrayController.h"

#include <QIcon>

namespace bw {

TrayController::TrayController(DeviceManager *deviceManager, QObject *parent)
    : QObject(parent),
      m_deviceManager(deviceManager),
      m_tray(std::make_unique<QSystemTrayIcon>(this)),
      m_menu(std::make_unique<QMenu>()) {
    m_tray->setIcon(QIcon(QStringLiteral(":/icons/tray.svg")));

    QAction *addAct = m_menu->addAction(QStringLiteral("Додати девайс…"));
    connect(addAct, &QAction::triggered, this, &TrayController::addDeviceRequested);

    m_menu->addSeparator();

    QAction *quitAct = m_menu->addAction(QStringLiteral("Вийти"));
    connect(quitAct, &QAction::triggered, this, &TrayController::quitRequested);

    m_tray->setContextMenu(m_menu.get());
    connect(m_deviceManager, &DeviceManager::traySummaryChanged, this, &TrayController::updateTooltip);
    updateTooltip();
}

void TrayController::show() {
    m_tray->show();
}

void TrayController::updateTooltip() {
    m_tray->setToolTip(m_deviceManager->traySummary());
}

} // namespace bw
