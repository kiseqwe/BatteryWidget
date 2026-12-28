#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace bw {

namespace hyperx {

inline constexpr uint16_t kVendorHp = 0x03F0;
inline constexpr uint16_t kVendorKingston = 0x0951;

enum class HeadsetModel {
    Unknown,
    Cloud2WirelessHp,       // 03f0:0696, 03f0:018b
    Cloud2WirelessKingston, // 0951:1718
    Cloud3SWireless,        // 03f0:02cc
    CloudAlphaWireless,     // 03f0:098d
    CloudAlpha2Wireless,    // 03f0:08be
    CloudFlightWireless,    // 0951:16c4, 0951:1723
};

struct ModelSpec {
    HeadsetModel model = HeadsetModel::Unknown;
    const char *name = "";
    uint16_t usagePage = 0;
    uint8_t reportId = 0;
};

ModelSpec identifyModel(uint16_t vid, uint16_t pid);
int cloudFlightVoltageToPercent(uint16_t mv);

// Pure response parsers (for direct unit testing)
std::optional<DeviceReading> parseCloud2HpBattery(std::span<const uint8_t> levelResp,
                                                  std::span<const uint8_t> chargeResp);
std::optional<DeviceReading> parseCloud2KingstonBattery(std::span<const uint8_t> levelResp,
                                                        std::span<const uint8_t> chargeResp);
std::optional<DeviceReading> parseCloud3SBattery(std::span<const uint8_t> battResp,
                                                 std::span<const uint8_t> chargeResp);
std::optional<DeviceReading> parseCloudAlpha2Battery(std::span<const uint8_t> battResp);
std::optional<DeviceReading> parseCloudFlightBattery(std::span<const uint8_t> resp);

} // namespace hyperx

class HyperXHidProvider : public IDeviceProvider {
public:
    explicit HyperXHidProvider(std::shared_ptr<IHidTransport> transport, int writeDelayMs = 60);

    QString providerType() const override { return QStringLiteral("hyperx_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> pollModel(const hyperx::ModelSpec &spec, const HidNodeInfo &node);

    std::shared_ptr<IHidTransport> m_transport;
    int m_writeDelayMs = 60;
    std::mutex m_mutex;
};

} // namespace bw
