#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <QHash>
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace bw {

namespace sony {

inline constexpr uint16_t kVendorSony = 0x054C;

enum class DeviceProtocol {
    Unknown,
    InzoneHciHid,  // INZONE H5 (0x0EBF), INZONE H9 II (0x0FA8) -> active vendor HCI-over-HID
    Pulse3DPassive,// PULSE 3D (0x0D5E) -> passive report 0xB0 (usagePage 0xFF01)
    InzoneBuds,    // INZONE Buds (0x0EC2) -> unsolicited report [1]=0x12, [2]=0x04
};

struct ModelSpec {
    DeviceProtocol protocol = DeviceProtocol::Unknown;
    const char *name = "";
    IconType icon = IconType::Headphones;
    uint16_t usagePage = 0;
    uint8_t reportId = 0;
};

struct InzoneHciEvent {
    uint8_t eventId = 0;
    uint8_t eventType = 0;
    uint8_t address = 0;
    uint16_t transactionId = 0;
    std::vector<uint8_t> payload;
};

ModelSpec identifyModel(uint16_t vid, uint16_t pid);

// Pure builders & parsers (verified against Sapd/HeadsetControl)
std::array<uint8_t, 64> buildInzoneBatteryCommand(uint16_t tid);
std::optional<InzoneHciEvent> parseInzoneHciEvent(std::span<const uint8_t> buf);
std::optional<DeviceReading> parseInzoneBatteryEvent(const InzoneHciEvent &ev);

std::optional<DeviceReading> parsePulse3DStatusReport(std::span<const uint8_t> resp,
                                                      std::optional<int> lastKnownPercent = std::nullopt);
std::optional<DeviceReading> parseInzoneBudsReport(std::span<const uint8_t> resp);

} // namespace sony

class SonyHidProvider : public IDeviceProvider {
public:
    explicit SonyHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs = 350);

    QString providerType() const override { return QStringLiteral("sony_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> pollModel(const QString &sourceId,
                                           const sony::ModelSpec &spec,
                                           const HidNodeInfo &node);

    std::shared_ptr<IHidTransport> m_transport;
    int m_readTimeoutMs = 350;
    uint16_t m_txCounter = 0;
    QHash<QString, DeviceReading> m_passiveCache;
    std::mutex m_mutex;
};

} // namespace bw
