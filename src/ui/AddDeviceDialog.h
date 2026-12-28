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
    void populateDiscovered(const QList<DiscoveredDevice> &discovered);
    void populateTracked();
    static void clearLayout(QLayout *layout);

    DeviceManager *m_deviceManager = nullptr;
    QVBoxLayout *m_discoveredLayout = nullptr;
    QVBoxLayout *m_trackedLayout = nullptr;
    QList<DiscoveredDevice> m_lastDiscovered;
};

} // namespace bw
