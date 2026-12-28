#pragma once

#include "core/DeviceManager.h"

#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QVBoxLayout>

namespace bw {

class AddDeviceDialog : public QDialog {
    Q_OBJECT
public:
    explicit AddDeviceDialog(DeviceManager *deviceManager, QWidget *parent = nullptr);

    void refreshLists();

private:
    void populateDiscovered(const QList<DiscoveredDevice> &discovered);
    void populateTracked();
    void refreshHardwarePicker();
    void applyHardwareSelection(const SystemHardwareDevice &hw);
    void openHardwareBrowserDialog();
    static void clearLayout(QLayout *layout);

    DeviceManager *m_deviceManager = nullptr;
    QVBoxLayout *m_discoveredLayout = nullptr;
    QVBoxLayout *m_trackedLayout = nullptr;

    QComboBox *m_hwPickerCombo = nullptr;
    QLineEdit *m_manualNameEdit = nullptr;
    QComboBox *m_manualIconCombo = nullptr;
    QLineEdit *m_manualVidPidEdit = nullptr;
    QLineEdit *m_manualUrlEdit = nullptr;

    QList<DiscoveredDevice> m_lastDiscovered;
    QList<SystemHardwareDevice> m_lastHardware;
};

} // namespace bw
