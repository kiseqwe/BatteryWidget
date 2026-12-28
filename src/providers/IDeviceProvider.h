#pragma once

#include "core/DeviceTypes.h"

#include <QList>
#include <QString>
#include <optional>

namespace bw {

class IDeviceProvider {
public:
    virtual ~IDeviceProvider() = default;

    virtual QString providerType() const = 0;
    virtual QList<DiscoveredDevice> discover() = 0;
    virtual std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                                    bool forceSettingsRefresh = false) = 0;
};

} // namespace bw
