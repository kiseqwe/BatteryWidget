#pragma once

#include "core/AppUpdater.h"
#include "core/DeviceManager.h"
#include "core/ThemeEngine.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace bw {

class AddDeviceDialog : public QDialog {
    Q_OBJECT
public:
    explicit AddDeviceDialog(DeviceManager *deviceManager,
                             ThemeEngine *themeEngine,
                             QWidget *parent = nullptr);

    void refreshLists();
    void openTab(int index);

private:
    enum class DiscoverFilter {
        All,
        Wireless,
        UsbHid,
    };

    void applyThemeStyle();
    void switchTab(int index);
    void updateTabCounters();
    void populateTracked();
    void populateAvailable();
    void buildAppearancePage(QWidget *parent);
    void syncAppearanceControls();
    void syncAutostartButton();
    void updateAppearance(const AppearanceConfig &cfg);
    static void clearLayout(QLayout *layout);

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_themeEngine = nullptr;
    bool m_dialogIsLight = false;
    bool m_syncingAppearance = false;

    // Top segmented navigation
    QPushButton *m_myDevicesTabBtn = nullptr;
    QPushButton *m_addDeviceTabBtn = nullptr;
    QPushButton *m_appearanceTabBtn = nullptr;
    QStackedWidget *m_stack = nullptr;

    // Tab 0: My Devices
    QScrollArea *m_trackedScroll = nullptr;
    QVBoxLayout *m_trackedLayout = nullptr;
    QString m_editingDeviceId;

    // Tab 1: Add Device (Unified Wireless + All USB/HID + collapsible Manual)
    QLineEdit *m_searchEdit = nullptr;
    QPushButton *m_filterAllBtn = nullptr;
    QPushButton *m_filterWirelessBtn = nullptr;
    QPushButton *m_filterUsbHidBtn = nullptr;
    DiscoverFilter m_filter = DiscoverFilter::All;
    QScrollArea *m_availableScroll = nullptr;
    QVBoxLayout *m_availableLayout = nullptr;
    QString m_configuringAvailableKey;
    bool m_discoveryInFlight = false;

    // Collapsible manual shortcut section inside Tab 1
    QPushButton *m_manualToggleBtn = nullptr;
    QWidget *m_manualFormContainer = nullptr;
    QLineEdit *m_manualNameEdit = nullptr;
    QComboBox *m_manualIconCombo = nullptr;
    QLineEdit *m_manualVidPidEdit = nullptr;
    QLineEdit *m_manualUrlEdit = nullptr;

    QList<DiscoveredDevice> m_lastDiscovered;
    QList<SystemHardwareDevice> m_lastHardware;

    // Tab 2: Appearance controls
    QWidget *m_previewWidget = nullptr;
    QMap<QString, QPushButton *> m_themeButtons;
    QMap<QString, QPushButton *> m_borderStyleButtons;
    QMap<QString, QPushButton *> m_gradientSourceButtons;
    QMap<QString, QPushButton *> m_presetButtons;
    QWidget *m_presetSection = nullptr;
    QWidget *m_customColorSection = nullptr;
    QWidget *m_wallpaperInfoSection = nullptr;
    QPushButton *m_customColor1Btn = nullptr;
    QPushButton *m_customColor2Btn = nullptr;
    QLabel *m_themeStatusLabel = nullptr;
    QLabel *m_wallpaperSwatch1 = nullptr;
    QLabel *m_wallpaperSwatch2 = nullptr;
    QLabel *m_wallpaperMetaLabel = nullptr;
    QSlider *m_opacitySlider = nullptr;
    QLabel *m_opacityValueLabel = nullptr;

    // Footer controls
    QPushButton *m_autostartBtn = nullptr;
    AppUpdater *m_updater = nullptr;
    QPushButton *m_updateBtn = nullptr;
    QLabel *m_updateStatusLabel = nullptr;
};

} // namespace bw
