#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace bw {

namespace aurora {

inline constexpr uint16_t kVendorWlmouse = 0x36A7;
inline constexpr uint16_t kVendorLamzuA = 0x373E;
inline constexpr uint16_t kVendorLamzuB = 0x37B0;

struct BatteryReply {
    int percent = 0;
    bool charging = false;
};

bool isSupportedVendor(uint16_t vid);
std::array<uint8_t, 65> buildBatteryRequest(bool newProtocol = true);
std::optional<BatteryReply> parseBatteryResponse(std::span<const uint8_t> resp);
std::optional<BatteryReply> parseWlmousePassiveHeartbeat(std::span<const uint8_t> resp);
QString knownModelName(uint16_t vid, uint16_t pid);
QString defaultHubUrl(uint16_t vid, const QString &name);

} // namespace aurora

class AuroraHidProvider : public IDeviceProvider {
public:
    explicit AuroraHidProvider(std::shared_ptr<IHidTransport> transport,
                               int featurePollDelayMs = 35,
                               int passiveTimeoutMs = 180);

    QString providerType() const override { return QStringLiteral("aurora_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> queryNode(const HidNodeInfo &node, bool allowPassive, bool &fatalIoOut);

    std::shared_ptr<IHidTransport> m_transport;
    int m_featurePollDelayMs = 35;
    int m_passiveTimeoutMs = 180;
    std::mutex m_mutex;
};

} // namespace bw
