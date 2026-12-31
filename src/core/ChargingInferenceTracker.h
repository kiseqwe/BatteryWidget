#pragma once

#include "core/DeviceTypes.h"

#include <cstdint>

namespace bw {

// Pure, hysteresis-based charging state inference for devices whose hardware/OS
// telemetry does not expose an explicit charging bit (e.g. Logitech G435 LIGHTSPEED,
// SteelSeries Arctis 1/7/Pro Wireless, Sony INZONE Buds, ATK Protocol 2,
// Bluetooth GATT Battery Service, and custom HID templates without charging_offset).
class ChargingInferenceTracker {
public:
    static constexpr uint16_t kChargingPlateauMv = 4215;
    static constexpr uint16_t kChargingExitPlateauMv = 4210;
    static constexpr uint16_t kRiseThresholdMv = 25;
    static constexpr uint16_t kDropHysteresisMv = 15;
    static constexpr int kPercentRiseThreshold = 2;
    static constexpr int64_t kStaleWindowMs = 20 * 60 * 1000;
    static constexpr int64_t kFlatChargingTimeoutMs = 20 * 60 * 1000;

    bool updateVoltage(uint16_t voltageMv, int64_t nowMs);
    bool updatePercent(int percent, int64_t nowMs);
    bool update(const DeviceReading &reading, int64_t nowMs);
    void reset();

    bool isCharging() const { return m_charging; }

private:
    bool m_charging = false;

    bool m_hasVoltage = false;
    int64_t m_lastVoltageMs = 0;
    uint16_t m_baselineMv = 0;
    uint16_t m_peakChargingMv = 0;

    bool m_hasPercent = false;
    int64_t m_lastPercentMs = 0;
    int64_t m_lastClimbMs = 0;
    int m_baselinePct = 0;
    int m_peakChargingPct = 0;
};

} // namespace bw
