#include <QtTest>
#include "providers/CompxProtocol.h"

class TestCompxProtocol : public QObject {
    Q_OBJECT
private slots:
    void testBuildRequestAndChecksum() {
        auto onlineReq = bw::compx::buildRequest(bw::compx::kCmdOnline);
        QCOMPARE(onlineReq[0], uint8_t{0x08});
        QCOMPARE(onlineReq[1], uint8_t{0x03});
        QCOMPARE(onlineReq[16], uint8_t{0x4a});

        auto battReq = bw::compx::buildRequest(bw::compx::kCmdBattery);
        QCOMPARE(battReq[16], uint8_t{0x49});

        auto eepromReq = bw::compx::buildRequest(bw::compx::kCmdGetEeprom, 0x000a, 10);
        QCOMPARE(eepromReq[3], uint8_t{0x00});
        QCOMPARE(eepromReq[4], uint8_t{0x0a});
        QCOMPARE(eepromReq[5], uint8_t{0x0a});
        QCOMPARE(eepromReq[16], uint8_t{0x31});
    }

    void testParseRealOnlineDumps() {
        const std::array<uint8_t, 17> asleep = {0x08,0x03,0x00,0x00,0x00,0x01,0x00,0x95,0x28,0xbb,0,0,0,0,0,0,0xd1};
        const std::array<uint8_t, 17> awake  = {0x08,0x03,0x00,0x00,0x00,0x01,0x01,0x95,0x28,0xbb,0,0,0,0,0,0,0xd0};
        QCOMPARE(bw::compx::parseOnlineResponse(asleep), std::optional<bool>{false});
        QCOMPARE(bw::compx::parseOnlineResponse(awake),  std::optional<bool>{true});
    }

    void testParseRealBatteryDumpsAndRejectInvalid() {
        // Live VGN 3554:f505: 30%, discharging, 3729 mV
        const std::array<uint8_t, 17> live = {0x08,0x04,0x00,0x00,0x00,0x02,0x1e,0x00,0x0e,0x91,0,0,0,0,0,0,0x8a};
        auto b1 = bw::compx::parseBatteryResponse(live);
        QVERIFY(b1.has_value());
        QCOMPARE(b1->percent, 30);
        QCOMPARE(b1->charging, false);
        QCOMPARE(b1->voltageMv, 3729);

        // Reference Compx R1 Pro Max: 15%, 3574 mV
        const std::array<uint8_t, 17> ref = {0x08,0x04,0x00,0x00,0x00,0x02,0x0f,0x00,0x0d,0xf6,0,0,0,0,0,0,0x35};
        auto b2 = bw::compx::parseBatteryResponse(ref);
        QVERIFY(b2.has_value());
        QCOMPARE(b2->percent, 15);
        QCOMPARE(b2->voltageMv, 3574);

        // Reject bogus 0% + 0mV sleep-race frame, bad checksum, non-zero status
        const std::array<uint8_t, 17> zeroBogus = {0x08,0x04,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x00,0,0,0,0,0,0,0x47};
        QVERIFY(!bw::compx::parseBatteryResponse(zeroBogus).has_value());
        auto badCrc = live;
        badCrc[16] ^= 0x01;
        QVERIFY(!bw::compx::parseBatteryResponse(badCrc).has_value());
        auto badStatus = live;
        badStatus[2] = 0x01;
        badStatus[16] = bw::compx::calcCrc(std::span<const uint8_t>(badStatus).first(16));
        QVERIFY(!bw::compx::parseBatteryResponse(badStatus).has_value());
    }

    void testParseEepromPollingRateAndPixArtDpi() {
        std::array<uint8_t, 48> img{};
        auto putPair = [&](size_t at, uint8_t v) {
            img[at] = v;
            img[at + 1] = bw::compx::calcCrc(std::span<const uint8_t>(&v, 1));
        };
        auto putDpi = [&](size_t stage, uint32_t dx, uint32_t dy) {
            uint32_t rx = dx / 50 - 1;
            uint32_t ry = dy / 50 - 1;
            uint8_t ex = static_cast<uint8_t>((((ry >> 8) & 3) << 6) | (((rx >> 8) & 3) << 2));
            uint8_t trio[3] = {static_cast<uint8_t>(rx & 0xFF), static_cast<uint8_t>(ry & 0xFF), ex};
            size_t at = 12 + stage * 4;
            img[at] = trio[0];
            img[at + 1] = trio[1];
            img[at + 2] = trio[2];
            img[at + 3] = bw::compx::calcCrc(trio);
        };
        putPair(0, 1); // 1000 Hz
        putPair(2, 4); // 4 stages
        putPair(4, 2); // active = stage 2 (1600)
        putDpi(0, 400, 400);
        putDpi(1, 800, 800);
        putDpi(2, 1600, 1600);
        putDpi(3, 3200, 3200);

        auto s = bw::compx::parseEepromImage(img);
        QCOMPARE(s.pollingRateHz, std::optional<int>{1000});
        QCOMPARE(s.activeDpiX, std::optional<int>{1600});
        QCOMPARE(s.activeDpiY, std::optional<int>{1600});
        QCOMPARE(s.dpiStages, (QList<int>{400, 800, 1600, 3200}));

        // Corrupt rate CRC -> pollingRateHz becomes nullopt; asymmetric DPI X != Y decodes both
        img[1] ^= 0xFF;
        putDpi(2, 1600, 800);
        auto s2 = bw::compx::parseEepromImage(img);
        QVERIFY(!s2.pollingRateHz.has_value());
        QCOMPARE(s2.activeDpiX, std::optional<int>{1600});
        QCOMPARE(s2.activeDpiY, std::optional<int>{800});
    }

    void testCorruptStagesCrcDoesNotClobberActiveDpi() {
        std::array<uint8_t, 48> img{};
        auto putPair = [&](size_t at, uint8_t v) {
            img[at] = v;
            img[at + 1] = bw::compx::calcCrc(std::span<const uint8_t>(&v, 1));
        };
        auto putDpi = [&](size_t stage, uint32_t d) {
            uint32_t r = d / 50 - 1;
            uint8_t ex = static_cast<uint8_t>((((r >> 8) & 3) << 6) | (((r >> 8) & 3) << 2));
            uint8_t trio[3] = {static_cast<uint8_t>(r & 0xFF), static_cast<uint8_t>(r & 0xFF), ex};
            size_t at = 12 + stage * 4;
            img[at] = trio[0]; img[at + 1] = trio[1]; img[at + 2] = trio[2];
            img[at + 3] = bw::compx::calcCrc(trio);
        };
        putPair(0, 1);
        putPair(2, 4);
        putPair(4, 2); // active = stage 2 (1600)
        putDpi(0, 400); putDpi(1, 800); putDpi(2, 1600); putDpi(3, 3200);

        // Corrupt stages CRC byte -> must NOT clamp active=2 down to stage 0 (400 DPI)
        img[3] ^= 0xFF;
        auto s = bw::compx::parseEepromImage(img);
        QVERIFY(!s.activeDpiX.has_value());
        QVERIFY(!s.activeDpiY.has_value());
    }
};

QTEST_MAIN(TestCompxProtocol)
#include "test_compx_protocol.moc"
