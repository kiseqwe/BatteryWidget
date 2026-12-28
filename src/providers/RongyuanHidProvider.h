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

namespace rongyuan {

inline constexpr uint16_t kVendorRongyuan = 0x3151;
inline constexpr uint8_t kReportBattery   = 0x05;
inline constexpr uint8_t kCmdStatusPoll   = 0xF7;

struct BatteryReply {
    int percent = 0;
    bool charging = false;
    bool online = true;
};

bool isSupportedVendor(uint16_t vid);
uint8_t computeBit7Checksum(std::span<const uint8_t> payload);
std::array<uint8_t, 65> buildBatteryTrigger(uint8_t reportId = 0x00);
std::optional<BatteryReply> parseBatteryReport(std::span<const uint8_t> resp);
IconType inferIcon(const QString &name);
QString defaultHubUrl(const QString &name);

} // namespace rongyuan

// Native HID Feature Report battery provider for Shenzhen RongYuan (0x3151) wireless
// keyboards/receivers used by Akko, MonsGeek, and Ajazz (0xF7 trigger -> Report 0x05 read).
class RongyuanHidProvider : public IDeviceProvider {
public:
    explicit RongyuanHidProvider(std::shared_ptr<IHidTransport> transport,
                                 int featurePollDelayMs = 25);

    QString providerType() const override { return QStringLiteral("rongyuan_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

private:
    std::optional<DeviceReading> queryNode(const HidNodeInfo &node, bool &fatalIoOut);

    std::shared_ptr<IHidTransport> m_transport;
    int m_featurePollDelayMs = 25;
    std::mutex m_mutex;
};

} // namespace bw
