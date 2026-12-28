#include "core/ProfileRegistry.h"
#include "providers/AuroraHidProvider.h"
#include "providers/CompxHidProvider.h"
#include "providers/CompxProtocol.h"
#include "providers/HyperXHidProvider.h"
#include "providers/LogitechHidppProvider.h"
#include "providers/RazerHidProvider.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <cstring>
#include <functional>
#include <queue>
#include <vector>

using namespace bw;

namespace {

QByteArray fromHex(const char *hex) {
    return QByteArray::fromHex(QByteArray(hex));
}

class ScriptedHidHandle : public IHidHandle {
public:
    using HandlerFn = std::function<void(std::span<const uint8_t>)>;
    using FeatureGetFn = std::function<int(std::span<uint8_t>)>;

    HandlerFn onWrite;
    HandlerFn onOutput;
    HandlerFn onFeatureSend;
    FeatureGetFn onFeatureGet;
    std::queue<std::vector<uint8_t>> rxQueue;

    int writeReport(std::span<const uint8_t> data) override {
        if (onWrite) onWrite(data);
        return static_cast<int>(data.size());
    }

    int sendOutputReport(std::span<const uint8_t> data) override {
        if (onOutput) onOutput(data);
        return static_cast<int>(data.size());
    }

    int readReport(std::span<uint8_t> out, int) override {
        if (rxQueue.empty()) return 0;
        const auto pkt = std::move(rxQueue.front());
        rxQueue.pop();
        const size_t n = std::min(out.size(), pkt.size());
        std::memcpy(out.data(), pkt.data(), n);
        return static_cast<int>(n);
    }

    int sendFeatureReport(std::span<const uint8_t> data) override {
        if (onFeatureSend) onFeatureSend(data);
        return static_cast<int>(data.size());
    }

    int getFeatureReport(std::span<uint8_t> buf) override {
        if (onFeatureGet) return onFeatureGet(buf);
        return 0;
    }
};

class ScriptedHidTransport : public IHidTransport {
public:
    QList<HidNodeInfo> nodes;
    std::function<std::unique_ptr<IHidHandle>(const QString &)> openFactory;

    QList<HidNodeInfo> enumerateNodes() override { return nodes; }

    std::unique_ptr<IHidHandle> openNode(const QString &devPath, int *errnoOut = nullptr) override {
        if (errnoOut) *errnoOut = 0;
        if (openFactory) return openFactory(devPath);
        return nullptr;
    }
};

} // namespace

class TestBrandProviders : public QObject {
    Q_OBJECT

private slots:
    void testDescriptorUsagePageAndReportId() {
        // Usage Page (0xFF43) = 06 43 FF, Usage (0x0202) = 0A 02 02, Report ID (0x11) = 85 11
        const QByteArray desc = fromHex("0643ff0a0202a1018511951375088102c0");
        QVERIFY(IHidTransport::descriptorHasUsagePage(desc, 0xFF43));
        QVERIFY(!IHidTransport::descriptorHasUsagePage(desc, 0xFFC0));
        QVERIFY(IHidTransport::descriptorHasReportId(desc, 0x11));
        QVERIFY(!IHidTransport::descriptorHasReportId(desc, 0x08));

        // 1-byte usage page (Consumer 0x0C) = 05 0C
        const QByteArray desc1 = fromHex("050c0901a1018506c0");
        QVERIFY(IHidTransport::descriptorHasUsagePage(desc1, 0x000C));
        QVERIFY(IHidTransport::descriptorHasReportId(desc1, 0x06));
    }

    void testG435PureProtocol() {
        // Real captured 046d:0acb reply -> 4146 mV (95%)
        const QByteArray okBuf = fromHex("06504901c875480d00070006820032100000ffffff");
        const auto mv = logitech::g435ParseBatteryMv(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(okBuf.constData()),
                                     static_cast<size_t>(okBuf.size())));
        QVERIFY(mv.has_value());
        QCOMPARE(*mv, uint16_t(4146));
        QCOMPARE(logitech::g435MillivoltsToPercent(*mv), 95);

        // Mode 0 garbage value (210 mV) rejected by g435ParseBatteryMv
        const QByteArray badBuf = fromHex("06504901c0d64300000700068200d2000000ffff");
        const auto badSpan = std::span<const uint8_t>(
            reinterpret_cast<const uint8_t *>(badBuf.constData()), static_cast<size_t>(badBuf.size()));
        QCOMPARE(logitech::g435ParseBatteryRaw(badSpan), std::optional<uint16_t>(210));
        QVERIFY(!logitech::g435ParseBatteryMv(badSpan).has_value());

        // Remote replies
        const QByteArray connBuf = fromHex("0650490ec2000000000200e301ffff");
        QCOMPARE(logitech::g435ParseRemoteValue(
                     std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(connBuf.constData()),
                                              static_cast<size_t>(connBuf.size())),
                     logitech::kG435RemoteGetConnect),
                 std::optional<uint8_t>(1));

        // CRC-16/XMODEM test vector ("123456789" -> 0x31C3)
        const std::array<uint8_t, 9> vec{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        QCOMPARE(logitech::g435Crc16Xmodem(vec), uint16_t(0x31C3));

        // 0adf frame CRC verification
        const std::array<uint8_t, 1> body{0x01};
        const auto frame = logitech::g435AdfFrame(0x84, body);
        QCOMPARE(frame[0], uint8_t(0x84));
        QCOMPARE(frame[1], uint8_t(0x01));
        auto zeroed = frame;
        zeroed[2] = 0;
        zeroed[3] = 0;
        const uint16_t crc = logitech::g435Crc16Xmodem(zeroed);
        QCOMPARE(frame[2], static_cast<uint8_t>(crc & 0xFF));
        QCOMPARE(frame[3], static_cast<uint8_t>((crc >> 8) & 0xFF));
    }

    void testG435AcbEndToEndAndAudioGating() {
        QTemporaryDir asoundDir;
        QVERIFY(asoundDir.isValid());
        QDir root(asoundDir.path());
        QVERIFY(root.mkpath(QStringLiteral("card2/pcm0p/sub0")));
        {
            QFile f(root.filePath(QStringLiteral("card2/usbid")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("046d:0acb\n");
        }
        {
            QFile f(root.filePath(QStringLiteral("card2/pcm0p/sub0/status")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("closed\n");
        }
        QVERIFY(!logitech::isG435AudioBusy(asoundDir.path()));

        // Mock 046d:0acb dongle verifying command order & guaranteed bootloader exit
        auto transport = std::make_shared<ScriptedHidTransport>();
        HidNodeInfo node;
        node.devPath = QStringLiteral("/dev/hidraw9");
        node.vendorId = 0x046D;
        node.productId = 0x0ACB;
        node.hidName = QStringLiteral("G435 Wireless Gaming Headset");
        node.reportDescriptor = fromHex("06c0ff0901a1018506c0");
        node.readableWritable = true;
        transport->nodes = {node};

        QStringList events;
        int batteryQueries = 0;
        transport->openFactory = [&](const QString &) -> std::unique_ptr<IHidHandle> {
            auto h = std::make_unique<ScriptedHidHandle>();
            auto *raw = h.get();
            std::shared_ptr<std::queue<std::vector<uint8_t>>> featReplies =
                std::make_shared<std::queue<std::vector<uint8_t>>>();

            raw->onOutput = [raw, featReplies, &events, &batteryQueries](std::span<const uint8_t> d) {
                QVERIFY(d.size() == 515 && d[0] == 0x06);
                if (d[1] == 0x01 && d[2] == 0x03) {
                    events << QStringLiteral("ENTER");
                    raw->rxQueue.push({0x06, 0x5A});
                } else if (d[1] == 0x08 && d[2] == 0x03) {
                    events << QStringLiteral("EXIT");
                    raw->rxQueue.push({0x06, 0x5A});
                } else if (d[1] == 0x04 && d[2] == 0x03) {
                    raw->rxQueue.push({0x06, 0x5A});
                    // PA command starts at d[5] (after 2-byte LE length at d[3..4])
                    const uint8_t cat = d[7];
                    if (cat == logitech::kG435CatWireless && d[10] == logitech::kG435RemoteGetConnect) {
                        events << QStringLiteral("GET_CONN");
                        const QByteArray r = fromHex("0650490ec2000000000200e301ffff");
                        featReplies->push(std::vector<uint8_t>(r.begin(), r.end()));
                    } else if (cat == logitech::kG435CatWireless && d[10] == logitech::kG435RemoteSetMode) {
                        events << QStringLiteral("SET_MODE_1");
                        const QByteArray r = fromHex("0650490ec30000000003000e8300ff");
                        featReplies->push(std::vector<uint8_t>(r.begin(), r.end()));
                    } else if (cat == logitech::kG435CatOta) {
                        ++batteryQueries;
                        events << QStringLiteral("GET_BATT_%1").arg(batteryQueries);
                        // First query simulates remote mode 0 (210 mV), second succeeds (4146 mV = 95%)
                        const QByteArray r = (batteryQueries == 1)
                                                 ? fromHex("06504901c0d64300000700068200d2000000ffff")
                                                 : fromHex("06504901c875480d00070006820032100000ffffff");
                        featReplies->push(std::vector<uint8_t>(r.begin(), r.end()));
                    }
                }
            };
            raw->onFeatureGet = [featReplies](std::span<uint8_t> buf) -> int {
                if (featReplies->empty()) {
                    buf[0] = 0x06;
                    buf[1] = 0xFF;
                    return 64;
                }
                const auto pkt = std::move(featReplies->front());
                featReplies->pop();
                const size_t n = std::min(buf.size(), pkt.size());
                std::memcpy(buf.data(), pkt.data(), n);
                return static_cast<int>(n);
            };
            return h;
        };

        LogitechHidppProvider provider(transport, asoundDir.path());
        const auto discovered = provider.discover();
        QCOMPARE(discovered.size(), 1);
        QCOMPARE(discovered[0].defaultName, QStringLiteral("Logitech G435"));
        QCOMPARE(discovered[0].icon, IconType::Headphones);
        QCOMPARE(discovered[0].sourceId, QStringLiteral("g435:0acb"));
        QCOMPARE(discovered[0].batteryPercent, std::optional<int>(95));

        // Verify strict safety sequence: ENTER -> GET_CONN -> GET_BATT_1 -> SET_MODE_1 -> GET_BATT_2 -> EXIT
        const QStringList expected{
            QStringLiteral("ENTER"), QStringLiteral("GET_CONN"),
            QStringLiteral("GET_BATT_1"), QStringLiteral("SET_MODE_1"),
            QStringLiteral("GET_BATT_2"), QStringLiteral("EXIT"),
        };
        QCOMPARE(events, expected);

        // Subsequent non-forced poll must use cache without touching bootloader
        const int countBefore = events.size();
        const auto cached = provider.pollDevice(QStringLiteral("g435:0acb"), false);
        QVERIFY(cached.has_value());
        QCOMPARE(cached->batteryPercent, std::optional<int>(95));
        QCOMPARE(events.size(), countBefore);

        // Verify RUNNING PCM state is detected as audio busy
        {
            QFile f(root.filePath(QStringLiteral("card2/pcm0p/sub0/status")));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("state: RUNNING\n");
        }
        QVERIFY(logitech::isG435AudioBusy(asoundDir.path()));
    }

    void testLogitechHidpp20UnifiedAndAdc() {
        // Unified Battery 0x1004: 78%, level good, status 1 (recharging)
        const std::array<uint8_t, 4> unified{78, 0x04, 0x01, 0x00};
        const auto ub = logitech::hidppDecipherUnifiedBattery(unified);
        QVERIFY(ub.has_value());
        QCOMPARE(ub->percent, 78);
        QVERIFY(ub->charging);

        // ADC Measurement 0x1F20: 4067 mV (~90%), flags 0x01 (discharging)
        const std::array<uint8_t, 3> adc{0x0F, 0xE3, 0x01};
        const auto ab = logitech::hidppDecipherAdcMeasurement(adc);
        QVERIFY(ab.has_value());
        QCOMPARE(ab->percent, 90);
        QVERIFY(!ab->charging);
        QCOMPARE(ab->voltageMv, std::optional<int>(4067));

        // End-to-end HID++ 2.0 mouse discovery & poll (Unified Battery 0x1004 at feature index 0x07)
        auto transport = std::make_shared<ScriptedHidTransport>();
        HidNodeInfo node;
        node.devPath = QStringLiteral("/dev/hidraw5");
        node.vendorId = 0x046D;
        node.productId = 0xC094; // G Pro X Superlight
        node.hidName = QStringLiteral("Logitech G PRO X SUPERLIGHT");
        node.reportDescriptor = fromHex("0600ff0902a1018511c0");
        node.readableWritable = true;
        transport->nodes = {node};

        transport->openFactory = [](const QString &) -> std::unique_ptr<IHidHandle> {
            auto h = std::make_unique<ScriptedHidHandle>();
            auto *raw = h.get();
            raw->onWrite = [raw](std::span<const uint8_t> req) {
                std::vector<uint8_t> resp(20, 0);
                resp[0] = 0x11;
                resp[1] = req[1];
                resp[2] = req[2];
                resp[3] = req[3];
                if (req[2] == 0x00) {
                    const uint16_t feat = static_cast<uint16_t>((uint16_t(req[4]) << 8) | req[5]);
                    if (feat == logitech::kFeatureUnifiedBattery) resp[4] = 0x07;
                    else if (feat == logitech::kFeatureDeviceName) resp[4] = 0x03;
                    raw->rxQueue.push(resp);
                } else if (req[2] == 0x07) {
                    resp[4] = 64; // 64%
                    resp[5] = 0x04;
                    resp[6] = 0x00; // discharging
                    raw->rxQueue.push(resp);
                } else if (req[2] == 0x03 && (req[3] & 0xF0) == 0x00) {
                    resp[4] = 10; // "Superlight"
                    raw->rxQueue.push(resp);
                } else if (req[2] == 0x03 && (req[3] & 0xF0) == 0x10) {
                    std::memcpy(resp.data() + 4, "Superlight", 10);
                    raw->rxQueue.push(resp);
                } else if (req[2] == 0x03 && (req[3] & 0xF0) == 0x20) {
                    resp[4] = 3; // Mouse
                    raw->rxQueue.push(resp);
                }
            };
            return h;
        };

        LogitechHidppProvider provider(transport);
        const auto devs = provider.discover();
        QCOMPARE(devs.size(), 1);
        QCOMPARE(devs[0].defaultName, QStringLiteral("Superlight"));
        QCOMPARE(devs[0].icon, IconType::Mouse);
        QCOMPARE(devs[0].batteryPercent, std::optional<int>(64));

        const auto poll = provider.pollDevice(devs[0].sourceId, false);
        QVERIFY(poll.has_value());
        QCOMPARE(poll->state, DeviceState::Active);
        QCOMPARE(poll->batteryPercent, std::optional<int>(64));
    }

    void testRazerHidProtocolAndProvider() {
        const auto req = razer::buildFeatureRequest(0x1F, razer::kCmdClassPower, razer::kCmdGetBatteryLevel, 0x02);
        QCOMPARE(req[0], uint8_t(0x00));
        QCOMPARE(req[2], uint8_t(0x1F));
        QCOMPARE(req[7], uint8_t(0x07));
        QCOMPARE(req[8], uint8_t(0x80));
        QCOMPARE(razer::rawBatteryToPercent(255), 100);
        QCOMPARE(razer::rawBatteryToPercent(128), 50);

        auto transport = std::make_shared<ScriptedHidTransport>();
        HidNodeInfo node;
        node.devPath = QStringLiteral("/dev/hidraw3");
        node.vendorId = 0x1532;
        node.productId = 0x00C1; // Viper V3 Pro Wireless
        node.hidName = QStringLiteral("Razer Viper V3 Pro");
        node.readableWritable = true;
        transport->nodes = {node};

        transport->openFactory = [](const QString &) -> std::unique_ptr<IHidHandle> {
            auto h = std::make_unique<ScriptedHidHandle>();
            auto *raw = h.get();
            auto lastCmd = std::make_shared<uint8_t>(0);
            raw->onFeatureSend = [lastCmd](std::span<const uint8_t> d) {
                QVERIFY(d.size() == razer::kFeatureBufSize);
                *lastCmd = d[8]; // command_id
            };
            raw->onFeatureGet = [lastCmd](std::span<uint8_t> buf) -> int {
                std::fill(buf.begin(), buf.end(), uint8_t(0));
                uint8_t *r = buf.data() + 1;
                r[0] = razer::kStatusSuccess;
                r[1] = 0x1F;
                r[5] = 0x02;
                r[6] = razer::kCmdClassPower;
                r[7] = *lastCmd;
                r[9] = (*lastCmd == razer::kCmdGetBatteryLevel) ? uint8_t(204) : uint8_t(1); // 80%, charging
                r[88] = razer::calculateCrc(std::span<const uint8_t, razer::kReportSize>(r, razer::kReportSize));
                return static_cast<int>(razer::kFeatureBufSize);
            };
            return h;
        };

        RazerHidProvider provider(transport, /*replyWaitMs=*/0);
        const auto devs = provider.discover();
        QCOMPARE(devs.size(), 1);
        QCOMPARE(devs[0].defaultName, QStringLiteral("Razer Viper V3 Pro"));
        QCOMPARE(devs[0].icon, IconType::Mouse);
        QCOMPARE(devs[0].batteryPercent, std::optional<int>(80));

        const auto reading = provider.pollDevice(devs[0].sourceId, false);
        QVERIFY(reading.has_value());
        QCOMPARE(reading->state, DeviceState::Charging);
        QCOMPARE(reading->batteryPercent, std::optional<int>(80));
    }

    void testHyperXProtocolsAndProvider() {
        // Cloud II Wireless (HP 03f0:0696)
        const std::array<uint8_t, 20> c2Lvl{0x06, 0xFF, 0xBB, 0x02, 0x00, 0x0F, 0xA0, 72};
        const std::array<uint8_t, 20> c2Chg{0x06, 0xFF, 0xBB, 0x03, 0x01};
        const auto r2 = hyperx::parseCloud2HpBattery(c2Lvl, c2Chg);
        QVERIFY(r2.has_value());
        QCOMPARE(r2->batteryPercent, std::optional<int>(72));
        QCOMPARE(r2->voltageMv, std::optional<int>(4000));
        QCOMPARE(r2->state, DeviceState::Charging);

        // Cloud III S Wireless (03f0:02cc)
        const std::array<uint8_t, 12> c3Batt{0x0C, 0x02, 0x03, 0x01, 0x00, 0x06, 88, 0x10, 0x04};
        const std::array<uint8_t, 12> c3Chg{0x0C, 0x02, 0x03, 0x01, 0x00, 0x48, 0x00};
        const auto r3 = hyperx::parseCloud3SBattery(c3Batt, c3Chg);
        QVERIFY(r3.has_value());
        QCOMPARE(r3->batteryPercent, std::optional<int>(88));
        QCOMPARE(r3->voltageMv, std::optional<int>(4100));
        QCOMPARE(r3->state, DeviceState::Active);

        // Cloud Alpha 2 Wireless (03f0:08be)
        const std::array<uint8_t, 12> a2Batt{0x51, 0x02, 65, 0x01, 0x1A, 0x00, 0xE8, 0x0F}; // 4072 mV LE
        const auto ra2 = hyperx::parseCloudAlpha2Battery(a2Batt);
        QVERIFY(ra2.has_value());
        QCOMPARE(ra2->batteryPercent, std::optional<int>(65));
        QCOMPARE(ra2->voltageMv, std::optional<int>(4072));
        QCOMPARE(ra2->state, DeviceState::Charging);

        // Cloud Flight Wireless (0951:16c4)
        std::array<uint8_t, 20> cfResp{};
        cfResp[3] = 0x0F; cfResp[4] = 0xA0; // 4000 mV -> 100%
        const auto rcf = hyperx::parseCloudFlightBattery(cfResp);
        QVERIFY(rcf.has_value());
        QCOMPARE(rcf->batteryPercent, std::optional<int>(100));

        // End-to-end HyperX Cloud Alpha Wireless (03f0:098d)
        auto transport = std::make_shared<ScriptedHidTransport>();
        HidNodeInfo node;
        node.devPath = QStringLiteral("/dev/hidraw7");
        node.vendorId = 0x03F0;
        node.productId = 0x098D;
        node.readableWritable = true;
        transport->nodes = {node};

        transport->openFactory = [](const QString &) -> std::unique_ptr<IHidHandle> {
            auto h = std::make_unique<ScriptedHidHandle>();
            auto *raw = h.get();
            raw->onWrite = [raw](std::span<const uint8_t> d) {
                std::vector<uint8_t> resp(31, 0);
                resp[0] = 0x21; resp[1] = 0xBB; resp[2] = d[2];
                if (d[2] == 0x03) resp[3] = 0x02;      // connected (!= 0x01)
                else if (d[2] == 0x0C) resp[3] = 0x00; // not charging
                else if (d[2] == 0x0B) resp[3] = 91;   // 91%
                raw->rxQueue.push(resp);
            };
            return h;
        };

        HyperXHidProvider provider(transport, /*writeDelayMs=*/0);
        const auto devs = provider.discover();
        QCOMPARE(devs.size(), 1);
        QCOMPARE(devs[0].defaultName, QStringLiteral("HyperX Cloud Alpha Wireless"));
        QCOMPARE(devs[0].icon, IconType::Headphones);
        QCOMPARE(devs[0].batteryPercent, std::optional<int>(91));
    }

    void testAuroraWlmouseLamzuAndCompxAuto() {
        // WLmouse / Lamzu Aurora 0x83 parsing
        const QByteArray wlReply = fromHex("00a1000202008301570000"); // charging=1, 0x57 = 87%
        const auto parsedWl = aurora::parseBatteryResponse(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(wlReply.constData()),
                                     static_cast<size_t>(wlReply.size())));
        QVERIFY(parsedWl.has_value());
        QCOMPARE(parsedWl->percent, 87);
        QVERIFY(parsedWl->charging);

        // Passive WLmouse heartbeat: 03 00 <pct> <charge>
        const std::array<uint8_t, 5> hb{0x00, 0x03, 0x00, 54, 0x00};
        const auto parsedHb = aurora::parseWlmousePassiveHeartbeat(hb);
        QVERIFY(parsedHb.has_value());
        QCOMPARE(parsedHb->percent, 54);
        QVERIFY(!parsedHb->charging);

        // End-to-end WLmouse Beast X (36a7:a887)
        auto wlTransport = std::make_shared<ScriptedHidTransport>();
        HidNodeInfo wlNode;
        wlNode.devPath = QStringLiteral("/dev/hidraw4");
        wlNode.vendorId = 0x36A7;
        wlNode.productId = 0xA887;
        wlNode.reportDescriptor = fromHex("06ffff0900a101c0");
        wlNode.readableWritable = true;
        wlTransport->nodes = {wlNode};
        wlTransport->openFactory = [wlReply](const QString &) -> std::unique_ptr<IHidHandle> {
            auto h = std::make_unique<ScriptedHidHandle>();
            h->onFeatureGet = [wlReply](std::span<uint8_t> buf) -> int {
                std::memcpy(buf.data(), wlReply.constData(), static_cast<size_t>(wlReply.size()));
                return wlReply.size();
            };
            return h;
        };

        AuroraHidProvider auroraProv(wlTransport, /*featurePollDelayMs=*/0, /*passiveTimeoutMs=*/0);
        const auto wlDevs = auroraProv.discover();
        QCOMPARE(wlDevs.size(), 1);
        QCOMPARE(wlDevs[0].defaultName, QStringLiteral("WLmouse Beast X"));
        QCOMPARE(wlDevs[0].defaultHubUrl, QStringLiteral("https://hub.wlmouse.com/"));
        QCOMPARE(wlDevs[0].batteryPercent, std::optional<int>(87));

        // CompX auto-discovery for ATK F1 Ultimate (373b:1031) without any JSON profile
        ProfileRegistry emptyRegistry;
        auto atkTransport = std::make_shared<ScriptedHidTransport>();
        HidNodeInfo atkNode;
        atkNode.devPath = QStringLiteral("/dev/hidraw6");
        atkNode.vendorId = 0x373B;
        atkNode.productId = 0x1031;
        atkNode.reportDescriptor = fromHex("0602ff0902a1018508c0");
        atkNode.readableWritable = true;
        atkTransport->nodes = {atkNode};
        atkTransport->openFactory = [](const QString &) -> std::unique_ptr<IHidHandle> {
            auto h = std::make_unique<ScriptedHidHandle>();
            auto *raw = h.get();
            raw->onWrite = [raw](std::span<const uint8_t> req) {
                if (req.size() == 17 && req[0] == 0x08 && req[1] == compx::kCmdBattery) {
                    std::array<uint8_t, 17> resp{};
                    resp[0] = 0x08;
                    resp[1] = compx::kCmdBattery;
                    resp[5] = 0x04;
                    resp[6] = 83; // 83%
                    resp[7] = 0;  // discharging
                    resp[8] = 0x0F;
                    resp[9] = 0xC8; // 4040 mV
                    resp[16] = compx::calcCrc(std::span<const uint8_t>(resp.data(), 16));
                    raw->rxQueue.push(std::vector<uint8_t>(resp.begin(), resp.end()));
                }
            };
            return h;
        };

        CompxHidProvider compxProv(emptyRegistry, atkTransport);
        const auto atkDevs = compxProv.discover();
        QCOMPARE(atkDevs.size(), 1);
        QCOMPARE(atkDevs[0].defaultName, QStringLiteral("ATK F1 Ultimate"));
        QCOMPARE(atkDevs[0].defaultHubUrl, QStringLiteral("https://hub.atk.pro/"));
        QCOMPARE(atkDevs[0].batteryPercent, std::optional<int>(83));
    }
};

QTEST_MAIN(TestBrandProviders)
#include "test_brand_providers.moc"
