#pragma once

#include "core/DeviceTypes.h"

#include <QDateTime>
#include <QMap>
#include <QString>
#include <cstdint>
#include <optional>

namespace bw {

class DischargeCycleTracker {
public:
    static constexpr qint64 kMaxActiveDtSeconds = 30;
    static constexpr int kChargingResetMinDelta = 5;
    static constexpr int kChargingResetHighLevel = 95;
    static constexpr int kOffPcJumpDelta = 10;
    static constexpr int kOffPcJumpConfirmCount = 2;

    explicit DischargeCycleTracker(QString stateFilePath);

    bool load();
    bool saveAtomic() const;

    void updateReading(const QString &deviceId, const DeviceReading &reading, const QDateTime &nowUtc);
    void resetCycle(const QString &deviceId, const QDateTime &nowUtc);
    void removeDevice(const QString &deviceId);

    std::optional<CycleSnapshot> snapshot(const QString &deviceId) const;

    static QString formatCompactDuration(uint64_t seconds);
    static QString formatDetailedDuration(uint64_t seconds);

private:
    struct RuntimeEntry {
        CycleSnapshot snap;
        DeviceState lastState = DeviceState::Disconnected;
        QDateTime lastTickUtc;
        std::optional<int> preChargeLevel;
        int highJumpStreak = 0;
    };

    QString m_stateFilePath;
    QMap<QString, RuntimeEntry> m_entries;
};

} // namespace bw
