#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace bw {

namespace steelseries {

inline constexpr uint16_t kVendorSteelSeries = 0x1038;

enum class DeviceProtocol {
    Unknown,
    Arctis1Family,      // 0x12b3, 0x12b6, 0x12d5, 0x12d7 -> TX {0x06, 0x12}
    Arctis7Family,      // 0x1260, 0x12ad, 0x1252         -> TX {0x06, 0x18}
    Arctis9Family,      // 0x12c2, 0x12c4                 -> TX {0x00, 0x20}, 0x64..0x9A
    ArctisProWireless,  // 0x1290                         -> TX {0x41, 0xAA} + {0x40, 0xAA}
    Arctis7Plus,        // 0x220e, 0x2212, 0x2216, 0x2236 -> TX {0x00, 0xB0}, 0..4
    ArctisNova5Family,  // 0x2232, 0x2253, 0x2269, 0x226d -> TX {0x00, 0xB0}, direct %
    ArctisNova7Discrete,// 0x2202, 0x2206, 0x220a, 0x223a, 0x227a, 0x22a4 -> 0..4
    ArctisNova7Percent, // 0x22a1, 0x227e, 0x2258, 0x229e, 0x22ad, 0x22a9, 0x22a5, 0x22a7, 0x2298 -> 0..100
    ArctisNovaPro,      // 0x12e0, 0x12e5                 -> TX {0x06, 0xB0}, 0..8
    ArctisNovaProOmni,  // 0x2290                         -> TX {0x01, 0xB0}, 0..100
    MouseQuantumWireless, // Aerox 3/5/9 & Prime wireless dongles -> TX {0x00, 0xD2}
    MouseQuantumWired,    // Aerox 3/5/9 & Prime wired            -> TX {0x00, 0x92}
    MouseRivalWireless,   // Rival 3 Wireless / Gen2 / Rival 650  -> TX {0x00, 0xAA, 0x01}
};

struct ModelSpec {
    DeviceProtocol protocol = DeviceProtocol::Unknown;
    const char *name = "";
    IconType icon = IconType::Headphones;
    uint16_t usagePage = 0;
    uint8_t reportId = 0;
};

ModelSpec identifyModel(uint16_t vid, uint16_t pid);

// Pure parsers for unit testing (verified against Sapd/HeadsetControl & flozz/rivalcfg)
std::optional<DeviceReading> parseArctis1Battery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseArctis7Battery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseArctis9Battery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseArctisProWirelessBattery(std::span<const uint8_t> statusResp,
                                                           std::span<const uint8_t> battResp);
std::optional<DeviceReading> parseArctis7PlusBattery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseArctisNova5Battery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseArctisNova7Battery(std::span<const uint8_t> resp, bool directPercent);
std::optional<DeviceReading> parseArctisNovaProBattery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseArctisNovaProOmniBattery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseQuantumMouseBattery(std::span<const uint8_t> resp);
std::optional<DeviceReading> parseRivalMouseBattery(std::span<const uint8_t> resp);

} // namespace steelseries

class SteelSeriesHidProvider : public IDeviceProvider {
public:
    explicit SteelSeriesHidProvider(std::shared_ptr<IHidTransport> transport, int readTimeoutMs = 400);

    QString providerType() const override { return QStringLiteral("steelseries_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> pollModel(const steelseries::ModelSpec &spec, const HidNodeInfo &node);

    std::shared_ptr<IHidTransport> m_transport;
    int m_readTimeoutMs = 400;
    std::mutex m_mutex;
};

} // namespace bw
