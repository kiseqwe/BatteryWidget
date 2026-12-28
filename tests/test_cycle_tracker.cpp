#include <QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ConfigStore.h"
#include "core/DischargeCycleTracker.h"

class TestCycleTracker : public QObject {
    Q_OBJECT
private slots:
    void testActiveTimeAccumulatesOnlyWhileActiveAndPausesOnSleep() {
        QTemporaryDir dir;
        bw::DischargeCycleTracker tracker(dir.filePath(QStringLiteral("state.json")));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        bw::DeviceReading active;
        active.state = bw::DeviceState::Active;
        active.batteryPercent = 80;
        active.voltageMv = 3980;
        active.pollingRateHz = 1000;
        active.activeDpiX = 1600;
        active.activeDpiY = 1600;

        tracker.updateReading(QStringLiteral("vgn"), active, t0);
        tracker.updateReading(QStringLiteral("vgn"), active, t0.addSecs(10));
        tracker.updateReading(QStringLiteral("vgn"), active, t0.addSecs(20));

        bw::DeviceReading sleep;
        sleep.state = bw::DeviceState::Sleeping;
        tracker.updateReading(QStringLiteral("vgn"), sleep, t0.addSecs(30));
        tracker.updateReading(QStringLiteral("vgn"), sleep, t0.addSecs(60));

        auto snap = tracker.snapshot(QStringLiteral("vgn"));
        QVERIFY(snap.has_value());
        QCOMPARE(snap->activeSeconds, uint64_t{20});
        QCOMPARE(snap->lastKnownLevel, std::optional<int>{80});
        QCOMPARE(snap->lastKnownPollingHz, std::optional<int>{1000});
        QCOMPARE(snap->lastKnownDpiX, std::optional<int>{1600});
    }

    void testSuspendAndClockSkewDoNotInflateActiveTime() {
        QTemporaryDir dir;
        bw::DischargeCycleTracker tracker(dir.filePath(QStringLiteral("state.json")));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        bw::DeviceReading active;
        active.state = bw::DeviceState::Active;
        active.batteryPercent = 75;

        tracker.updateReading(QStringLiteral("vgn"), active, t0);
        // 2 hours PC suspend
        tracker.updateReading(QStringLiteral("vgn"), active, t0.addSecs(7200));
        // Negative clock skew (NTP step backward)
        tracker.updateReading(QStringLiteral("vgn"), active, t0.addSecs(7080));

        auto snap = tracker.snapshot(QStringLiteral("vgn"));
        QVERIFY(snap.has_value());
        QCOMPARE(snap->activeSeconds, uint64_t{0});
    }

    void testChargingTransitionResetsCycle() {
        QTemporaryDir dir;
        bw::DischargeCycleTracker tracker(dir.filePath(QStringLiteral("state.json")));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        bw::DeviceReading r;
        r.state = bw::DeviceState::Active;
        r.batteryPercent = 40;
        tracker.updateReading(QStringLiteral("vgn"), r, t0);
        for (int s = 10; s <= 600; s += 10) {
            tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(s));
        }
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->activeSeconds, uint64_t{600});

        // Plug into charger: 40% -> 85%
        r.state = bw::DeviceState::Charging;
        r.batteryPercent = 50;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(610));
        r.batteryPercent = 85;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(620));

        // Unplug -> Active at 85% (+45% >= 5%) resets cycle
        const QDateTime unplugTime = t0.addSecs(630);
        r.state = bw::DeviceState::Active;
        tracker.updateReading(QStringLiteral("vgn"), r, unplugTime);

        auto snap = tracker.snapshot(QStringLiteral("vgn"));
        QVERIFY(snap.has_value());
        QCOMPARE(snap->activeSeconds, uint64_t{0});
        QCOMPARE(snap->cycleStartLevel, 85);
        QCOMPARE(snap->cycleStartedAt, unplugTime);

        // Also verify unplugging at >= 95% resets even if preChargeLevel was 93%
        r.batteryPercent = 93;
        tracker.updateReading(QStringLiteral("m2"), r, t0);
        tracker.updateReading(QStringLiteral("m2"), r, t0.addSecs(10));
        r.state = bw::DeviceState::Charging;
        r.batteryPercent = 96;
        tracker.updateReading(QStringLiteral("m2"), r, t0.addSecs(20));
        r.state = bw::DeviceState::Active;
        tracker.updateReading(QStringLiteral("m2"), r, t0.addSecs(30));
        QCOMPARE(tracker.snapshot(QStringLiteral("m2"))->activeSeconds, uint64_t{0});
        QCOMPARE(tracker.snapshot(QStringLiteral("m2"))->cycleStartLevel, 96);
    }

    void testReboundAndSingleSpikeDoNotResetCycle() {
        QTemporaryDir dir;
        bw::DischargeCycleTracker tracker(dir.filePath(QStringLiteral("state.json")));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        bw::DeviceReading r;
        r.state = bw::DeviceState::Active;
        r.batteryPercent = 50;
        tracker.updateReading(QStringLiteral("vgn"), r, t0);
        r.batteryPercent = 30;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(10));

        // Voltage rebound +4% repeatedly -> no reset
        r.batteryPercent = 34;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(20));
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(30));
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->activeSeconds, uint64_t{30});
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->cycleStartLevel, 50);

        // Single spike +12% then back down -> no reset
        r.batteryPercent = 42;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(40));
        r.batteryPercent = 31;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(50));
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->activeSeconds, uint64_t{50});
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->cycleStartLevel, 50);

        // Two consecutive readings >= min(30) + 10 (e.g. 45%, 45%) -> resets cycle
        r.batteryPercent = 45;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(60));
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->cycleStartLevel, 50); // 1st sample not yet confirmed
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(70));
        auto snap = tracker.snapshot(QStringLiteral("vgn"));
        QCOMPARE(snap->activeSeconds, uint64_t{0});
        QCOMPARE(snap->cycleStartLevel, 45);
    }

    void testAtomicPersistenceAndCorruptJsonFallsBackCleanly() {
        QTemporaryDir dir;
        const QString statePath = dir.filePath(QStringLiteral("nested/state.json"));
        const QString cfgPath = dir.filePath(QStringLiteral("nested/config.json"));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        {
            bw::DischargeCycleTracker tracker(statePath);
            bw::DeviceReading r;
            r.state = bw::DeviceState::Active;
            r.batteryPercent = 66;
            r.voltageMv = 3850;
            r.pollingRateHz = 4000;
            r.activeDpiX = 800;
            r.activeDpiY = 800;
            tracker.updateReading(QStringLiteral("vgn"), r, t0);
            tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(15));
            QVERIFY(tracker.saveAtomic());
        }
        {
            bw::DischargeCycleTracker reloaded(statePath);
            QVERIFY(reloaded.load());
            auto snap = reloaded.snapshot(QStringLiteral("vgn"));
            QVERIFY(snap.has_value());
            QCOMPARE(snap->activeSeconds, uint64_t{15});
            QCOMPARE(snap->lastKnownLevel, std::optional<int>{66});
            QCOMPARE(snap->lastKnownVoltageMv, std::optional<int>{3850});
            QCOMPARE(snap->lastKnownPollingHz, std::optional<int>{4000});
            QCOMPARE(snap->lastKnownDpiX, std::optional<int>{800});
        }

        bw::ConfigStore store(cfgPath);
        QVERIFY(!store.exists());
        bw::AppConfig cfg;
        cfg.windowX = 120;
        cfg.windowY = 48;
        cfg.screenName = QStringLiteral("DP-1");
        cfg.minimalMode = true;
        cfg.devices.append({QStringLiteral("vgn-dragonfly"), QStringLiteral("compx_17b"),
                            QStringLiteral("vgn-dragonfly"), QStringLiteral("VGN Dragonfly"),
                            bw::IconType::Mouse, QStringLiteral("https://hub.atk.pro/")});
        QVERIFY(store.saveAtomic(cfg));
        QVERIFY(store.exists());
        bw::AppConfig loadedCfg = store.load();
        QCOMPARE(loadedCfg.windowX, 120);
        QCOMPARE(loadedCfg.windowY, 48);
        QCOMPARE(loadedCfg.screenName, QStringLiteral("DP-1"));
        QCOMPARE(loadedCfg.minimalMode, true);
        QCOMPARE(loadedCfg.devices.size(), 1);
        QCOMPARE(loadedCfg.devices[0].hubUrl, QStringLiteral("https://hub.atk.pro/"));
        QCOMPARE(loadedCfg.devices[0].icon, bw::IconType::Mouse);

        // Corrupt both JSON files -> must fall back cleanly without crashing
        for (const QString &p : {statePath, cfgPath}) {
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("{bad truncated json");
        }
        bw::DischargeCycleTracker brokenTracker(statePath);
        QVERIFY(!brokenTracker.load());
        QVERIFY(!brokenTracker.snapshot(QStringLiteral("vgn")).has_value());
        QVERIFY(brokenTracker.saveAtomic());

        bw::AppConfig fallbackCfg = store.load();
        QCOMPARE(fallbackCfg.windowX, -1);
        QVERIFY(fallbackCfg.devices.isEmpty());
        QVERIFY(store.saveAtomic(cfg));
    }

    void testManualResetAndDurationFormatting() {
        QTemporaryDir dir;
        bw::DischargeCycleTracker tracker(dir.filePath(QStringLiteral("state.json")));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        bw::DeviceReading r;
        r.state = bw::DeviceState::Active;
        r.batteryPercent = 52;
        tracker.updateReading(QStringLiteral("vgn"), r, t0);
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(25));
        tracker.resetCycle(QStringLiteral("vgn"), t0.addSecs(30));

        auto snap = tracker.snapshot(QStringLiteral("vgn"));
        QVERIFY(snap.has_value());
        QCOMPARE(snap->activeSeconds, uint64_t{0});
        QCOMPARE(snap->cycleStartLevel, 52);
        QCOMPARE(snap->cycleStartedAt, t0.addSecs(30));

        QCOMPARE(bw::DischargeCycleTracker::formatCompactDuration(0), QStringLiteral("0 хв"));
        QCOMPARE(bw::DischargeCycleTracker::formatCompactDuration(2700), QStringLiteral("45 хв"));
        QCOMPARE(bw::DischargeCycleTracker::formatCompactDuration(67200), QStringLiteral("18г 40хв"));
        QCOMPARE(bw::DischargeCycleTracker::formatCompactDuration(187200), QStringLiteral("2д 4г"));

        QCOMPARE(bw::DischargeCycleTracker::formatDetailedDuration(0), QStringLiteral("0 хв"));
        QCOMPARE(bw::DischargeCycleTracker::formatDetailedDuration(2700), QStringLiteral("45 хв"));
        QCOMPARE(bw::DischargeCycleTracker::formatDetailedDuration(67200), QStringLiteral("18 год 40 хв"));
        QCOMPARE(bw::DischargeCycleTracker::formatDetailedDuration(277200), QStringLiteral("3 дн. 5 год"));
    }

    void testChargingThroughSleepToActiveResetsAndClearsPreCharge() {
        QTemporaryDir dir;
        bw::DischargeCycleTracker tracker(dir.filePath(QStringLiteral("state.json")));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        // Active at 20%, build up activeSeconds
        bw::DeviceReading r;
        r.state = bw::DeviceState::Active;
        r.batteryPercent = 20;
        tracker.updateReading(QStringLiteral("vgn"), r, t0);
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(20));
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->activeSeconds, uint64_t{20});

        // Charging to 80%, then mouse sleeps before waking Active at 80%
        r.state = bw::DeviceState::Charging;
        r.batteryPercent = 80;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(30));

        bw::DeviceReading sleep;
        sleep.state = bw::DeviceState::Sleeping;
        tracker.updateReading(QStringLiteral("vgn"), sleep, t0.addSecs(40));

        r.state = bw::DeviceState::Active;
        r.batteryPercent = 80;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(50));

        auto snap = tracker.snapshot(QStringLiteral("vgn"));
        QVERIFY(snap.has_value());
        QCOMPARE(snap->activeSeconds, uint64_t{0});
        QCOMPARE(snap->cycleStartLevel, 80);

        // Now discharge to 70%, brief +1% charge (71%) -> Sleeping -> Active(71%) -> must NOT reset,
        // and preChargeLevel must NOT leak as stale 20% to cause a bogus reset later
        r.batteryPercent = 70;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(60));
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(70));
        r.state = bw::DeviceState::Charging;
        r.batteryPercent = 71;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(80));
        tracker.updateReading(QStringLiteral("vgn"), sleep, t0.addSecs(90));
        r.state = bw::DeviceState::Active;
        r.batteryPercent = 71;
        tracker.updateReading(QStringLiteral("vgn"), r, t0.addSecs(100));
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->cycleStartLevel, 80);
    }

    void testChargingWithoutPercentStillRecordsPreChargeBaseline() {
        QTemporaryDir dir;
        bw::DischargeCycleTracker tracker(dir.filePath(QStringLiteral("state.json")));
        const QDateTime t0(QDate(2026, 12, 28), QTime(10, 0, 0), QTimeZone::utc());

        bw::DeviceReading active;
        active.state = bw::DeviceState::Active;
        active.batteryPercent = 30;
        tracker.updateReading(QStringLiteral("vgn"), active, t0);
        tracker.updateReading(QStringLiteral("vgn"), active, t0.addSecs(20));
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->activeSeconds, uint64_t{20});

        // Wired charging detected via sysfs without readable battery %
        bw::DeviceReading wiredNoPct;
        wiredNoPct.state = bw::DeviceState::Charging;
        tracker.updateReading(QStringLiteral("vgn"), wiredNoPct, t0.addSecs(30));
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->lastKnownLevel, std::optional<int>{30});
        QCOMPARE(tracker.snapshot(QStringLiteral("vgn"))->activeSeconds, uint64_t{20});

        // Unplug back to wireless Active at 45% (+15% >= 5%) -> resets cycle immediately
        active.batteryPercent = 45;
        tracker.updateReading(QStringLiteral("vgn"), active, t0.addSecs(40));
        auto snap = tracker.snapshot(QStringLiteral("vgn"));
        QVERIFY(snap.has_value());
        QCOMPARE(snap->activeSeconds, uint64_t{0});
        QCOMPARE(snap->cycleStartLevel, 45);
    }
};

QTEST_MAIN(TestCycleTracker)
#include "test_cycle_tracker.moc"
