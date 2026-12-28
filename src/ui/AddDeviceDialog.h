#pragma once

#include "core/DeviceManager.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace bw {

class AddDeviceDialog : public QDialog {
    Q_OBJECT
public:
    explicit AddDeviceDialog(DeviceManager *deviceManager, QWidget *parent = nullptr);

    void refreshLists();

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
    static void clearLayout(QLayout *layout);

    DeviceManager *m_deviceManager = nullptr;

    // Top segmented navigation
    QPushButton *m_myDevicesTabBtn = nullptr;
    QPushButton *m_addDeviceTabBtn = nullptr;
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
};

} // namespace bw
