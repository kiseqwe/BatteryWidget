#include "ui/SettingsWindow.h"

#include "core/AutostartManager.h"
#include "core/I18n.h"

#include <QEasingCurve>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QResizeEvent>
#include <QStyle>
#include <QTimer>
#include <algorithm>

namespace bw {

namespace {

QFrame *makeHairline(Qt::Orientation orientation, QWidget *parent) {
    auto *line = new QFrame(parent);
    line->setObjectName(QStringLiteral("hairline"));
    if (orientation == Qt::Vertical) {
        line->setFrameShape(QFrame::VLine);
        line->setFixedWidth(1);
    } else {
        line->setFrameShape(QFrame::HLine);
        line->setFixedHeight(1);
    }
    return line;
}

} // namespace

SettingsWindow::SettingsWindow(DeviceManager *deviceManager,
                               ThemeEngine *themeEngine,
                               QWidget *parent)
    : QDialog(parent), m_deviceManager(deviceManager), m_themeEngine(themeEngine) {
    setWindowTitle(trText("Settings — BatteryWidget", "Налаштування — BatteryWidget"));
    setWindowIcon(QIcon(QStringLiteral(":/icons/app-icon-128.png")));
    setMinimumSize(780, 560);
    resize(880, 660);

    m_isLight = m_themeEngine && m_themeEngine->isLight();

    auto *rootRow = new QHBoxLayout(this);
    rootRow->setContentsMargins(0, 0, 0, 0);
    rootRow->setSpacing(0);

    // ── Left Navigation Sidebar Rail ────────────────────────────────────────
    auto *sidebar = new QWidget(this);
    sidebar->setObjectName(QStringLiteral("sidebarRail"));
    sidebar->setFixedWidth(226);
    auto *sideCol = new QVBoxLayout(sidebar);
    sideCol->setContentsMargins(14, 18, 14, 14);
    sideCol->setSpacing(6);

    // App brand row — stack version pill cleanly under title so name never clips
    auto *brandRow = new QHBoxLayout();
    brandRow->setContentsMargins(4, 0, 4, 10);
    brandRow->setSpacing(10);
    auto *logoLbl = new QLabel(sidebar);
    logoLbl->setPixmap(QIcon(QStringLiteral(":/icons/app-icon-64.png")).pixmap(28, 28));
    logoLbl->setFixedSize(28, 28);
    auto *brandMeta = new QVBoxLayout();
    brandMeta->setContentsMargins(0, 0, 0, 0);
    brandMeta->setSpacing(3);
    auto *brandTitle = new QLabel(QStringLiteral("BatteryWidget"), sidebar);
    brandTitle->setObjectName(QStringLiteral("brandTitle"));
    auto *verPill = new QLabel(QStringLiteral("v") + QStringLiteral(BW_APP_VERSION), sidebar);
    verPill->setObjectName(QStringLiteral("versionBadge"));
    verPill->setProperty("mono", true);
    verPill->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    brandMeta->addWidget(brandTitle);
    brandMeta->addWidget(verPill);
    brandRow->addWidget(logoLbl, 0, Qt::AlignVCenter);
    brandRow->addLayout(brandMeta, 1);
    sideCol->addLayout(brandRow);

    // Navigation buttons
    m_navGroup = new QButtonGroup(this);
    m_navGroup->setExclusive(true);

    struct NavDef {
        QString icon;
        QString label;
    };
    const QList<NavDef> navDefs = {
        {QStringLiteral("nav-devices"),    trText("Devices", "Девайси")},
        {QStringLiteral("nav-appearance"), trText("Appearance", "Оформлення")},
        {QStringLiteral("nav-widget"),     trText("Widget & FPS", "Віджет і FPS")},
        {QStringLiteral("nav-profiles"),   trText("Profiles", "Профілі")},
        {QStringLiteral("nav-system"),     trText("System", "Система")},
    };
    for (int i = 0; i < navDefs.size(); ++i) {
        auto *btn = new SidebarNavButton(navDefs[i].icon, navDefs[i].label, sidebar);
        m_navGroup->addButton(btn, i);
        m_navButtons.append(btn);
        sideCol->addWidget(btn);
    }

    sideCol->addStretch(1);

    // Subtle bottom status indicator inside sidebar
    auto *sideStatusCard = new QFrame(sidebar);
    sideStatusCard->setObjectName(QStringLiteral("sidebarFooter"));
    auto *sfLay = new QVBoxLayout(sideStatusCard);
    sfLay->setContentsMargins(10, 8, 10, 8);
    sfLay->setSpacing(2);
    m_sidebarStatusLbl = new QLabel(trText("Widget active", "Віджет активний"), sideStatusCard);
    m_sidebarStatusLbl->setObjectName(QStringLiteral("sidebarFooterText"));
    m_sidebarStatusLbl->setWordWrap(true);
    sfLay->addWidget(m_sidebarStatusLbl);
    sideCol->addWidget(sideStatusCard);

    rootRow->addWidget(sidebar);
    rootRow->addWidget(makeHairline(Qt::Vertical, this));

    // ── Right Content Column ────────────────────────────────────────────────
    auto *contentColWidget = new QWidget(this);
    contentColWidget->setObjectName(QStringLiteral("contentPane"));
    auto *contentCol = new QVBoxLayout(contentColWidget);
    contentCol->setContentsMargins(0, 0, 0, 0);
    contentCol->setSpacing(0);

    // Sticky top section header
    auto *headerWidget = new QWidget(contentColWidget);
    headerWidget->setObjectName(QStringLiteral("contentHeader"));
    auto *headerRow = new QHBoxLayout(headerWidget);
    headerRow->setContentsMargins(24, 18, 24, 14);
    headerRow->setSpacing(12);

    auto *headerTitles = new QVBoxLayout();
    headerTitles->setSpacing(2);
    m_pageTitleLbl = new QLabel(trText("Devices", "Девайси"), headerWidget);
    m_pageTitleLbl->setObjectName(QStringLiteral("pageTitle"));
    m_pageSubtitleLbl = new QLabel(QString(), headerWidget);
    m_pageSubtitleLbl->setObjectName(QStringLiteral("pageSubtitle"));
    headerTitles->addWidget(m_pageTitleLbl);
    headerTitles->addWidget(m_pageSubtitleLbl);
    headerRow->addLayout(headerTitles, 1);

    m_headerActionBtn = new QPushButton(trText("+ Add device", "+ Додати пристрій"), headerWidget);
    m_headerActionBtn->setObjectName(QStringLiteral("primaryBtn"));
    m_headerActionBtn->setCursor(Qt::PointingHandCursor);
    connect(m_headerActionBtn, &QPushButton::clicked, this, [this]() {
        if (m_currentSection == SectionDevices) {
            setDevicesSubView(!m_inAddDeviceView);
        }
    });
    headerRow->addWidget(m_headerActionBtn, 0, Qt::AlignVCenter);
    contentCol->addWidget(headerWidget);
    contentCol->addWidget(makeHairline(Qt::Horizontal, contentColWidget));

    // Pages stack with subtle opacity fade
    m_stack = new QStackedWidget(contentColWidget);
    m_stackOpacity = new QGraphicsOpacityEffect(m_stack);
    m_stackOpacity->setOpacity(1.0);
    m_stack->setGraphicsEffect(m_stackOpacity);
    m_stackFadeAnim = new QPropertyAnimation(m_stackOpacity, "opacity", this);
    m_stackFadeAnim->setDuration(130);
    m_stackFadeAnim->setEasingCurve(QEasingCurve::OutCubic);

    auto *devicesPage = new QWidget(m_stack);
    buildDevicesPage(devicesPage);
    m_stack->addWidget(devicesPage);

    auto *appearPage = new QWidget(m_stack);
    buildAppearancePage(appearPage);
    m_stack->addWidget(appearPage);

    auto *widgetFpsPage = new QWidget(m_stack);
    buildWidgetFpsPage(widgetFpsPage);
    m_stack->addWidget(widgetFpsPage);

    auto *profilesPage = new QWidget(m_stack);
    buildProfilesPage(profilesPage);
    m_stack->addWidget(profilesPage);

    auto *systemPage = new QWidget(m_stack);
    buildSystemPage(systemPage);
    m_stack->addWidget(systemPage);

    contentCol->addWidget(m_stack, 1);
    rootRow->addWidget(contentColWidget, 1);

    // Floating toast banner overlay
    m_toast = new ToastBanner(this);

    // Wire navigation & signals
    connect(m_navGroup, &QButtonGroup::idClicked, this, &SettingsWindow::switchSection);

    if (m_deviceManager) {
        connect(m_deviceManager, &DeviceManager::discoveryReady,
                this, [this](const QList<DiscoveredDevice> &devices) {
                    m_discoveryInFlight = false;
                    m_lastDiscovered = devices;
                    if (m_rescanBtn) {
                        m_rescanBtn->setEnabled(true);
                        m_rescanBtn->setText(trText("Rescan", "Оновити список"));
                    }
                    populateAvailable();
                });
        connect(m_deviceManager, &QAbstractItemModel::dataChanged, this, [this]() {
            if (!isVisible() || !m_editingDeviceId.isEmpty()) {
                return;
            }
            if (QWidget *fw = focusWidget()) {
                if (m_devicesSubStack && m_devicesSubStack->isAncestorOf(fw)) {
                    return;
                }
            }
            populateTracked();
        });
        connect(m_deviceManager, &DeviceManager::countChanged, this, [this]() {
            updateSidebarBadgesAndStatus();
            syncWidgetFpsControls();
            if (isVisible() && m_editingDeviceId.isEmpty()) {
                populateTracked();
            }
        });
        connect(m_deviceManager, &DeviceManager::appearanceChanged, this, [this]() {
            syncAppearanceControls();
            syncWidgetFpsControls();
            updateProfileSnapshotSummary();
        });
        connect(m_deviceManager, &DeviceManager::minimalModeChanged, this, [this]() {
            syncWidgetFpsControls();
            updateProfileSnapshotSummary();
        });
        connect(m_deviceManager, &DeviceManager::customWindowSizeChanged, this, [this]() {
            syncWidgetFpsControls();
        });
        connect(m_deviceManager, &DeviceManager::widgetVisibleChanged, this, [this]() {
            syncWidgetFpsControls();
            updateSidebarBadgesAndStatus();
        });
        connect(m_deviceManager, &DeviceManager::lockPositionChanged, this, [this]() {
            syncWidgetFpsControls();
        });
        connect(m_deviceManager, &DeviceManager::screenNameChanged, this, [this]() {
            syncWidgetFpsControls();
        });
        connect(m_deviceManager, &DeviceManager::performanceSettingsChanged, this, [this]() {
            syncWidgetFpsControls();
            updateSidebarBadgesAndStatus();
        });
        connect(m_deviceManager, &DeviceManager::trayIconConfigChanged, this, [this]() {
            syncWidgetFpsControls();
        });
        connect(m_deviceManager, &DeviceManager::autoSwitchProfilesChanged, this, [this]() {
            syncProfilesControls();
        });
        connect(m_deviceManager, &DeviceManager::activeProfileChanged, this, [this]() {
            if (isVisible()) {
                populateProfiles();
            }
        });
    }

    if (qGuiApp) {
        connect(qGuiApp, &QGuiApplication::screenAdded, this, [this](QScreen *) {
            QTimer::singleShot(0, this, [this]() { syncWidgetFpsControls(); });
        });
        connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) {
            QTimer::singleShot(0, this, [this]() { syncWidgetFpsControls(); });
        });
    }

    if (m_themeEngine) {
        connect(m_themeEngine, &ThemeEngine::themeChanged, this, [this]() {
            const bool nowLight = m_themeEngine->isLight();
            if (nowLight != m_isLight) {
                m_isLight = nowLight;
                applyThemeStyle();
                if (m_editingDeviceId.isEmpty()) populateTracked();
                if (m_configuringAvailableKey.isEmpty()) populateAvailable();
                if (m_editingTriggersProfileId.isEmpty()) populateProfiles();
            }
            syncAppearanceControls();
            updateProfileSnapshotSummary();
            if (m_previewWidget) {
                m_previewWidget->update();
            }
        });
        connect(m_themeEngine, &ThemeEngine::liveCaptureStatusChanged, this, [this]() {
            syncLiveStatusPill();
            updateSidebarBadgesAndStatus();
        });
    }

    applyThemeStyle();
    syncAppearanceControls();
    syncWidgetFpsControls();
    syncProfilesControls();
    syncAutostartSwitch();
    updateSidebarBadgesAndStatus();
    switchSection(SectionDevices);
    refreshLists();
}

void SettingsWindow::openSection(int index) {
    const int clamped = std::clamp(index, 0, m_stack->count() - 1);
    if (clamped == SectionDevices) {
        setDevicesSubView(false);
    }
    switchSection(clamped);
}

void SettingsWindow::openAddDeviceSubView() {
    switchSection(SectionDevices);
    setDevicesSubView(true);
}

void SettingsWindow::resizeEvent(QResizeEvent *event) {
    QDialog::resizeEvent(event);
    if (m_toast && m_toast->isVisible()) {
        m_toast->move(std::max(16, width() - m_toast->width() - 20),
                      std::max(16, height() - m_toast->height() - 20));
    }
}

void SettingsWindow::showToast(const QString &text, bool isError) {
    if (m_toast) {
        m_toast->showMessage(text, isError);
    }
}

void SettingsWindow::switchSection(int index) {
    const int clamped = std::clamp(index, 0, m_stack->count() - 1);
    m_currentSection = clamped;
    if (clamped >= 0 && clamped < m_navButtons.size()) {
        m_navButtons[clamped]->setChecked(true);
    }
    if (m_stack->currentIndex() != clamped) {
        m_stack->setCurrentIndex(clamped);
        m_stackFadeAnim->stop();
        m_stackOpacity->setOpacity(0.84);
        m_stackFadeAnim->setStartValue(0.84);
        m_stackFadeAnim->setEndValue(1.0);
        m_stackFadeAnim->start();
    }
    updateHeaderForCurrentState();

    if (clamped == SectionAppearance) {
        if (m_themeEngine) m_themeEngine->ensureWallpaperLoaded();
        syncAppearanceControls();
        if (m_previewWidget) m_previewWidget->update();
    } else if (clamped == SectionWidgetFps) {
        syncWidgetFpsControls();
    } else if (clamped == SectionProfiles) {
        updateProfileSnapshotSummary();
        syncProfilesControls();
        populateProfiles();
    } else if (clamped == SectionSystem) {
        syncAutostartSwitch();
    } else if (clamped == SectionDevices && m_inAddDeviceView) {
        if (!m_discoveryInFlight) {
            refreshLists();
        }
    }
}

void SettingsWindow::setDevicesSubView(bool showAddView) {
    m_inAddDeviceView = showAddView;
    if (m_devicesSubStack) {
        m_devicesSubStack->setCurrentIndex(showAddView ? 1 : 0);
    }
    if (showAddView && !m_discoveryInFlight) {
        refreshLists();
    }
    updateHeaderForCurrentState();
}

void SettingsWindow::updateHeaderForCurrentState() {
    switch (m_currentSection) {
    case SectionDevices:
        if (m_inAddDeviceView) {
            m_pageTitleLbl->setText(trText("Add device", "Додати пристрій"));
            m_pageSubtitleLbl->setText(trText(
                "Auto-discovery for wireless HID, Bluetooth, and USB devices",
                "Автопошук бездротових HID, Bluetooth та USB-пристроїв"));
            m_headerActionBtn->setText(trText("Back to devices", "Назад до девайсів"));
            m_headerActionBtn->setObjectName(QStringLiteral("secondaryBtn"));
        } else {
            m_pageTitleLbl->setText(trText("My devices", "Мої девайси"));
            m_pageSubtitleLbl->setText(trText(
                "Clicking a device on the widget opens its web hub in Chrome",
                "Клік по девайсу на віджеті відкриє його веб-хаб у Chrome"));
            m_headerActionBtn->setText(trText("+ Add device", "+ Додати пристрій"));
            m_headerActionBtn->setObjectName(QStringLiteral("primaryBtn"));
        }
        m_headerActionBtn->style()->unpolish(m_headerActionBtn);
        m_headerActionBtn->style()->polish(m_headerActionBtn);
        m_headerActionBtn->setVisible(true);
        break;
    case SectionAppearance:
        m_pageTitleLbl->setText(trText("Appearance", "Оформлення"));
        m_pageSubtitleLbl->setText(trText(
            "Glass material, adaptive theme, and gradient border",
            "Матеріал скла, адаптивна тема та градієнтна обводка"));
        m_headerActionBtn->setVisible(false);
        break;
    case SectionWidgetFps:
        m_pageTitleLbl->setText(trText("Widget & performance", "Віджет і продуктивність"));
        m_pageSubtitleLbl->setText(trText(
            "Layout, free sizing, live wallpaper FPS, and tray icon",
            "Макет, вільний розмір, FPS живих шпалер та іконка трею"));
        m_headerActionBtn->setVisible(false);
        break;
    case SectionProfiles:
        m_pageTitleLbl->setText(trText("Profiles", "Профілі"));
        m_pageSubtitleLbl->setText(trText(
            "Saved device sets, appearance presets, and auto-switching",
            "Збережені набори девайсів, оформлення та автоперемикання"));
        m_headerActionBtn->setVisible(false);
        break;
    case SectionSystem:
        m_pageTitleLbl->setText(trText("System", "Система"));
        m_pageSubtitleLbl->setText(trText(
            "Language, startup, GitHub updates, and configuration folder",
            "Мова, автозапуск, оновлення з GitHub та розташування конфігурації"));
        m_headerActionBtn->setVisible(false);
        break;
    }
}

void SettingsWindow::updateSidebarBadgesAndStatus() {
    if (!m_navButtons.isEmpty() && m_deviceManager) {
        m_navButtons[SectionDevices]->setBadgeCount(m_deviceManager->rowCount());
    }
    if (m_sidebarStatusLbl && m_deviceManager) {
        const bool vis = m_deviceManager->widgetVisible();
        QString line = vis ? trText("Widget on desktop", "Віджет на столі")
                           : trText("Widget hidden", "Віджет сховано");
        if (m_themeEngine && !m_themeEngine->liveCaptureStatus().isEmpty()) {
            line += QStringLiteral("\n") + m_themeEngine->liveCaptureStatus();
        }
        m_sidebarStatusLbl->setText(line);
    }
}

void SettingsWindow::applyThemeStyle() {
    const QColor accent = m_isLight ? QColor(0x05, 0x96, 0x69) : QColor(0x34, 0xd3, 0x99);
    for (SidebarNavButton *btn : m_navButtons) {
        btn->applyTheme(m_isLight, accent);
    }
    for (ToggleSwitch *sw : {m_widgetVisibleSwitch, m_lockPositionSwitch, m_livePausedSwitch,
                             m_pauseFullscreenSwitch, m_autoSwitchProfilesSwitch, m_autostartSwitch}) {
        if (sw) {
            sw->setLightTheme(m_isLight);
            sw->setAccentColor(accent);
        }
    }
    if (m_toast) {
        m_toast->applyTheme(m_isLight);
    }

    if (m_isLight) {
        setStyleSheet(QStringLiteral(R"(
            QDialog, QWidget {
                font-family: "Segoe UI Variable Text", "Inter", "Noto Sans", "Ubuntu", sans-serif;
            }
            [mono="true"] {
                font-family: "JetBrainsMono Nerd Font", "JetBrains Mono", "Cascadia Mono", "Consolas", monospace;
            }
            QDialog { background-color: #f4f6f9; color: #0f172a; font-size: 12.5px; }
            QWidget#sidebarRail { background-color: #ebf0f5; }
            QWidget#contentPane, QWidget#contentHeader { background-color: #f4f6f9; }
            QFrame#sidebarFooter { background-color: #e2e8f0; border: 1px solid #d0d9e4; border-radius: 9px; }
            QLabel#sidebarFooterText { color: #475569; font-size: 11px; }
            QLabel#brandTitle { color: #0f172a; font-size: 13.5px; font-weight: 700; }
            QLabel#versionBadge { background-color: #dce4ee; color: #334155; border-radius: 5px; padding: 2px 6px; font-size: 10px; font-weight: 600; }
            QLabel#pageTitle { color: #0f172a; font-size: 18px; font-weight: 600; }
            QLabel#pageSubtitle, QLabel#cardSubtitle, QLabel#sectionHint { color: #475569; font-size: 11.5px; }
            QLabel#cardTitle { color: #0f172a; font-size: 13px; font-weight: 600; }
            QLabel#fieldLabel { color: #334155; font-size: 12px; font-weight: 500; }
            QLabel#warnText { color: #b45309; font-size: 11.5px; }
            QFrame#hairline { background-color: #d8e0ea; border: none; }
            QScrollArea#cleanScroll, QWidget#scrollContent { background-color: transparent; border: none; }
            QFrame#settingCard, QFrame#deviceCard { background-color: #ffffff; border: 1px solid #d8e0ea; border-radius: 12px; }
            QFrame#deviceCard:hover { border-color: #b4c0d0; }
            QFrame#subtleCard { background-color: #f8fafc; border: 1px solid #dce3ec; border-radius: 10px; }
            QFrame#segmentedTrack { background-color: #e6ecf3; border: 1px solid #d0d9e5; border-radius: 8px; }
            QPushButton#segOptionBtn { background-color: transparent; color: #475569; border: 1px solid transparent; border-radius: 6px; padding: 5px 11px; font-size: 12px; font-weight: 500; }
            QPushButton#segOptionBtn:hover { color: #0f172a; }
            QPushButton#segOptionBtn:checked { background-color: #ffffff; border: 1px solid #cbd5e1; color: #0f172a; font-weight: 600; }
            QPushButton#segOptionBtn:focus { border: 1.5px solid #059669; }
            QPushButton#segOptionBtn:disabled { color: #94a3b8; }
            QLabel#iconBadge { background-color: #eef2f7; border: 1px solid #d8e0ea; border-radius: 9px; }
            QLabel#pillBadge { border-radius: 6px; padding: 2px 8px; font-size: 10.5px; font-weight: 600; }
            QLabel#pillBadge[pillVariant="positive"] { background-color: #dcfce7; border: 1px solid #86efac; color: #166534; }
            QLabel#pillBadge[pillVariant="neutral"] { background-color: #edf2f7; border: 1px solid #d0d9e4; color: #334155; }
            QLabel#pillBadge[pillVariant="warning"] { background-color: #fef3c7; border: 1px solid #fcd34d; color: #92400e; }
            QLabel#pillBadge[pillVariant="muted"] { background-color: #f1f5f9; border: 1px solid #dce3ec; color: #64748b; }
            QLineEdit, QComboBox { background-color: #f8fafc; color: #0f172a; border: 1px solid #cbd5e1; border-radius: 8px; padding: 6px 10px; min-height: 20px; font-size: 12.5px; selection-background-color: #059669; selection-color: #ffffff; }
            QLineEdit:focus, QComboBox:focus { border: 1.5px solid #059669; background-color: #ffffff; }
            QComboBox::drop-down { border: none; width: 24px; }
            QComboBox::down-arrow { image: url(:/icons/chevron-down.svg); width: 10px; height: 10px; }
            QComboBox QAbstractItemView { background-color: #ffffff; color: #0f172a; border: 1px solid #cbd5e1; selection-background-color: #e2e8f0; selection-color: #0f172a; outline: 0; }
            QPushButton#primaryBtn { background-color: #047857; color: #ffffff; border: 1px solid #065f46; border-radius: 8px; padding: 7px 14px; font-size: 12px; font-weight: 600; }
            QPushButton#primaryBtn:hover { background-color: #065f46; }
            QPushButton#primaryBtn:pressed { background-color: #064e3b; }
            QPushButton#primaryBtn:focus { border: 2px solid #0f172a; }
            QPushButton#primaryBtn:disabled { background-color: #cbd5e1; border-color: #cbd5e1; color: #64748b; }
            QPushButton#secondaryBtn { background-color: #ffffff; color: #0f172a; border: 1px solid #cbd5e1; border-radius: 8px; padding: 6px 12px; font-size: 12px; font-weight: 500; }
            QPushButton#secondaryBtn:hover { background-color: #f1f5f9; border-color: #94a3b8; }
            QPushButton#secondaryBtn:pressed { background-color: #e2e8f0; }
            QPushButton#secondaryBtn:checked { background-color: #ecfdf5; border: 1.5px solid #059669; color: #065f46; font-weight: 600; }
            QPushButton#secondaryBtn:focus { border: 1.5px solid #059669; }
            QPushButton#secondaryBtn:disabled { color: #94a3b8; background-color: #f8fafc; }
            QPushButton#ghostBtn { background-color: transparent; color: #475569; border: 1px solid transparent; border-radius: 7px; padding: 5px 10px; font-size: 12px; font-weight: 500; }
            QPushButton#ghostBtn:hover { background-color: #e2e8f0; color: #0f172a; }
            QPushButton#ghostBtn:focus { border: 1.5px solid #059669; }
            QPushButton#dangerBtn { background-color: transparent; color: #dc2626; border: 1px solid #fecaca; border-radius: 8px; padding: 6px 11px; font-size: 12px; font-weight: 500; }
            QPushButton#dangerBtn:hover { background-color: #fef2f2; border-color: #ef4444; }
            QPushButton#collapseToggleBtn { background-color: transparent; color: #334155; border: none; text-align: left; padding: 2px 0; font-size: 12px; font-weight: 600; }
            QPushButton#collapseToggleBtn:hover { color: #0f172a; }
            QPushButton#presetBtn { background-color: #f8fafc; color: #1e293b; border: 1px solid #d8e0ea; border-radius: 8px; padding: 6px 10px; font-size: 11.5px; text-align: left; }
            QPushButton#presetBtn:hover { border-color: #94a3b8; background-color: #f1f5f9; }
            QPushButton#presetBtn:checked { background-color: #ecfdf5; border: 1.5px solid #059669; color: #065f46; font-weight: 600; }
            QProgressBar#batBar { background-color: #e2e8f0; border: none; border-radius: 3px; height: 5px; }
            QProgressBar#batBar::chunk { background-color: #059669; border-radius: 3px; }
            QProgressBar#batBar[level="warn"]::chunk { background-color: #d97706; }
            QProgressBar#batBar[level="low"]::chunk { background-color: #dc2626; }
            QCheckBox { color: #1e293b; spacing: 8px; font-size: 12px; }
            QSlider::groove:horizontal { height: 5px; background: #d8e0ea; border-radius: 2.5px; }
            QSlider::sub-page:horizontal { background: #059669; border-radius: 2.5px; }
            QSlider::handle:horizontal { background: #ffffff; border: 2px solid #059669; width: 13px; height: 13px; margin: -5px 0; border-radius: 7px; }
            QScrollBar:vertical { background: transparent; width: 7px; margin: 2px 0; }
            QScrollBar::handle:vertical { background: #cbd5e1; border-radius: 3.5px; min-height: 28px; }
            QScrollBar::handle:vertical:hover { background: #94a3b8; }
            QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical, QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; height: 0px; }
        )"));
        return;
    }

    setStyleSheet(QStringLiteral(R"(
        QDialog, QWidget {
            font-family: "Segoe UI Variable Text", "Inter", "Noto Sans", "Ubuntu", sans-serif;
        }
        [mono="true"] {
            font-family: "JetBrainsMono Nerd Font", "JetBrains Mono", "Cascadia Mono", "Consolas", monospace;
        }
        QDialog { background-color: #14171c; color: #f1f5f9; font-size: 12.5px; }
        QWidget#sidebarRail { background-color: #0f1216; }
        QWidget#contentPane, QWidget#contentHeader { background-color: #14171c; }
        QFrame#sidebarFooter { background-color: #161a21; border: 1px solid #242a35; border-radius: 9px; }
        QLabel#sidebarFooterText { color: #8c98aa; font-size: 11px; }
        QLabel#brandTitle { color: #f8fafc; font-size: 13.5px; font-weight: 700; }
        QLabel#versionBadge { background-color: #1d222c; color: #94a3b8; border-radius: 5px; padding: 2px 6px; font-size: 10px; font-weight: 600; }
        QLabel#pageTitle { color: #f8fafc; font-size: 18px; font-weight: 600; }
        QLabel#pageSubtitle, QLabel#cardSubtitle, QLabel#sectionHint { color: #8c98aa; font-size: 11.5px; }
        QLabel#cardTitle { color: #f1f5f9; font-size: 13px; font-weight: 600; }
        QLabel#fieldLabel { color: #cbd5e1; font-size: 12px; font-weight: 500; }
        QLabel#warnText { color: #fbbf24; font-size: 11.5px; }
        QFrame#hairline { background-color: #252b36; border: none; }
        QScrollArea#cleanScroll, QWidget#scrollContent { background-color: transparent; border: none; }
        QFrame#settingCard, QFrame#deviceCard { background-color: #1b1f27; border: 1px solid #272d38; border-radius: 12px; }
        QFrame#deviceCard:hover { border-color: #394252; }
        QFrame#subtleCard { background-color: #14181f; border: 1px solid #252b36; border-radius: 10px; }
        QFrame#segmentedTrack { background-color: #111419; border: 1px solid #252b36; border-radius: 8px; }
        QPushButton#segOptionBtn { background-color: transparent; color: #8c98aa; border: 1px solid transparent; border-radius: 6px; padding: 5px 11px; font-size: 12px; font-weight: 500; }
        QPushButton#segOptionBtn:hover { color: #e2e8f0; }
        QPushButton#segOptionBtn:checked { background-color: #262c37; border: 1px solid #3c4657; color: #f8fafc; font-weight: 600; }
        QPushButton#segOptionBtn:focus { border: 1.5px solid #34d399; }
        QPushButton#segOptionBtn:disabled { color: #475569; }
        QLabel#iconBadge { background-color: #14181f; border: 1px solid #2c3340; border-radius: 9px; }
        QLabel#pillBadge { border-radius: 6px; padding: 2px 8px; font-size: 10.5px; font-weight: 600; }
        QLabel#pillBadge[pillVariant="positive"] { background-color: rgba(52, 211, 153, 0.14); border: 1px solid rgba(52, 211, 153, 0.34); color: #6ee7b7; }
        QLabel#pillBadge[pillVariant="neutral"] { background-color: #14181f; border: 1px solid #2c3340; color: #cbd5e1; }
        QLabel#pillBadge[pillVariant="warning"] { background-color: rgba(245, 158, 11, 0.14); border: 1px solid rgba(245, 158, 11, 0.34); color: #fcd34d; }
        QLabel#pillBadge[pillVariant="muted"] { background-color: #151920; border: 1px solid #262c36; color: #64748b; }
        QLineEdit, QComboBox { background-color: #12151b; color: #f1f5f9; border: 1px solid #2c3340; border-radius: 8px; padding: 6px 10px; min-height: 20px; font-size: 12.5px; selection-background-color: #10b981; selection-color: #042f2e; }
        QLineEdit:focus, QComboBox:focus { border: 1.5px solid #34d399; background-color: #0f1217; }
        QLineEdit::placeholder { color: #64748b; }
        QComboBox::drop-down { border: none; width: 24px; }
        QComboBox::down-arrow { image: url(:/icons/chevron-down.svg); width: 10px; height: 10px; }
        QComboBox QAbstractItemView { background-color: #1b1f27; color: #f1f5f9; border: 1px solid #394252; selection-background-color: #293140; selection-color: #f8fafc; padding: 4px; outline: 0; }
        QPushButton#primaryBtn { background-color: #10b981; color: #042f2e; border: 1px solid #34d399; border-radius: 8px; padding: 7px 14px; font-size: 12px; font-weight: 700; }
        QPushButton#primaryBtn:hover { background-color: #34d399; }
        QPushButton#primaryBtn:pressed { background-color: #059669; color: #ecfdf5; }
        QPushButton#primaryBtn:focus { border: 2px solid #f8fafc; }
        QPushButton#primaryBtn:disabled { background-color: #222731; border-color: #2d3440; color: #64748b; }
        QPushButton#secondaryBtn { background-color: #232833; color: #e2e8f0; border: 1px solid #343c4a; border-radius: 8px; padding: 6px 12px; font-size: 12px; font-weight: 500; }
        QPushButton#secondaryBtn:hover { background-color: #2b3240; border-color: #4b5568; color: #f8fafc; }
        QPushButton#secondaryBtn:pressed { background-color: #1e232c; }
        QPushButton#secondaryBtn:checked { background-color: rgba(52, 211, 153, 0.14); border: 1.5px solid #34d399; color: #ecfdf5; font-weight: 600; }
        QPushButton#secondaryBtn:focus { border: 1.5px solid #34d399; }
        QPushButton#secondaryBtn:disabled { color: #64748b; background-color: #191d24; border-color: #252b35; }
        QPushButton#ghostBtn { background-color: transparent; color: #94a3b8; border: 1px solid transparent; border-radius: 7px; padding: 5px 10px; font-size: 12px; font-weight: 500; }
        QPushButton#ghostBtn:hover { background-color: rgba(255, 255, 255, 0.06); color: #f8fafc; }
        QPushButton#ghostBtn:focus { border: 1.5px solid #34d399; }
        QPushButton#dangerBtn { background-color: transparent; color: #f87171; border: 1px solid rgba(239, 68, 68, 0.34); border-radius: 8px; padding: 6px 11px; font-size: 12px; font-weight: 500; }
        QPushButton#dangerBtn:hover { background-color: rgba(239, 68, 68, 0.16); border-color: #ef4444; color: #fecaca; }
        QPushButton#collapseToggleBtn { background-color: transparent; color: #cbd5e1; border: none; text-align: left; padding: 2px 0; font-size: 12px; font-weight: 600; }
        QPushButton#collapseToggleBtn:hover { color: #f8fafc; }
        QPushButton#presetBtn { background-color: #14181f; color: #cbd5e1; border: 1px solid #2b313d; border-radius: 8px; padding: 6px 10px; font-size: 11.5px; text-align: left; }
        QPushButton#presetBtn:hover { border-color: #444e60; background-color: #1e232d; }
        QPushButton#presetBtn:checked { background-color: rgba(52, 211, 153, 0.14); border: 1.5px solid #34d399; color: #ecfdf5; font-weight: 600; }
        QProgressBar#batBar { background-color: #252b36; border: none; border-radius: 3px; height: 5px; }
        QProgressBar#batBar::chunk { background-color: #34d399; border-radius: 3px; }
        QProgressBar#batBar[level="warn"]::chunk { background-color: #f59e0b; }
        QProgressBar#batBar[level="low"]::chunk { background-color: #ef4444; }
        QCheckBox { color: #cbd5e1; spacing: 8px; font-size: 12px; }
        QSlider::groove:horizontal { height: 5px; background: #272d38; border-radius: 2.5px; }
        QSlider::sub-page:horizontal { background: #34d399; border-radius: 2.5px; }
        QSlider::handle:horizontal { background: #f8fafc; border: 2px solid #34d399; width: 13px; height: 13px; margin: -5px 0; border-radius: 7px; }
        QScrollBar:vertical { background: transparent; width: 7px; margin: 2px 0; }
        QScrollBar::handle:vertical { background: #333b49; border-radius: 3.5px; min-height: 28px; }
        QScrollBar::handle:vertical:hover { background: #4b5568; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical, QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; height: 0px; }
    )"));
}

} // namespace bw
