#include "ui/TrayController.h"

#include "core/UserProfileStore.h"

#include <QActionGroup>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <algorithm>
#include <cmath>

namespace bw {

TrayController::TrayController(DeviceManager *deviceManager, QObject *parent)
    : QObject(parent),
      m_deviceManager(deviceManager),
      m_tray(std::make_unique<QSystemTrayIcon>(this)),
      m_menu(std::make_unique<QMenu>()) {
    m_defaultIcon.addFile(QStringLiteral(":/icons/app-icon-32.png"), QSize(32, 32));
    m_defaultIcon.addFile(QStringLiteral(":/icons/app-icon-64.png"), QSize(64, 64));
    m_defaultIcon.addFile(QStringLiteral(":/icons/app-icon-128.png"), QSize(128, 128));
    m_tray->setIcon(m_defaultIcon);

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

    QMenu *layoutMenu = m_menu->addMenu(QStringLiteral("Макет"));
    auto *layoutGroup = new QActionGroup(layoutMenu);
    layoutGroup->setExclusive(true);
    const QList<QPair<QString, QString>> layouts = {
        {QStringLiteral("horizontal"), QStringLiteral("Горизонтальний")},
        {QStringLiteral("vertical"),   QStringLiteral("Вертикальний")},
        {QStringLiteral("grid"),       QStringLiteral("Сітка 2×N")},
    };
    for (const auto &[key, label] : layouts) {
        QAction *act = layoutMenu->addAction(label);
        act->setCheckable(true);
        layoutGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, key]() {
            m_deviceManager->setLayoutMode(key);
        });
        m_layoutActions.insert(key, act);
    }

    m_scaleMenu = m_menu->addMenu(QStringLiteral("Масштаб"));
    auto *scaleGroup = new QActionGroup(m_scaleMenu);
    scaleGroup->setExclusive(true);
    for (int pct : {80, 90, 100, 110, 120, 140}) {
        QAction *act = m_scaleMenu->addAction(QStringLiteral("%1%").arg(pct));
        act->setCheckable(true);
        scaleGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, pct]() {
            m_deviceManager->setWidgetScale(pct / 100.0);
        });
        m_scaleActions.insert(pct, act);
    }

    m_lockAction = m_menu->addAction(QStringLiteral("Заблокувати позицію"));
    m_lockAction->setCheckable(true);
    connect(m_lockAction, &QAction::toggled, this, [this](bool checked) {
        if (m_deviceManager) {
            m_deviceManager->setLockPosition(checked);
        }
    });

    m_trayIconMenu = m_menu->addMenu(QStringLiteral("Іконка в треї"));
    connect(m_trayIconMenu, &QMenu::aboutToShow, this, &TrayController::rebuildTrayIconMenu);
    rebuildTrayIconMenu();

    m_menu->addSeparator();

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
    connect(m_deviceManager, &DeviceManager::traySummaryChanged, this, &TrayController::updateTrayIcon);
    connect(m_deviceManager, &DeviceManager::trayIconConfigChanged, this, &TrayController::updateTrayIcon);
    connect(m_deviceManager, &DeviceManager::countChanged, this, &TrayController::updateTrayIcon);
    connect(m_deviceManager, &DeviceManager::minimalModeChanged, this, &TrayController::syncModeActions);
    connect(m_deviceManager, &DeviceManager::appearanceChanged, this, &TrayController::syncLayoutAndScaleActions);
    connect(m_deviceManager, &DeviceManager::lockPositionChanged, this, &TrayController::syncLockAction);
    connect(m_deviceManager, &DeviceManager::hubLaunchFailed, this, [this](const QString &message) {
        if (m_tray) {
            m_tray->showMessage(QStringLiteral("BatteryWidget"), message, QSystemTrayIcon::Warning, 5000);
        }
    });
    syncModeActions();
    syncLayoutAndScaleActions();
    syncLockAction();
    updateTooltip();
    updateTrayIcon();
}

void TrayController::show() {
    m_tray->show();
}

void TrayController::showProfileAutoSwitched(const QString &profileName, const QString &reason) {
    if (!m_tray) {
        return;
    }
    const QString title = QStringLiteral("Профіль: %1").arg(profileName);
    const QString body = reason.isEmpty()
                             ? QStringLiteral("Автоматично перемкнено профіль")
                             : QStringLiteral("Автоперемикання · %1").arg(reason);
    m_tray->showMessage(title, body, QSystemTrayIcon::Information, 3500);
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

void TrayController::syncLayoutAndScaleActions() {
    if (!m_deviceManager) {
        return;
    }
    const AppearanceConfig ap = m_deviceManager->appearance();
    for (auto it = m_layoutActions.begin(); it != m_layoutActions.end(); ++it) {
        it.value()->setChecked(it.key() == ap.layoutMode);
    }
    const int curPct = static_cast<int>(std::lround(ap.widgetScale * 100.0));
    if (m_scaleMenu) {
        m_scaleMenu->setTitle(QStringLiteral("Масштаб (%1%)").arg(curPct));
    }
    for (auto it = m_scaleActions.begin(); it != m_scaleActions.end(); ++it) {
        it.value()->setChecked(std::abs(curPct - it.key()) <= 2);
    }
}

void TrayController::syncLockAction() {
    if (m_lockAction && m_deviceManager) {
        const QSignalBlocker blocker(m_lockAction);
        m_lockAction->setChecked(m_deviceManager->lockPosition());
    }
}

void TrayController::rebuildProfilesMenu() {
    if (!m_profilesMenu) {
        return;
    }
    m_profilesMenu->clear();
    const UserProfileStore store;
    const QList<UserConfigProfile> profiles = store.listProfiles();
    const QString activeId = m_deviceManager ? m_deviceManager->activeProfileId() : QString();

    for (const UserConfigProfile &prof : profiles) {
        QString label = QStringLiteral("%1 (%2 дев.)").arg(prof.name).arg(prof.devices.size());
        if (prof.autoSwitch.enabled && prof.autoSwitch.hasTriggers()) {
            label += QStringLiteral(" · Авто");
        } else if (prof.autoSwitch.isDefaultFallback) {
            label += QStringLiteral(" · Базовий");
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
    if (!profiles.isEmpty()) {
        m_profilesMenu->addSeparator();
    }

    QAction *autoAct = m_profilesMenu->addAction(QStringLiteral("Автоперемикання профілів"));
    autoAct->setCheckable(true);
    autoAct->setChecked(m_deviceManager && m_deviceManager->autoSwitchProfiles());
    connect(autoAct, &QAction::toggled, this, [this](bool checked) {
        if (m_deviceManager) {
            m_deviceManager->setAutoSwitchProfiles(checked);
        }
    });

    QAction *manageAct = m_profilesMenu->addAction(QStringLiteral("Керувати профілями…"));
    connect(manageAct, &QAction::triggered, this, &TrayController::profilesRequested);
}

void TrayController::rebuildTrayIconMenu() {
    if (!m_trayIconMenu || !m_deviceManager) {
        return;
    }
    m_trayIconMenu->clear();
    auto *group = new QActionGroup(m_trayIconMenu);
    group->setExclusive(true);

    const QString curMode = m_deviceManager->trayIconMode();
    const QString curDevId = m_deviceManager->trayDeviceId();

    QAction *defAct = m_trayIconMenu->addAction(QStringLiteral("Стандартна іконка"));
    defAct->setCheckable(true);
    defAct->setChecked(curMode == QLatin1String("default"));
    group->addAction(defAct);
    connect(defAct, &QAction::triggered, this, [this]() {
        m_deviceManager->setTrayIconConfig(QStringLiteral("default"));
    });

    QAction *lowAct = m_trayIconMenu->addAction(QStringLiteral("Найменший заряд"));
    lowAct->setCheckable(true);
    lowAct->setChecked(curMode == QLatin1String("lowest"));
    group->addAction(lowAct);
    connect(lowAct, &QAction::triggered, this, [this]() {
        m_deviceManager->setTrayIconConfig(QStringLiteral("lowest"));
    });

    bool addedDevice = false;
    const int count = m_deviceManager->rowCount();
    for (int i = 0; i < count; ++i) {
        const QModelIndex idx = m_deviceManager->index(i, 0);
        if (m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool()) {
            continue;
        }
        if (!addedDevice) {
            m_trayIconMenu->addSeparator();
            addedDevice = true;
        }
        const QString id = m_deviceManager->data(idx, DeviceManager::IdRole).toString();
        const QString name = m_deviceManager->data(idx, DeviceManager::NameRole).toString();
        const bool hasBat = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
        const int pct = m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt();
        const QString label = hasBat ? QStringLiteral("%1 (%2%)").arg(name).arg(pct) : name;
        QAction *devAct = m_trayIconMenu->addAction(label);
        devAct->setCheckable(true);
        devAct->setChecked(curMode == QLatin1String("device") && curDevId == id);
        group->addAction(devAct);
        connect(devAct, &QAction::triggered, this, [this, id]() {
            m_deviceManager->setTrayIconConfig(QStringLiteral("device"), id);
        });
    }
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
        // "lowest": pick wireless device with lowest battery percent (prefer connected with valid reading)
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

        // Dark circular backing so ring & digits stay crisp on both dark and light panels
        p.setPen(Qt::NoPen);
        p.setBrush(bgColor);
        p.drawEllipse(bgRect);

        // Track ring
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(trackColor, strokeW));
        p.drawEllipse(ringRect);

        // Progress arc from 12 o'clock clockwise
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

        // Bold crisp number centered inside the ring
        QFont f(QStringLiteral("JetBrains Mono"));
        f.setStyleHint(QFont::SansSerif);
        f.setWeight(QFont::Bold);
        const double fontRatio = (text.length() >= 3) ? 0.34 : (hasBattery ? 0.44 : 0.42);
        f.setPixelSize(std::max(10, static_cast<int>(std::lround(s * fontRatio))));
        p.setFont(f);
        p.setPen(textColor);
        p.drawText(QRectF(0.0, -s * 0.015, s, s), Qt::AlignCenter, text);

        // Subtle green charging dot near the bottom edge when charging < 100%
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
