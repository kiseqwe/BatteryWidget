#pragma once

#include "core/DeviceManager.h"
#include "core/ThemeEngine.h"

#include <QMenu>
#include <QObject>
#include <QSystemTrayIcon>
#include <memory>

namespace bw {

class TrayController : public QObject {
    Q_OBJECT
public:
    explicit TrayController(DeviceManager *deviceManager,
                            ThemeEngine *themeEngine,
                            QObject *parent = nullptr);
    ~TrayController() override = default;

    void show();
    void showProfileAutoSwitched(const QString &profileName, const QString &reason);

signals:
    void settingsRequested(int sectionIndex);
    void toggleVisibilityRequested();
    void quitRequested();

private slots:
    void retranslateUi();
    void updateTooltip();
    void updateStatusHeader();
    void syncVisibilityAction();
    void syncLiveWallpaperAction();
    void rebuildProfilesMenu();
    void updateTrayIcon();

private:
    QIcon renderRingTrayIcon(int percent,
                             bool hasBattery,
                             bool isCharging,
                             bool isSleeping,
                             bool isDisconnected) const;

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_themeEngine = nullptr;
    std::unique_ptr<QSystemTrayIcon> m_tray;
    std::unique_ptr<QMenu> m_menu;
    QAction *m_statusHeaderAction = nullptr;
    QAction *m_toggleVisibleAction = nullptr;
    QAction *m_livePauseAction = nullptr;
    QAction *m_refreshAction = nullptr;
    QMenu *m_profilesMenu = nullptr;
    QAction *m_profilesMenuAction = nullptr;
    QAction *m_settingsAction = nullptr;
    QAction *m_quitAction = nullptr;
    QIcon m_defaultIcon;
    QString m_lastIconKey;
};

} // namespace bw
