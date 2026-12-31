#include "ui/TrayController.h"

#include "core/I18n.h"
#include "core/UserProfileStore.h"

#include <QFont>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <algorithm>
#include <cmath>

namespace bw {

TrayController::TrayController(DeviceManager *deviceManager,
                               ThemeEngine *themeEngine,
                               QObject *parent)
    : QObject(parent),
      m_deviceManager(deviceManager),
      m_themeEngine(themeEngine),
      m_tray(std::make_unique<QSystemTrayIcon>(this)),
      m_menu(std::make_unique<QMenu>()) {
    m_defaultIcon.addFile(QStringLiteral(":/icons/app-icon-32.png"), QSize(32, 32));
    m_defaultIcon.addFile(QStringLiteral(":/icons/app-icon-64.png"), QSize(64, 64));
    m_defaultIcon.addFile(QStringLiteral(":/icons/app-icon-128.png"), QSize(128, 128));
    m_tray->setIcon(m_defaultIcon);

    // 1. Disabled status header
    m_statusHeaderAction = m_menu->addAction(QStringLiteral("BatteryWidget"));
    m_statusHeaderAction->setEnabled(false);
    m_menu->addSeparator();

    // 2. Show / Hide widget
    m_toggleVisibleAction = m_menu->addAction(trText("Hide widget", "Сховати віджет"));
    connect(m_toggleVisibleAction, &QAction::triggered, this, &TrayController::toggleVisibilityRequested);

    // 3. Windows-only Live Wallpaper Pause / Resume (hidden when static or on Linux/KWin)
    m_livePauseAction = m_menu->addAction(trText("Pause live wallpaper", "Пауза живих шпалер"));
    connect(m_livePauseAction, &QAction::triggered, this, [this]() {
        if (m_deviceManager) {
            m_deviceManager->setLiveWallpaperPaused(!m_deviceManager->liveWallpaperPaused());
        }
    });
#ifndef Q_OS_WIN
    m_livePauseAction->setVisible(false);
#endif

    // 4. Refresh battery readings now
    m_refreshAction = m_menu->addAction(trText("Refresh battery", "Оновити заряд"));
    connect(m_refreshAction, &QAction::triggered, this, [this]() {
        if (m_deviceManager) {
            m_deviceManager->triggerPollNow(true);
        }
    });

    // 5. Compact Profiles submenu (shown only when saved profiles exist)
    m_profilesMenu = new QMenu(trText("Profiles", "Профілі"), m_menu.get());
    m_profilesMenuAction = m_menu->addMenu(m_profilesMenu);
    connect(m_profilesMenu, &QMenu::aboutToShow, this, &TrayController::rebuildProfilesMenu);
    connect(m_menu.get(), &QMenu::aboutToShow, this, [this]() {
        updateStatusHeader();
        syncVisibilityAction();
        syncLiveWallpaperAction();
        rebuildProfilesMenu();
    });

    // 6. Open unified Settings window
    m_settingsAction = m_menu->addAction(trText("Settings", "Налаштування"));
    connect(m_settingsAction, &QAction::triggered, this, [this]() {
        emit settingsRequested(0);
    });

    m_menu->addSeparator();

    // 7. Quit
    m_quitAction = m_menu->addAction(trText("Quit", "Вийти"));
    connect(m_quitAction, &QAction::triggered, this, &TrayController::quitRequested);

    m_tray->setContextMenu(m_menu.get());
    connect(m_tray.get(), &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
#ifdef Q_OS_WIN
        if (reason == QSystemTrayIcon::Trigger) {
            emit toggleVisibilityRequested();
        }
#else
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            emit toggleVisibilityRequested();
        }
#endif
    });

    if (m_deviceManager) {
        connect(m_deviceManager, &DeviceManager::traySummaryChanged, this, &TrayController::updateTooltip);
        connect(m_deviceManager, &DeviceManager::traySummaryChanged, this, &TrayController::updateTrayIcon);
        connect(m_deviceManager, &DeviceManager::traySummaryChanged, this, &TrayController::updateStatusHeader);
        connect(m_deviceManager, &DeviceManager::trayIconConfigChanged, this, &TrayController::updateTrayIcon);
        connect(m_deviceManager, &DeviceManager::countChanged, this, &TrayController::updateTrayIcon);
        connect(m_deviceManager, &DeviceManager::countChanged, this, &TrayController::updateStatusHeader);
        connect(m_deviceManager, &DeviceManager::widgetVisibleChanged, this, &TrayController::syncVisibilityAction);
        connect(m_deviceManager, &DeviceManager::performanceSettingsChanged, this, &TrayController::syncLiveWallpaperAction);
        connect(m_deviceManager, &DeviceManager::profilesChanged, this, &TrayController::rebuildProfilesMenu);
        connect(m_deviceManager, &DeviceManager::hubLaunchFailed, this, [this](const QString &message) {
            if (m_tray) {
                m_tray->showMessage(QStringLiteral("BatteryWidget"), message, QSystemTrayIcon::Warning, 5000);
            }
        });
    }
    if (m_themeEngine) {
        connect(m_themeEngine, &ThemeEngine::themeChanged, this, &TrayController::syncLiveWallpaperAction);
        connect(m_themeEngine, &ThemeEngine::liveCaptureStatusChanged, this, &TrayController::syncLiveWallpaperAction);
    }
    connect(&I18n::instance(), &I18n::languageChanged, this, &TrayController::retranslateUi);

    retranslateUi();
    updateTrayIcon();
}

void TrayController::retranslateUi() {
    if (m_refreshAction) {
        m_refreshAction->setText(trText("Refresh battery", "Оновити заряд"));
    }
    if (m_profilesMenu) {
        m_profilesMenu->setTitle(trText("Profiles", "Профілі"));
    }
    if (m_settingsAction) {
        m_settingsAction->setText(trText("Settings", "Налаштування"));
    }
    if (m_quitAction) {
        m_quitAction->setText(trText("Quit", "Вийти"));
    }
    updateTooltip();
    updateStatusHeader();
    syncVisibilityAction();
    syncLiveWallpaperAction();
    rebuildProfilesMenu();
}

void TrayController::show() {
    m_tray->show();
}

void TrayController::showProfileAutoSwitched(const QString &profileName, const QString &reason) {
    if (!m_tray) {
        return;
    }
    const QString title = trText("Profile: %1", "Профіль: %1").arg(profileName);
    const QString body = reason.isEmpty()
                             ? trText("Switched profile automatically", "Автоматично перемкнено профіль")
                             : trText("Auto-switch · %1", "Автоперемикання · %1").arg(reason);
    m_tray->showMessage(title, body, QSystemTrayIcon::Information, 3500);
}

void TrayController::updateTooltip() {
    if (m_deviceManager) {
        m_tray->setToolTip(m_deviceManager->traySummary());
    }
}

void TrayController::updateStatusHeader() {
    if (!m_statusHeaderAction || !m_deviceManager) {
        return;
    }
    const int count = m_deviceManager->rowCount();
    if (count == 0) {
        m_statusHeaderAction->setText(trText("BatteryWidget · No devices", "BatteryWidget · Немає пристроїв"));
        return;
    }
    if (count == 1) {
        const QModelIndex idx = m_deviceManager->index(0, 0);
        const QString name = m_deviceManager->data(idx, DeviceManager::NameRole).toString();
        const bool hasBat = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
        const int pct = m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt();
        m_statusHeaderAction->setText(
            hasBat ? QStringLiteral("%1 · %2%").arg(name).arg(pct) : name);
        return;
    }
    m_statusHeaderAction->setText(QStringLiteral("BatteryWidget · %1").arg(trDevicesCount(count)));
}

void TrayController::syncVisibilityAction() {
    if (!m_toggleVisibleAction || !m_deviceManager) {
        return;
    }
    const bool visible = m_deviceManager->widgetVisible();
    m_toggleVisibleAction->setText(
        visible ? trText("Hide widget", "Сховати віджет") : trText("Show widget", "Показати віджет"));
}

void TrayController::syncLiveWallpaperAction() {
    if (!m_livePauseAction) {
        return;
    }
#ifdef Q_OS_WIN
    const bool paused = m_deviceManager && m_deviceManager->liveWallpaperPaused();
    const bool isLive = m_themeEngine && m_themeEngine->isLiveWallpaper();
    m_livePauseAction->setVisible(isLive || paused);
    m_livePauseAction->setText(
        paused ? trText("Resume live wallpaper", "Відновити живі шпалери")
               : trText("Pause live wallpaper", "Пауза живих шпалер"));
#else
    m_livePauseAction->setVisible(false);
#endif
}

void TrayController::rebuildProfilesMenu() {
    if (!m_profilesMenu || !m_profilesMenuAction) {
        return;
    }
    m_profilesMenu->clear();
    const UserProfileStore store;
    const QList<UserConfigProfile> profiles = store.listProfiles();
    if (profiles.isEmpty()) {
        m_profilesMenuAction->setVisible(false);
        return;
    }
    m_profilesMenuAction->setVisible(true);

    const QString activeId = m_deviceManager ? m_deviceManager->activeProfileId() : QString();
    for (const UserConfigProfile &prof : profiles) {
        QString label = QStringLiteral("%1 (%2)").arg(prof.name).arg(prof.devices.size());
        if (prof.autoSwitch.enabled && prof.autoSwitch.hasTriggers()) {
            label += trText(" · Auto", " · Авто");
        }
        QAction *act = m_profilesMenu->addAction(label);
        act->setCheckable(true);
        act->setChecked(!activeId.isEmpty() && prof.id == activeId);
        connect(act, &QAction::triggered, this, [this, prof]() {
            if (m_deviceManager) {
                m_deviceManager->applyUserProfile(prof, /*manual=*/true);
            }
        });
    }

    m_profilesMenu->addSeparator();
    QAction *autoAct = m_profilesMenu->addAction(trText("Auto-switch", "Автоперемикання"));
    autoAct->setCheckable(true);
    autoAct->setChecked(m_deviceManager && m_deviceManager->autoSwitchProfiles());
    connect(autoAct, &QAction::toggled, this, [this](bool checked) {
        if (m_deviceManager) {
            m_deviceManager->setAutoSwitchProfiles(checked);
        }
    });
}

void TrayController::updateTrayIcon() {
    if (!m_tray || !m_deviceManager) {
        return;
    }

    const QString mode = m_deviceManager->trayIconMode();
    if (mode == QLatin1String("default")) {
        const QString key = QStringLiteral("default");
        if (key != m_lastIconKey) {
            m_lastIconKey = key;
            m_tray->setIcon(m_defaultIcon);
        }
        return;
    }

    int targetRow = -1;
    const int count = m_deviceManager->rowCount();
    if (mode == QLatin1String("device")) {
        const QString targetId = m_deviceManager->trayDeviceId();
        for (int i = 0; i < count; ++i) {
            const QModelIndex idx = m_deviceManager->index(i, 0);
            if (!m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool() &&
                m_deviceManager->data(idx, DeviceManager::IdRole).toString() == targetId) {
                targetRow = i;
                break;
            }
        }
    } else {
        int bestPct = 101;
        bool bestActive = false;
        for (int i = 0; i < count; ++i) {
            const QModelIndex idx = m_deviceManager->index(i, 0);
            if (m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool()) {
                continue;
            }
            const bool hasBat = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
            if (!hasBat) {
                continue;
            }
            const int pct = m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt();
            const bool active = !m_deviceManager->data(idx, DeviceManager::IsDisconnectedRole).toBool();
            if (targetRow < 0 || (active && !bestActive) || (active == bestActive && pct < bestPct)) {
                targetRow = i;
                bestPct = pct;
                bestActive = active;
            }
        }
    }

    if (targetRow < 0) {
        const QString key = QStringLiteral("none");
        if (key != m_lastIconKey) {
            m_lastIconKey = key;
            m_tray->setIcon(renderRingTrayIcon(0, false, false, false, true));
        }
        return;
    }

    const QModelIndex idx = m_deviceManager->index(targetRow, 0);
    const int pct = std::clamp(m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt(), 0, 100);
    const bool hasBat = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
    const bool charging = m_deviceManager->data(idx, DeviceManager::IsChargingRole).toBool();
    const bool sleeping = m_deviceManager->data(idx, DeviceManager::IsSleepingRole).toBool();
    const bool disconnected = m_deviceManager->data(idx, DeviceManager::IsDisconnectedRole).toBool();

    const QString key = QStringLiteral("ring|%1|%2|%3|%4|%5")
                            .arg(pct)
                            .arg(hasBat ? 1 : 0)
                            .arg(charging ? 1 : 0)
                            .arg(sleeping ? 1 : 0)
                            .arg(disconnected ? 1 : 0);
    if (key == m_lastIconKey) {
        return;
    }
    m_lastIconKey = key;
    m_tray->setIcon(renderRingTrayIcon(pct, hasBat, charging, sleeping, disconnected));
}

QIcon TrayController::renderRingTrayIcon(int percent,
                                         bool hasBattery,
                                         bool isCharging,
                                         bool isSleeping,
                                         bool isDisconnected) const {
    QIcon icon;
    const QColor bgColor(18, 22, 28, 232);
    const QColor trackColor(255, 255, 255, 52);

    QColor arcColor;
    if (!hasBattery || isDisconnected) {
        arcColor = QColor(148, 163, 184, 150);
    } else if (isCharging) {
        arcColor = QColor(0x62, 0xb8, 0x7e);
    } else if (percent > 30) {
        arcColor = QColor(0xe6, 0xeb, 0xf2);
    } else if (percent > 15) {
        arcColor = QColor(0xe0, 0xa4, 0x3b);
    } else {
        arcColor = QColor(0xe0, 0x5d, 0x56);
    }

    QColor textColor;
    if (!hasBattery || isDisconnected) {
        textColor = QColor(200, 210, 224, 170);
    } else if (isCharging) {
        textColor = QColor(0xd8, 0xf5, 0xe2);
    } else if (isSleeping) {
        textColor = QColor(220, 228, 238, 195);
    } else {
        textColor = QColor(255, 255, 255, 245);
    }

    const QString text = hasBattery ? QString::number(std::clamp(percent, 0, 100)) : QStringLiteral("—");

    for (int sz : {32, 64, 128}) {
        QImage img(sz, sz, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);

        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        const double s = static_cast<double>(sz);
        const double strokeW = std::max(2.6, s * 0.105);
        const double outerMargin = s * 0.04;
        const double ringMargin = outerMargin + strokeW * 0.5;
        const QRectF bgRect(outerMargin, outerMargin, s - outerMargin * 2.0, s - outerMargin * 2.0);
        const QRectF ringRect(ringMargin, ringMargin, s - ringMargin * 2.0, s - ringMargin * 2.0);

        p.setPen(Qt::NoPen);
        p.setBrush(bgColor);
        p.drawEllipse(bgRect);

        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(trackColor, strokeW));
        p.drawEllipse(ringRect);

        if (hasBattery && percent > 0) {
            const double frac = std::clamp(percent / 100.0, 0.0, 1.0);
            QPen arcPen(arcColor, strokeW, Qt::SolidLine, Qt::RoundCap);
            p.setPen(arcPen);
            if (isSleeping && !isCharging) {
                p.setOpacity(0.72);
            }
            p.drawArc(ringRect, 90 * 16, static_cast<int>(std::lround(-360.0 * frac * 16.0)));
            p.setOpacity(1.0);
        }

        QFont f(QStringLiteral("JetBrains Mono"));
        f.setStyleHint(QFont::SansSerif);
        f.setWeight(QFont::Bold);
        const double fontRatio = (text.length() >= 3) ? 0.34 : (hasBattery ? 0.44 : 0.42);
        f.setPixelSize(std::max(10, static_cast<int>(std::lround(s * fontRatio))));
        p.setFont(f);
        p.setPen(textColor);
        p.drawText(QRectF(0.0, -s * 0.015, s, s), Qt::AlignCenter, text);

        if (isCharging && hasBattery) {
            const double dotSz = std::max(4.0, s * 0.16);
            p.setPen(QPen(bgColor, std::max(1.0, s * 0.03)));
            p.setBrush(QColor(0x62, 0xb8, 0x7e));
            p.drawEllipse(QRectF((s - dotSz) * 0.5, s - dotSz - outerMargin * 0.5, dotSz, dotSz));
        }

        p.end();
        icon.addPixmap(QPixmap::fromImage(img));
    }
    return icon;
}

} // namespace bw
