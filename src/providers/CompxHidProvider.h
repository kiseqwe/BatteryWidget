#pragma once

#include "core/ProfileRegistry.h"
#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <QMap>
#include <chrono>
#include <memory>

namespace bw {

class CompxHidProvider : public IDeviceProvider {
public:
    CompxHidProvider(const ProfileRegistry &registry, std::shared_ptr<IHidTransport> transport);

    QString providerType() const override { return QStringLiteral("compx_17b"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

private:
    struct PollMeta {
        DeviceState lastState = DeviceState::Disconnected;
        std::chrono::steady_clock::time_point lastSettingsPoll{};
        bool hasSettingsOnce = false;
    };

    const ProfileRegistry &m_registry;
    std::shared_ptr<IHidTransport> m_transport;
    QMap<QString, PollMeta> m_meta;
};

} // namespace bw
