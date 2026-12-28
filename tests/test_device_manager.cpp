#include <QtTest>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <mutex>

#include "core/ConfigStore.h"
#include "core/DeviceManager.h"
#include "core/DischargeCycleTracker.h"
#include "providers/IDeviceProvider.h"

namespace {

class MockProvider : public bw::IDeviceProvider {
public:
    explicit MockProvider(QString type) : m_type(std::move(type)) {}

    QString providerType() const override { return m_type; }

    QList<bw::DiscoveredDevice> discover() override {
        std::lock_guard lock(m_mu);
        return m_discovered;
    }

    std::optional<bw::DeviceReading> pollDevice(const QString &sourceId, bool) override {
        std::lock_guard lock(m_mu);
        m_pollCount++;
        auto it = m_readings.constFind(sourceId);
        if (it == m_readings.constEnd()) {
            return std::nullopt;
        }
        return it.value();
    }

    int pollCount() const {
        std::lock_guard lock(m_mu);
        return m_pollCount;
    }

    void setDiscovered(QList<bw::DiscoveredDevice> list) {
        std::lock_guard lock(m_mu);
        m_discovered = std::move(list);
    }

    void setReading(const QString &sourceId, const bw::DeviceReading &r) {
        std::lock_guard lock(m_mu);
        m_readings.insert(sourceId, r);
    }

private:
    QString m_type;
    mutable std::mutex m_mu;
    int m_pollCount = 0;
    QList<bw::DiscoveredDevice> m_discovered;
    QMap<QString, bw::DeviceReading> m_readings;
};

} // namespace

class TestDeviceManager : public QObject {
    Q_OBJECT
private slots:
    void testFirstRunAutoAddsCompxDevice() {
        QTemporaryDir dir;
        auto cfgStore = std::make_shared<bw::ConfigStore>(dir.filePath(QStringLiteral("config.json")));
        auto tracker = std::make_shared<bw::DischargeCycleTracker>(dir.filePath(QStringLiteral("state.json")));
        auto compx = std::make_shared<MockProvider>(QStringLiteral("compx_17b"));

        bw::DiscoveredDevice vgn;
        vgn.id = QStringLiteral("vgn-dragonfly");
        vgn.defaultName = QStringLiteral("VGN Dragonfly");
        vgn.icon = bw::IconType::Mouse;
        vgn.provider = QStringLiteral("compx_17b");
        vgn.sourceId = QStringLiteral("vgn-dragonfly");
        vgn.connected = true;
        compx->setDiscovered({vgn});

        bw::DeviceReading active;
        active.state = bw::DeviceState::Active;
        active.batteryPercent = 30;
        active.voltageMv = 3729;
        active.pollingRateHz = 1000;
        active.activeDpiX = 1600;
        active.activeDpiY = 1600;
        compx->setReading(QStringLiteral("vgn-dragonfly"), active);

        bw::DeviceManager mgr(cfgStore, tracker, {compx});
        mgr.initialize();

        QCOMPARE(mgr.rowCount(), 1);
        QVERIFY(cfgStore->exists());
        QTRY_COMPARE_WITH_TIMEOUT(
            mgr.data(mgr.index(0), bw::DeviceManager::BatteryPercentRole).toInt(), 30, 2000);
        mgr.shutdown();
    }

    void testAddRenameRemoveAndModelRoles() {
        QTemporaryDir dir;
        auto cfgStore = std::make_shared<bw::ConfigStore>(dir.filePath(QStringLiteral("config.json")));
        auto tracker = std::make_shared<bw::DischargeCycleTracker>(dir.filePath(QStringLiteral("state.json")));
        auto compx = std::make_shared<MockProvider>(QStringLiteral("compx_17b"));
        auto upower = std::make_shared<MockProvider>(QStringLiteral("upower"));

        bw::DeviceReading rMouse;
        rMouse.state = bw::DeviceState::Active;
        rMouse.batteryPercent = 30;
        rMouse.voltageMv = 3729;
        rMouse.pollingRateHz = 1000;
        rMouse.activeDpiX = 1600;
        rMouse.activeDpiY = 1600;
        compx->setReading(QStringLiteral("vgn-dragonfly"), rMouse);

        bw::DeviceReading rHeadset;
        rHeadset.state = bw::DeviceState::Active;
        rHeadset.batteryPercent = 92;
        upower->setReading(QStringLiteral("/org/freedesktop/UPower/devices/headset_1"), rHeadset);

        bw::AppConfig initial;
        initial.devices.append({QStringLiteral("vgn-dragonfly"), QStringLiteral("compx_17b"),
                                QStringLiteral("vgn-dragonfly"), QStringLiteral("VGN Dragonfly"),
                                bw::IconType::Mouse, QStringLiteral("https://hub.atk.pro/")});
        QVERIFY(cfgStore->saveAtomic(initial));

        bw::DeviceManager mgr(cfgStore, tracker, {compx, upower});
        QSignalSpy countSpy(&mgr, &bw::DeviceManager::countChanged);
        mgr.initialize();

        QCOMPARE(mgr.rowCount(), 1);
        QVERIFY(mgr.addDevice({QStringLiteral("headset-1"), QStringLiteral("upower"),
                               QStringLiteral("/org/freedesktop/UPower/devices/headset_1"),
                               QStringLiteral("Sony XM5"), bw::IconType::Headphones, QString()}));
        QCOMPARE(mgr.rowCount(), 2);
        QVERIFY(countSpy.count() >= 1);

        mgr.triggerPollNow(true);
        QTRY_COMPARE_WITH_TIMEOUT(
            mgr.data(mgr.index(0), bw::DeviceManager::BatteryPercentRole).toInt(), 30, 2000);

        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::PollingTextRole).toString(), QStringLiteral("1K Hz"));
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::DpiTextRole).toString(), QStringLiteral("1600 DPI"));
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::VoltageTextRole).toString(), QStringLiteral("3.73 В"));
        QVERIFY(!mgr.data(mgr.index(0), bw::DeviceManager::ActiveTimeCompactRole).toString().isEmpty());
        QVERIFY(mgr.traySummary().contains(QStringLiteral("30%")));

        QVERIFY(mgr.updateDeviceMeta(QStringLiteral("vgn-dragonfly"), QStringLiteral("My Mouse"), bw::IconType::Mouse));
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::NameRole).toString(), QStringLiteral("My Mouse"));

        QVERIFY(mgr.removeDevice(QStringLiteral("headset-1")));
        QCOMPARE(mgr.rowCount(), 1);
        QCOMPARE(cfgStore->load().devices.size(), 1);
        QCOMPARE(cfgStore->load().devices[0].displayName, QStringLiteral("My Mouse"));

        // Verify display mode switching persists and emits signal
        QSignalSpy modeSpy(&mgr, &bw::DeviceManager::minimalModeChanged);
        QCOMPARE(mgr.minimalMode(), false);
        mgr.setMinimalMode(true);
        QCOMPARE(mgr.minimalMode(), true);
        QCOMPARE(modeSpy.count(), 1);
        QCOMPARE(cfgStore->load().minimalMode, true);
        mgr.setMinimalMode(true); // no-op should not re-emit
        QCOMPARE(modeSpy.count(), 1);
        mgr.setMinimalMode(false);
        QCOMPARE(mgr.minimalMode(), false);
        QCOMPARE(modeSpy.count(), 2);
        QCOMPARE(cfgStore->load().minimalMode, false);

        mgr.shutdown();
    }

    void testSleepPreservesCachedRoleValues() {
        QTemporaryDir dir;
        auto cfgStore = std::make_shared<bw::ConfigStore>(dir.filePath(QStringLiteral("config.json")));
        auto tracker = std::make_shared<bw::DischargeCycleTracker>(dir.filePath(QStringLiteral("state.json")));
        auto compx = std::make_shared<MockProvider>(QStringLiteral("compx_17b"));

        bw::AppConfig initial;
        initial.devices.append({QStringLiteral("vgn-dragonfly"), QStringLiteral("compx_17b"),
                                QStringLiteral("vgn-dragonfly"), QStringLiteral("VGN Dragonfly"),
                                bw::IconType::Mouse, QStringLiteral("https://hub.atk.pro/")});
        QVERIFY(cfgStore->saveAtomic(initial));

        bw::DeviceReading active;
        active.state = bw::DeviceState::Active;
        active.batteryPercent = 30;
        active.voltageMv = 3729;
        active.pollingRateHz = 1000;
        active.activeDpiX = 1600;
        active.activeDpiY = 1600;
        compx->setReading(QStringLiteral("vgn-dragonfly"), active);

        bw::DeviceManager mgr(cfgStore, tracker, {compx});
        mgr.initialize();
        QTRY_COMPARE_WITH_TIMEOUT(
            mgr.data(mgr.index(0), bw::DeviceManager::BatteryPercentRole).toInt(), 30, 2000);

        bw::DeviceReading sleep;
        sleep.state = bw::DeviceState::Sleeping;
        compx->setReading(QStringLiteral("vgn-dragonfly"), sleep);
        mgr.triggerPollNow(false);

        QTRY_COMPARE_WITH_TIMEOUT(
            mgr.data(mgr.index(0), bw::DeviceManager::IsSleepingRole).toBool(), true, 2000);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::BatteryPercentRole).toInt(), 30);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::PollingTextRole).toString(), QStringLiteral("1K Hz"));
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::DpiTextRole).toString(), QStringLiteral("1600 DPI"));
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::StateLabelRole).toString(), QStringLiteral("Спить"));
        QCOMPARE(mgr.anyCharging(), false);

        QSignalSpy chargingSpy(&mgr, &bw::DeviceManager::anyChargingChanged);
        bw::DeviceReading charging;
        charging.state = bw::DeviceState::Charging;
        compx->setReading(QStringLiteral("vgn-dragonfly"), charging);
        mgr.triggerPollNow(false);

        QTRY_COMPARE_WITH_TIMEOUT(mgr.anyCharging(), true, 2000);
        QCOMPARE(chargingSpy.count(), 1);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::IsChargingRole).toBool(), true);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::BatteryPercentRole).toInt(), 30);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::StateLabelRole).toString(), QStringLiteral("Заряджається"));
        mgr.shutdown();
    }

    void testUPowerNotPolledByWorkerAndAsyncDiscoveryWorks() {
        QTemporaryDir dir;
        auto cfgStore = std::make_shared<bw::ConfigStore>(dir.filePath(QStringLiteral("config.json")));
        auto tracker = std::make_shared<bw::DischargeCycleTracker>(dir.filePath(QStringLiteral("state.json")));
        auto upower = std::make_shared<MockProvider>(QStringLiteral("upower"));

        bw::DiscoveredDevice hs;
        hs.id = QStringLiteral("upower:headset");
        hs.defaultName = QStringLiteral("Headset");
        hs.icon = bw::IconType::Headphones;
        hs.provider = QStringLiteral("upower");
        hs.sourceId = QStringLiteral("/org/freedesktop/UPower/devices/headset");
        hs.connected = true;
        upower->setDiscovered({hs});

        bw::DeviceReading r;
        r.state = bw::DeviceState::Active;
        r.batteryPercent = 88;
        upower->setReading(hs.sourceId, r);

        bw::AppConfig initial;
        initial.devices.append({hs.id, hs.provider, hs.sourceId, hs.defaultName, hs.icon, QString()});
        QVERIFY(cfgStore->saveAtomic(initial));

        bw::DeviceManager mgr(cfgStore, tracker, {upower});
        mgr.initialize();
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::BatteryPercentRole).toInt(), 88);

        const int countAfterInit = upower->pollCount();
        // Triggering worker poll must NOT poll UPower repeatedly (event-driven per spec §4.1)
        mgr.triggerPollNow(false);
        mgr.triggerPollNow(true);
        QTest::qWait(150);
        QCOMPARE(upower->pollCount(), countAfterInit);

        // Async discovery signal delivers results without blocking GUI thread
        QSignalSpy discSpy(&mgr, &bw::DeviceManager::discoveryReady);
        mgr.requestDiscovery();
        QTRY_COMPARE_WITH_TIMEOUT(discSpy.count(), 1, 2000);
        const auto list = discSpy.takeFirst().at(0).value<QList<bw::DiscoveredDevice>>();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list[0].id, hs.id);
        mgr.shutdown();
    }
};

QTEST_MAIN(TestDeviceManager)
#include "test_device_manager.moc"
