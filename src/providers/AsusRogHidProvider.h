#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace bw {

namespace asusrog {

inline constexpr uint16_t kVendorAsus = 0x0B05;

enum class BatteryEncoding {
    Unknown,
    DirectPercent, // packet[5] = 0..100
    Coarse25Steps, // packet[5] = 0..4 -> value * 25% (Keris, Pugio II, Chakram, Impact II)
};

struct ModelSpec {
    BatteryEncoding encoding = BatteryEncoding::Unknown;
    const char *name = "";
    IconType icon = IconType::Mouse;
    uint8_t reportId = 0x00;
    uint16_t usagePage = 0;
};

ModelSpec identifyModel(uint16_t vid, uint16_t pid);

// Pure parser (verified against seerge/g-helper AsusMouse.cs)
std::optional<DeviceReading> parseBatteryResponse(std::span<const uint8_t> resp,
                                                  BatteryEncoding encoding);

} // namespace asusrog

class AsusRogHidProvider : public IDeviceProvider {
public:
    explicit AsusRogHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs = 350);

    QString providerType() const override { return QStringLiteral("asus_rog_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> pollModel(const asusrog::ModelSpec &spec, const HidNodeInfo &node);

    std::shared_ptr<IHidTransport> m_transport;
    int m_readTimeoutMs = 350;
    std::mutex m_mutex;
};

} // namespace bw
