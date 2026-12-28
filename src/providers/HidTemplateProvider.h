#pragma once

#include "core/ProfileRegistry.h"
#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <memory>

namespace bw {

class HidTemplateProvider : public IDeviceProvider {
public:
    HidTemplateProvider(const ProfileRegistry &registry, std::shared_ptr<IHidTransport> transport);

    QString providerType() const override { return QStringLiteral("hid_template"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

private:
    const ProfileRegistry &m_registry;
    std::shared_ptr<IHidTransport> m_transport;
};

} // namespace bw
