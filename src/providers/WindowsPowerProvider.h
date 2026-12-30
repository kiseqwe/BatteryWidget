#pragma once

#include "providers/IDeviceProvider.h"

namespace bw {

class WindowsPowerProvider : public IDeviceProvider {
public:
    WindowsPowerProvider() = default;
    ~WindowsPowerProvider() override = default;

    QString providerType() const override { return QStringLiteral("win_power"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;
};

} // namespace bw
