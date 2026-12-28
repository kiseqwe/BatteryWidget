#pragma once

#include "core/DeviceManager.h"

#include <QMap>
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
    void showProfileAutoSwitched(const QString &profileName, const QString &reason);

signals:
    void addDeviceRequested();
    void appearanceRequested();
    void profilesRequested();
    void quitRequested();

private slots:
    void updateTooltip();
    void syncModeActions();
    void syncLayoutAndScaleActions();
    void syncLockAction();
    void rebuildProfilesMenu();
    void rebuildTrayIconMenu();
    void updateTrayIcon();

private:
    QIcon renderRingTrayIcon(int percent,
                             bool hasBattery,
                             bool isCharging,
                             bool isSleeping,
                             bool isDisconnected) const;

    DeviceManager *m_deviceManager = nullptr;
    std::unique_ptr<QSystemTrayIcon> m_tray;
    std::unique_ptr<QMenu> m_menu;
    QMenu *m_profilesMenu = nullptr;
    QMenu *m_trayIconMenu = nullptr;
    QMenu *m_scaleMenu = nullptr;
    QAction *m_detailedAction = nullptr;
    QAction *m_minimalAction = nullptr;
    QMap<QString, QAction *> m_layoutActions;
    QMap<int, QAction *> m_scaleActions;
    QAction *m_lockAction = nullptr;
    QIcon m_defaultIcon;
    QString m_lastIconKey;
};

} // namespace bw
