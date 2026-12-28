#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace bw {

namespace corsair {

inline constexpr uint16_t kVendorCorsair = 0x1B1C;

enum class DeviceProtocol {
    Unknown,
    VoidLegacy,      // VOID / VOID Pro / VOID Elite / HS70 Wireless/Pro -> TX {0xC9, 0x64}
    VirtuosoBragi,   // Virtuoso XT / SE (wireless & wired) -> report 0x02/0x01, UsagePage 0xFF42
    HeadsetBragiV2W, // VOID V2 / HS80 MAX / Virtuoso MAX -> {0x00, 0x02, 0x09, 0x02, 0x0F}
    SlipstreamBragi, // Wireless Slipstream mice/keyboards (ckb-next Bragi 0x0F/0x10)
};

struct ModelSpec {
    DeviceProtocol protocol = DeviceProtocol::Unknown;
    const char *name = "";
    IconType icon = IconType::Headphones;
    bool isWirelessReceiver = true;
    uint16_t usagePage = 0;
    uint8_t reportId = 0;
};

ModelSpec identifyModel(uint16_t vid, uint16_t pid);

// Pure parsers for unit testing (verified against Sapd/HeadsetControl & ckb-next)
std::optional<DeviceReading> parseVoidLegacyBattery(std::span<const uint8_t> resp);
std::optional<uint32_t> parseVirtuosoBragiProperty(std::span<const uint8_t> resp,
                                                   uint8_t expectedSource,
                                                   uint8_t expectedCmd);
std::optional<uint16_t> parseBragiV2WBatteryTenths(std::span<const uint8_t> resp);
bool parseBragiV2WCharging(std::span<const uint8_t> resp);
std::optional<uint32_t> parseSlipstreamBragiProperty(std::span<const uint8_t> resp);

} // namespace corsair

class CorsairHidProvider : public IDeviceProvider {
public:
    explicit CorsairHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs = 350);

    QString providerType() const override { return QStringLiteral("corsair_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> pollModel(const corsair::ModelSpec &spec, const HidNodeInfo &node);
    std::optional<DeviceReading> pollVirtuosoBragi(const corsair::ModelSpec &spec, IHidHandle &handle);
    std::optional<DeviceReading> pollHeadsetBragiV2W(IHidHandle &handle);
    std::optional<DeviceReading> pollSlipstreamBragi(const corsair::ModelSpec &spec, IHidHandle &handle);

    std::shared_ptr<IHidTransport> m_transport;
    int m_readTimeoutMs = 350;
    std::mutex m_mutex;
};

} // namespace bw
