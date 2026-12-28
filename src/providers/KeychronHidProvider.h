#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace bw {

namespace keychron {

inline constexpr uint16_t kVendorKeychron = 0x3434;
inline constexpr uint16_t kVendorLemokey  = 0x362D;
inline constexpr uint16_t kPidLinkDongle  = 0xD030;

inline constexpr uint8_t kReportBatteryAlt = 0x51;
inline constexpr uint8_t kReportBattery    = 0x52;
inline constexpr uint8_t kReportRfLink     = 0x54;

struct BatteryReply {
    int percent = 0;
    bool charging = false;
    uint8_t fwRev = 0;
};

struct RfLinkReply {
    uint8_t channelId = 0;
    bool linked = false;
};

bool isSupportedVendor(uint16_t vid);
std::optional<BatteryReply> parseBatteryReport(std::span<const uint8_t> resp);
std::optional<RfLinkReply> parseRfLinkReport(std::span<const uint8_t> resp);
IconType inferIcon(uint16_t vid, const QString &name);
QString defaultHubUrl(uint16_t vid, const QString &name);

} // namespace keychron

// Native HID Feature Report battery provider for Keychron (0x3434) & Lemokey (0x362D)
// 2.4GHz Link receivers and wireless keyboards/mice (Feature Reports 0x51/0x52/0x54).
class KeychronHidProvider : public IDeviceProvider {
public:
    explicit KeychronHidProvider(std::shared_ptr<IHidTransport> transport);

    QString providerType() const override { return QStringLiteral("keychron_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

private:
    std::optional<DeviceReading> queryNode(const HidNodeInfo &node, bool &fatalIoOut);

    std::shared_ptr<IHidTransport> m_transport;
    std::mutex m_mutex;
};

} // namespace bw
