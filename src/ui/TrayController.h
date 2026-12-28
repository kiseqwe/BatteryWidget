#pragma once

#include "core/DeviceManager.h"

#include <QMenu>
#include <QObject>
#include <QSystemTrayIcon>
#include <memory>

namespace bw {

class TrayController : public QObject {
    Q_OBJECT
public:
    explicit TrayController(DeviceManager *deviceManager, QObject *parent = nullptr);
    ~TrayController() override = default;

    void show();

signals:
    void addDeviceRequested();
    void appearanceRequested();
    void profilesRequested();
    void quitRequested();

private slots:
    void updateTooltip();
    void syncModeActions();
    void rebuildProfilesMenu();

private:
    DeviceManager *m_deviceManager = nullptr;
    std::unique_ptr<QSystemTrayIcon> m_tray;
    std::unique_ptr<QMenu> m_menu;
    QMenu *m_profilesMenu = nullptr;
    QAction *m_detailedAction = nullptr;
    QAction *m_minimalAction = nullptr;
};

} // namespace bw
