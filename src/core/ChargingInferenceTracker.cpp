#include "core/ChargingInferenceTracker.h"

#include <algorithm>

namespace bw {

bool ChargingInferenceTracker::updateVoltage(uint16_t voltageMv, int64_t nowMs) {
    if (!m_hasVoltage || nowMs < m_lastVoltageMs || (nowMs - m_lastVoltageMs) > kStaleWindowMs) {
        m_hasVoltage = true;
        m_lastVoltageMs = nowMs;
        m_baselineMv = voltageMv;
        m_charging = (voltageMv >= kChargingPlateauMv);
        m_peakChargingMv = m_charging ? voltageMv : 0;
        return m_charging;
    }

    m_lastVoltageMs = nowMs;
    if (voltageMv >= kChargingPlateauMv) {
        m_charging = true;
        m_peakChargingMv = std::max(m_peakChargingMv, voltageMv);
    } else if (!m_charging) {
        m_baselineMv = std::min(m_baselineMv, voltageMv);
        if (static_cast<int>(voltageMv) >= static_cast<int>(m_baselineMv) + static_cast<int>(kRiseThresholdMv)) {
            m_charging = true;
            m_peakChargingMv = voltageMv;
        }
    } else {
        if (voltageMv > m_peakChargingMv) {
            m_peakChargingMv = voltageMv;
        } else if (static_cast<int>(voltageMv) + static_cast<int>(kDropHysteresisMv) <=
                       static_cast<int>(m_peakChargingMv) &&
                   voltageMv < kChargingExitPlateauMv) {
            m_charging = false;
            m_baselineMv = voltageMv;
            m_peakChargingMv = 0;
        }
    }

    return m_charging;
}

bool ChargingInferenceTracker::updatePercent(int percent, int64_t nowMs) {
    const int pct = std::clamp(percent, 0, 100);
    if (!m_hasPercent || nowMs < m_lastPercentMs || (nowMs - m_lastPercentMs) > kStaleWindowMs) {
        m_hasPercent = true;
        m_lastPercentMs = nowMs;
        m_lastClimbMs = nowMs;
        m_baselinePct = pct;
        m_charging = false;
        m_peakChargingPct = 0;
        return false;
    }

    m_lastPercentMs = nowMs;
    if (!m_charging) {
        if (pct < m_baselinePct) {
            m_baselinePct = pct;
        }
        if (pct >= m_baselinePct + kPercentRiseThreshold) {
            m_charging = true;
            m_peakChargingPct = pct;
            m_lastClimbMs = nowMs;
        }
    } else {
        if (pct > m_peakChargingPct) {
            m_peakChargingPct = pct;
            m_lastClimbMs = nowMs;
        } else if (pct <= m_peakChargingPct - 1) {
            m_charging = false;
            m_baselinePct = pct;
            m_peakChargingPct = 0;
        } else if ((nowMs - m_lastClimbMs) >= kFlatChargingTimeoutMs) {
            m_charging = false;
            m_baselinePct = pct;
            m_peakChargingPct = 0;
        }
    }

    return m_charging;
}

bool ChargingInferenceTracker::update(const DeviceReading &reading, int64_t nowMs) {
    if (reading.state == DeviceState::Sleeping || reading.state == DeviceState::Disconnected) {
        reset();
        return false;
    }
    if (reading.state == DeviceState::Charging) {
        m_charging = true;
        if (reading.voltageMv.has_value() && *reading.voltageMv >= 2500 && *reading.voltageMv <= 5000) {
            m_hasVoltage = true;
            m_lastVoltageMs = nowMs;
            m_peakChargingMv = std::max(m_peakChargingMv, static_cast<uint16_t>(*reading.voltageMv));
        }
        if (reading.batteryPercent.has_value()) {
            const int pct = std::clamp(*reading.batteryPercent, 0, 100);
            m_hasPercent = true;
            m_lastPercentMs = nowMs;
            if (pct > m_peakChargingPct) {
                m_peakChargingPct = pct;
                m_lastClimbMs = nowMs;
            }
        }
        return true;
    }

    if (reading.voltageMv.has_value() && *reading.voltageMv >= 2500 && *reading.voltageMv <= 5000) {
        return updateVoltage(static_cast<uint16_t>(*reading.voltageMv), nowMs);
    }
    if (reading.batteryPercent.has_value()) {
        return updatePercent(*reading.batteryPercent, nowMs);
    }
    return m_charging;
}

void ChargingInferenceTracker::reset() {
    m_charging = false;
    m_hasVoltage = false;
    m_lastVoltageMs = 0;
    m_baselineMv = 0;
    m_peakChargingMv = 0;
    m_hasPercent = false;
    m_lastPercentMs = 0;
    m_lastClimbMs = 0;
    m_baselinePct = 0;
    m_peakChargingPct = 0;
}

} // namespace bw
