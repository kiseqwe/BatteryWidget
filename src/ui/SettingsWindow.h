#pragma once

#include "core/AppUpdater.h"
#include "core/DeviceManager.h"
#include "core/ThemeEngine.h"
#include "core/UserProfileStore.h"
#include "ui/UiControls.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QVector>

namespace bw {

class SettingsWindow : public QDialog {
    Q_OBJECT
public:
    enum Section {
        SectionDevices = 0,
        SectionAppearance = 1,
        SectionWidgetFps = 2,
        SectionProfiles = 3,
        SectionSystem = 4,
    };

    explicit SettingsWindow(DeviceManager *deviceManager,
                            ThemeEngine *themeEngine,
                            QWidget *parent = nullptr);

    void refreshLists();
    void openSection(int index);
    void openAddDeviceSubView();
    int currentSection() const { return m_currentSection; }

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    enum class DiscoverFilter {
        All,
        Wireless,
        UsbHid,
    };

    void applyThemeStyle();
    void switchSection(int index);
    void setDevicesSubView(bool showAddView);
    void updateHeaderForCurrentState();
    void updateSidebarBadgesAndStatus();
    void showToast(const QString &text, bool isError = false);

    // Page builders (implemented in SettingsPages.cpp)
    void buildDevicesPage(QWidget *parent);
    void buildAppearancePage(QWidget *parent);
    void buildWidgetFpsPage(QWidget *parent);
    void buildProfilesPage(QWidget *parent);
    void buildSystemPage(QWidget *parent);

    // Dynamic list & state sync (implemented in SettingsPages.cpp)
    void populateTracked();
    void populateAvailable();
    void populateProfiles();
    void syncAppearanceControls();
    void syncWidgetFpsControls();
    void syncLiveStatusPill();
    void syncProfilesControls();
    void syncAutostartSwitch();
    void updateProfileSnapshotSummary();
    void updateAppearance(const AppearanceConfig &cfg);
    static void clearLayout(QLayout *layout);

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_themeEngine = nullptr;
    bool m_isLight = false;
    bool m_syncingControls = false;
    int m_currentSection = SectionDevices;
    bool m_inAddDeviceView = false;

    // Sidebar navigation
    QVector<SidebarNavButton *> m_navButtons;
    QButtonGroup *m_navGroup = nullptr;
    QLabel *m_sidebarStatusLbl = nullptr;

    // Content header & stack
    QLabel *m_pageTitleLbl = nullptr;
    QLabel *m_pageSubtitleLbl = nullptr;
    QPushButton *m_headerActionBtn = nullptr;
    QStackedWidget *m_stack = nullptr;
    QGraphicsOpacityEffect *m_stackOpacity = nullptr;
    QPropertyAnimation *m_stackFadeAnim = nullptr;
    ToastBanner *m_toast = nullptr;

    // Section 0: Devices (Tracked sub-view + Add Device sub-view)
    QStackedWidget *m_devicesSubStack = nullptr;
    QVBoxLayout *m_trackedLayout = nullptr;
    QString m_editingDeviceId;

    QLineEdit *m_searchEdit = nullptr;
    QPushButton *m_rescanBtn = nullptr;
    SegmentedControl *m_discoverFilterSeg = nullptr;
    QPushButton *m_showAllBtn = nullptr;
    bool m_showAllDevices = false;
    DiscoverFilter m_filter = DiscoverFilter::All;
    QVBoxLayout *m_availableLayout = nullptr;
    QString m_configuringAvailableKey;
    bool m_discoveryInFlight = false;

    QPushButton *m_manualToggleBtn = nullptr;
    QWidget *m_manualFormContainer = nullptr;
    QLineEdit *m_manualNameEdit = nullptr;
    QComboBox *m_manualIconCombo = nullptr;
    QLineEdit *m_manualVidPidEdit = nullptr;
    QLineEdit *m_manualUrlEdit = nullptr;
    QLabel *m_manualStatusLbl = nullptr;

    QList<DiscoveredDevice> m_lastDiscovered;
    QList<SystemHardwareDevice> m_lastHardware;

    // Section 1: Appearance
    AppearancePreviewWidget *m_previewWidget = nullptr;
    SegmentedControl *m_glassStyleSeg = nullptr;
    QWidget *m_refractionRowWidget = nullptr;
    QSlider *m_refractionSlider = nullptr;
    QLabel *m_refractionValueLbl = nullptr;
    QSlider *m_opacitySlider = nullptr;
    QLabel *m_opacityValueLbl = nullptr;
    SegmentedControl *m_themeModeSeg = nullptr;
    QLabel *m_themeStatusLbl = nullptr;
    SegmentedControl *m_borderStyleSeg = nullptr;
    SegmentedControl *m_gradientSourceSeg = nullptr;
    QMap<QString, QPushButton *> m_presetButtons;
    QWidget *m_presetSection = nullptr;
    QWidget *m_customColorSection = nullptr;
    QWidget *m_wallpaperInfoSection = nullptr;
    QPushButton *m_customColor1Btn = nullptr;
    QPushButton *m_customColor2Btn = nullptr;
    QLabel *m_wallpaperSwatch1 = nullptr;
    QLabel *m_wallpaperSwatch2 = nullptr;
    QLabel *m_wallpaperMetaLbl = nullptr;

    // Section 2: Widget & FPS
    SegmentedControl *m_displayModeSeg = nullptr;
    SegmentedControl *m_layoutModeSeg = nullptr;
    QComboBox *m_monitorCombo = nullptr;
    QString m_lastMonitorComboSig;
    QSlider *m_scaleSlider = nullptr;
    QLabel *m_scaleValueLbl = nullptr;
    QLabel *m_customSizeReadoutLbl = nullptr;
    QPushButton *m_resetSizeBtn = nullptr;
    ToggleSwitch *m_widgetVisibleSwitch = nullptr;
    ToggleSwitch *m_lockPositionSwitch = nullptr;

    QLabel *m_liveStatusPill = nullptr;
    SegmentedControl *m_fpsLimitSeg = nullptr;
    ToggleSwitch *m_livePausedSwitch = nullptr;
    ToggleSwitch *m_pauseFullscreenSwitch = nullptr;

    SegmentedControl *m_trayModeSeg = nullptr;
    QWidget *m_trayDeviceRow = nullptr;
    QComboBox *m_trayDeviceCombo = nullptr;
    QString m_lastTrayComboSig;

    // Section 3: Profiles
    UserProfileStore m_profileStore;
    ToggleSwitch *m_autoSwitchProfilesSwitch = nullptr;
    QLineEdit *m_profileNameEdit = nullptr;
    QLabel *m_profileSnapshotSummary = nullptr;
    QVBoxLayout *m_profilesLayout = nullptr;
    QString m_editingTriggersProfileId;

    // Section 4: System
    SegmentedControl *m_languageSeg = nullptr;
    ToggleSwitch *m_autostartSwitch = nullptr;
    AppUpdater *m_updater = nullptr;
    QPushButton *m_updateBtn = nullptr;
    QLabel *m_updateStatusLbl = nullptr;
};

} // namespace bw
