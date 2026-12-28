#pragma once

#include "core/DeviceManager.h"

#include <QDialog>
#include <QVBoxLayout>

namespace bw {

class AddDeviceDialog : public QDialog {
    Q_OBJECT
public:
    explicit AddDeviceDialog(DeviceManager *deviceManager, QWidget *parent = nullptr);

    void refreshLists();

private:
    void populateDiscovered();
    void populateTracked();
    static void clearLayout(QLayout *layout);

    DeviceManager *m_deviceManager = nullptr;
    QVBoxLayout *m_discoveredLayout = nullptr;
    QVBoxLayout *m_trackedLayout = nullptr;
};

} // namespace bw
