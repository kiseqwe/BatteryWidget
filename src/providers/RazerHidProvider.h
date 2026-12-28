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

namespace bw {

namespace razer {

inline constexpr uint16_t kVendorId = 0x1532;
inline constexpr size_t kReportSize = 90;
inline constexpr size_t kFeatureBufSize = 91; // Leading report ID 0x00 + 90-byte Razer report

inline constexpr uint8_t kStatusNewCommand = 0x00;
inline constexpr uint8_t kStatusBusy = 0x01;
inline constexpr uint8_t kStatusSuccess = 0x02;
inline constexpr uint8_t kStatusFailure = 0x03;
inline constexpr uint8_t kStatusTimeout = 0x04;
inline constexpr uint8_t kStatusNotSupported = 0x05;

inline constexpr uint8_t kCmdClassPower = 0x07;
inline constexpr uint8_t kCmdGetBatteryLevel = 0x80;
inline constexpr uint8_t kCmdGetChargingStatus = 0x84;

struct ParsedReply {
    uint8_t status = 0;
    uint8_t arg0 = 0;
    uint8_t arg1 = 0;
};

uint8_t calculateCrc(std::span<const uint8_t, kReportSize> report);
std::array<uint8_t, kFeatureBufSize> buildFeatureRequest(uint8_t transactionId,
                                                         uint8_t commandClass,
                                                         uint8_t commandId,
                                                         uint8_t dataSize);
std::optional<ParsedReply> parseFeatureResponse(std::span<const uint8_t> buf,
                                                uint8_t expectedClass,
                                                uint8_t expectedCmd);
int rawBatteryToPercent(uint8_t raw);
uint8_t preferredTransactionId(uint16_t pid);
bool isAaBatteryModel(uint16_t pid);
bool isKnownWirelessPid(uint16_t pid);
bool isKnownWiredChargingPid(uint16_t pid);
QString knownModelName(uint16_t pid);
IconType guessRazerIcon(uint16_t pid, const QString &name);

} // namespace razer

class RazerHidProvider : public IDeviceProvider {
public:
    explicit RazerHidProvider(std::shared_ptr<IHidTransport> transport, int replyWaitMs = 35);

    QString providerType() const override { return QStringLiteral("razer_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> queryNode(const HidNodeInfo &node, uint16_t pid,
                                           bool &supportedOut, bool &fatalIoOut);

    std::shared_ptr<IHidTransport> m_transport;
    int m_replyWaitMs = 35;
    std::mutex m_mutex;
    QHash<uint16_t, uint8_t> m_workingTxId;
};

} // namespace bw
