#include "core/DischargeCycleTracker.h"

#include "core/I18n.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>

namespace bw {

DischargeCycleTracker::DischargeCycleTracker(QString stateFilePath)
    : m_stateFilePath(std::move(stateFilePath)) {}

bool DischargeCycleTracker::load() {
    m_entries.clear();
    QFile f(m_stateFilePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning("DischargeCycleTracker: corrupt state JSON in %s (%s)",
                 qPrintable(m_stateFilePath), qPrintable(err.errorString()));
        return false;
    }

    const QJsonObject devicesObj = doc.object().value(QStringLiteral("devices")).toObject();
    for (auto it = devicesObj.constBegin(); it != devicesObj.constEnd(); ++it) {
        if (!it.value().isObject()) {
            continue;
        }
        const QJsonObject o = it.value().toObject();
        RuntimeEntry entry;
        entry.snap.cycleStartedAt = QDateTime::fromString(
            o.value(QStringLiteral("cycle_started_at")).toString(), Qt::ISODate);
        entry.snap.cycleStartLevel = o.value(QStringLiteral("cycle_start_level")).toInt(-1);
        entry.snap.minLevelInCycle = o.value(QStringLiteral("min_level_in_cycle")).toInt(100);
        entry.snap.activeSeconds = static_cast<uint64_t>(
            std::max<qint64>(0, o.value(QStringLiteral("active_seconds")).toInteger(0)));
        if (o.contains(QStringLiteral("last_known_level")) && o.value(QStringLiteral("last_known_level")).isDouble()) {
            entry.snap.lastKnownLevel = o.value(QStringLiteral("last_known_level")).toInt();
        }
        if (o.contains(QStringLiteral("last_known_voltage_mv")) && o.value(QStringLiteral("last_known_voltage_mv")).isDouble()) {
            entry.snap.lastKnownVoltageMv = o.value(QStringLiteral("last_known_voltage_mv")).toInt();
        }
        if (o.contains(QStringLiteral("last_known_polling_hz")) && o.value(QStringLiteral("last_known_polling_hz")).isDouble()) {
            entry.snap.lastKnownPollingHz = o.value(QStringLiteral("last_known_polling_hz")).toInt();
        }
        if (o.contains(QStringLiteral("last_known_dpi_x")) && o.value(QStringLiteral("last_known_dpi_x")).isDouble()) {
            entry.snap.lastKnownDpiX = o.value(QStringLiteral("last_known_dpi_x")).toInt();
        }
        if (o.contains(QStringLiteral("last_known_dpi_y")) && o.value(QStringLiteral("last_known_dpi_y")).isDouble()) {
            entry.snap.lastKnownDpiY = o.value(QStringLiteral("last_known_dpi_y")).toInt();
        }
        entry.snap.lastSeenAt = QDateTime::fromString(
            o.value(QStringLiteral("last_seen_at")).toString(), Qt::ISODate);
        m_entries.insert(it.key(), entry);
    }
    return true;
}

bool DischargeCycleTracker::saveAtomic() const {
    const QFileInfo fi(m_stateFilePath);
    if (!QDir().mkpath(fi.absolutePath())) {
        return false;
    }

    QJsonObject devicesObj;
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
        const CycleSnapshot &s = it.value().snap;
        QJsonObject o;
        if (s.cycleStartedAt.isValid()) {
            o.insert(QStringLiteral("cycle_started_at"), s.cycleStartedAt.toUTC().toString(Qt::ISODate));
        }
        o.insert(QStringLiteral("cycle_start_level"), s.cycleStartLevel);
        o.insert(QStringLiteral("min_level_in_cycle"), s.minLevelInCycle);
        o.insert(QStringLiteral("active_seconds"), static_cast<qint64>(s.activeSeconds));
        if (s.lastKnownLevel.has_value())     o.insert(QStringLiteral("last_known_level"), *s.lastKnownLevel);
        if (s.lastKnownVoltageMv.has_value()) o.insert(QStringLiteral("last_known_voltage_mv"), *s.lastKnownVoltageMv);
        if (s.lastKnownPollingHz.has_value()) o.insert(QStringLiteral("last_known_polling_hz"), *s.lastKnownPollingHz);
        if (s.lastKnownDpiX.has_value())      o.insert(QStringLiteral("last_known_dpi_x"), *s.lastKnownDpiX);
        if (s.lastKnownDpiY.has_value())      o.insert(QStringLiteral("last_known_dpi_y"), *s.lastKnownDpiY);
        if (s.lastSeenAt.isValid()) {
            o.insert(QStringLiteral("last_seen_at"), s.lastSeenAt.toUTC().toString(Qt::ISODate));
        }
        devicesObj.insert(it.key(), o);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("devices"), devicesObj);

    QSaveFile sf(m_stateFilePath);
    if (!sf.open(QIODevice::WriteOnly)) {
        return false;
    }
    sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return sf.commit();
}

void DischargeCycleTracker::updateReading(const QString &deviceId,
                                          const DeviceReading &reading,
                                          const QDateTime &nowUtc) {
    RuntimeEntry &entry = m_entries[deviceId];
    CycleSnapshot &snap = entry.snap;

    const bool hadTick = entry.lastTickUtc.isValid();
    const qint64 dt = hadTick ? entry.lastTickUtc.secsTo(nowUtc) : 0;

    // Accumulate active discharge time ONLY when continuously Active with safe dt (no suspend/clock skew)
    if (hadTick && entry.lastState == DeviceState::Active && reading.state == DeviceState::Active &&
        dt > 0 && dt <= kMaxActiveDtSeconds) {
        snap.activeSeconds += static_cast<uint64_t>(dt);
    }

    // Preserve cached telemetry whenever newly provided
    if (reading.voltageMv.has_value())     snap.lastKnownVoltageMv = reading.voltageMv;
    if (reading.pollingRateHz.has_value()) snap.lastKnownPollingHz = reading.pollingRateHz;
    if (reading.activeDpiX.has_value())    snap.lastKnownDpiX = reading.activeDpiX;
    if (reading.activeDpiY.has_value())    snap.lastKnownDpiY = reading.activeDpiY;
    if (reading.state == DeviceState::Active || reading.state == DeviceState::Charging) {
        snap.lastSeenAt = nowUtc;
    }

    // Record pre-charge baseline even if a wired charging reading has no live % (e.g. udev EACCES fallback)
    if (reading.state == DeviceState::Charging && !reading.batteryPercent.has_value()) {
        if (!entry.preChargeLevel.has_value() && snap.lastKnownLevel.has_value()) {
            entry.preChargeLevel = *snap.lastKnownLevel;
        }
        entry.highJumpStreak = 0;
    }

    if (reading.batteryPercent.has_value()) {
        const int level = std::clamp(*reading.batteryPercent, 0, 100);

        // First initialization of cycle for a new device
        if (!snap.cycleStartedAt.isValid() || snap.cycleStartLevel < 0) {
            snap.cycleStartedAt = nowUtc;
            snap.cycleStartLevel = level;
            snap.minLevelInCycle = level;
            snap.activeSeconds = 0;
        }

        if (reading.state == DeviceState::Charging) {
            if (!entry.preChargeLevel.has_value()) {
                entry.preChargeLevel = snap.lastKnownLevel.value_or(level);
            }
            entry.highJumpStreak = 0;
        } else if (reading.state == DeviceState::Active) {
            // Explicit charging session ended (direct Charging->Active or via Sleeping/Disconnected)
            if (entry.preChargeLevel.has_value()) {
                const int pre = *entry.preChargeLevel;
                if (level >= pre + kChargingResetMinDelta || level >= kChargingResetHighLevel) {
                    snap.cycleStartedAt = nowUtc;
                    snap.cycleStartLevel = level;
                    snap.minLevelInCycle = level;
                    snap.activeSeconds = 0;
                } else if (level < snap.minLevelInCycle) {
                    snap.minLevelInCycle = level;
                }
                entry.preChargeLevel.reset();
                entry.highJumpStreak = 0;
            } else {
                // Off-PC charging detection with voltage-rebound protection
                if (level >= snap.minLevelInCycle + kOffPcJumpDelta) {
                    entry.highJumpStreak += 1;
                    if (entry.highJumpStreak >= kOffPcJumpConfirmCount) {
                        snap.cycleStartedAt = nowUtc;
                        snap.cycleStartLevel = level;
                        snap.minLevelInCycle = level;
                        snap.activeSeconds = 0;
                        entry.highJumpStreak = 0;
                    }
                } else {
                    entry.highJumpStreak = 0;
                    if (level < snap.minLevelInCycle) {
                        snap.minLevelInCycle = level;
                    }
                }
            }
        }

        snap.lastKnownLevel = level;
    }

    entry.lastState = reading.state;
    entry.lastTickUtc = nowUtc;
}

void DischargeCycleTracker::resetCycle(const QString &deviceId, const QDateTime &nowUtc) {
    RuntimeEntry &entry = m_entries[deviceId];
    const int baseLevel = entry.snap.lastKnownLevel.value_or(100);
    entry.snap.cycleStartedAt = nowUtc;
    entry.snap.cycleStartLevel = baseLevel;
    entry.snap.minLevelInCycle = baseLevel;
    entry.snap.activeSeconds = 0;
    entry.preChargeLevel.reset();
    entry.highJumpStreak = 0;
}

void DischargeCycleTracker::removeDevice(const QString &deviceId) {
    m_entries.remove(deviceId);
}

std::optional<CycleSnapshot> DischargeCycleTracker::snapshot(const QString &deviceId) const {
    auto it = m_entries.constFind(deviceId);
    if (it == m_entries.constEnd()) {
        return std::nullopt;
    }
    return it.value().snap;
}

QString DischargeCycleTracker::formatCompactDuration(uint64_t seconds) {
    const uint64_t totalMinutes = seconds / 60;
    if (totalMinutes < 60) {
        return trText("%1m", "%1 хв").arg(totalMinutes);
    }
    const uint64_t totalHours = totalMinutes / 60;
    if (totalHours < 24) {
        const uint64_t mins = totalMinutes % 60;
        if (mins == 0) {
            return trText("%1h", "%1г").arg(totalHours);
        }
        return trText("%1h %2m", "%1г %2хв").arg(totalHours).arg(mins);
    }
    const uint64_t days = totalHours / 24;
    const uint64_t hours = totalHours % 24;
    if (hours == 0) {
        return trText("%1d", "%1д").arg(days);
    }
    return trText("%1d %2h", "%1д %2г").arg(days).arg(hours);
}

QString DischargeCycleTracker::formatDetailedDuration(uint64_t seconds) {
    const uint64_t totalMinutes = seconds / 60;
    if (totalMinutes < 60) {
        return trText("%1 min", "%1 хв").arg(totalMinutes);
    }
    const uint64_t totalHours = totalMinutes / 60;
    if (totalHours < 24) {
        const uint64_t mins = totalMinutes % 60;
        if (mins == 0) {
            return trText("%1 hr", "%1 год").arg(totalHours);
        }
        return trText("%1 hr %2 min", "%1 год %2 хв").arg(totalHours).arg(mins);
    }
    const uint64_t days = totalHours / 24;
    const uint64_t hours = totalHours % 24;
    if (hours == 0) {
        return trText("%1 d", "%1 дн.").arg(days);
    }
    return trText("%1 d %2 hr", "%1 дн. %2 год").arg(days).arg(hours);
}

} // namespace bw
