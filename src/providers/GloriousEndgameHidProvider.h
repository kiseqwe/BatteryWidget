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

namespace gloriousegg {

inline constexpr uint16_t kVendorGlorious = 0x258A;
inline constexpr uint16_t kVendorEndgameGear = 0x3367;

enum class DeviceProtocol {
    Unknown,
    GloriousFeature83, // Glorious Model O/D/O-/D- Wireless (SET_FEATURE/GET_FEATURE 0x00, cmd 0x83)
    EndgameGear17B,    // Endgame Gear XM2we / OP1we (SET_FEATURE 0x08 -> INPUT 0x09, 17 bytes)
};

struct ModelSpec {
    DeviceProtocol protocol = DeviceProtocol::Unknown;
    const char *name = "";
    IconType icon = IconType::Mouse;
    uint8_t reportId = 0x00;
};

ModelSpec identifyModel(uint16_t vid, uint16_t pid);

// Pure builders & parsers (verified against Ryu-CZ/hid-glorious-battery & okms/xm2we-linux)
std::array<uint8_t, 65> buildGloriousBatteryRequest();
std::optional<DeviceReading> parseGloriousBatteryResponse(std::span<const uint8_t> resp);

std::array<uint8_t, 17> buildEndgameGearRequest(uint8_t opcode);
std::optional<DeviceReading> parseEndgameGearBatteryResponse(std::span<const uint8_t> resp);

} // namespace gloriousegg

class GloriousEndgameHidProvider : public IDeviceProvider {
public:
    explicit GloriousEndgameHidProvider(std::shared_ptr<IHidTransport> transport,
                                        int gloriousDelayMs = 100,
                                        int readTimeoutMs = 350);

    QString providerType() const override { return QStringLiteral("glorious_egg_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    std::optional<DeviceReading> pollModel(const gloriousegg::ModelSpec &spec, const HidNodeInfo &node);

    std::shared_ptr<IHidTransport> m_transport;
    int m_gloriousDelayMs = 100;
    int m_readTimeoutMs = 350;
    std::mutex m_mutex;
};

} // namespace bw
