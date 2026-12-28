#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <cerrno>
#include <deque>
#include <functional>

#include "core/ProfileRegistry.h"
#include "providers/CompxHidProvider.h"
#include "providers/CompxProtocol.h"
#include "providers/HidTemplateProvider.h"
#include "providers/IHidTransport.h"

namespace {

QByteArray makeDescWithReportId(uint8_t rid) {
    QByteArray b;
    b.append(char(0x06)); b.append(char(0x02)); b.append(char(0xff));
    b.append(char(0x85)); b.append(char(rid));
    return b;
}

std::array<uint8_t, 48> makeSampleEeprom() {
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
    putPair(0, 1); // 1000 Hz
    putPair(2, 4);
    putPair(4, 2); // 1600 DPI
    putDpi(0, 400); putDpi(1, 800); putDpi(2, 1600); putDpi(3, 3200);
    return img;
}

class FakeHidHandle : public bw::IHidHandle {
public:
    using OnWriteFn = std::function<void(std::span<const uint8_t>, std::deque<QByteArray> &)>;
    using OnFeatureGetFn = std::function<int(std::span<uint8_t>)>;

    OnWriteFn onWrite;
    OnFeatureGetFn onFeatureGet;
    QList<QByteArray> writtenReports;
    QList<QByteArray> sentFeatureReports;
    std::deque<QByteArray> rxQueue;

    int writeReport(std::span<const uint8_t> data) override {
        writtenReports.append(QByteArray(reinterpret_cast<const char *>(data.data()), static_cast<qsizetype>(data.size())));
        if (onWrite) {
            onWrite(data, rxQueue);
        }
        return static_cast<int>(data.size());
    }

    int readReport(std::span<uint8_t> out, int) override {
        if (rxQueue.empty()) {
            return 0; // timeout
        }
        QByteArray front = rxQueue.front();
        rxQueue.pop_front();
        const size_t n = std::min(out.size(), static_cast<size_t>(front.size()));
        memcpy(out.data(), front.constData(), n);
        return static_cast<int>(n);
    }

    int sendFeatureReport(std::span<const uint8_t> data) override {
        sentFeatureReports.append(QByteArray(reinterpret_cast<const char *>(data.data()), static_cast<qsizetype>(data.size())));
        return static_cast<int>(data.size());
    }

    int getFeatureReport(std::span<uint8_t> buf) override {
        if (onFeatureGet) {
            return onFeatureGet(buf);
        }
        return 0;
    }
};

class FakeHidTransport : public bw::IHidTransport {
public:
    QList<bw::HidNodeInfo> nodes;
    QMap<QString, std::function<std::unique_ptr<bw::IHidHandle>(int *)>> openers;

    QList<bw::HidNodeInfo> enumerateNodes() override { return nodes; }

    std::unique_ptr<bw::IHidHandle> openNode(const QString &devPath, int *errnoOut) override {
        auto it = openers.constFind(devPath);
        if (it == openers.constEnd()) {
            if (errnoOut) *errnoOut = ENOENT;
            return nullptr;
        }
        return it.value()(errnoOut);
    }
};

} // namespace

class TestHidProviders : public QObject {
    Q_OBJECT
private slots:
    void testCompxSkipsUnrelatedPacketsAndReadsBatteryPlusEeprom() {
        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({QStringLiteral(BW_SOURCE_DIR "/profiles")}));

        auto transport = std::make_shared<FakeHidTransport>();
        transport->nodes.append({QStringLiteral("/dev/hidraw4"), 0x3554, 0xf505,
                                 QStringLiteral("Compx VGN Dragonfly 4K Receiver"),
                                 makeDescWithReportId(8), true});
        const auto eeprom = makeSampleEeprom();

        transport->openers[QStringLiteral("/dev/hidraw4")] = [&](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [&](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                const uint8_t cmd = tx[1];
                if (cmd == bw::compx::kCmdOnline) {
                    // Unrelated Report IDs 0x10 and 0x02 arrive before the real 0x03 reply
                    rx.push_back(QByteArray::fromHex("1001020304050607"));
                    rx.push_back(QByteArray::fromHex("02aa000000000000"));
                    rx.push_back(QByteArray::fromHex("080300000001019528bb000000000000d0"));
                } else if (cmd == bw::compx::kCmdBattery) {
                    rx.push_back(QByteArray::fromHex("0804000000021e000e910000000000008a"));
                } else if (cmd == bw::compx::kCmdGetEeprom) {
                    uint16_t addr = static_cast<uint16_t>((uint16_t(tx[3]) << 8) | tx[4]);
                    uint8_t dlen = tx[5];
                    std::array<uint8_t, 17> resp{};
                    resp[0] = 0x08; resp[1] = 0x08; resp[2] = 0x00;
                    resp[3] = tx[3]; resp[4] = tx[4]; resp[5] = dlen;
                    for (uint8_t i = 0; i < dlen && (addr + i) < eeprom.size(); ++i) {
                        resp[6 + i] = eeprom[addr + i];
                    }
                    resp[16] = bw::compx::calcCrc(std::span<const uint8_t>(resp).first(16));
                    rx.push_back(QByteArray(reinterpret_cast<const char *>(resp.data()), 17));
                }
            };
            return h;
        };

        bw::CompxHidProvider provider(reg, transport);
        auto r = provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QVERIFY(r.has_value());
        QCOMPARE(r->state, bw::DeviceState::Active);
        QCOMPARE(r->batteryPercent, std::optional<int>{30});
        QCOMPARE(r->voltageMv, std::optional<int>{3729});
        QCOMPARE(r->pollingRateHz, std::optional<int>{1000});
        QCOMPARE(r->activeDpiX, std::optional<int>{1600});
        QCOMPARE(r->activeDpiY, std::optional<int>{1600});
    }

    void testCompxSleepDoesNotSendBatteryOrEeprom() {
        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({QStringLiteral(BW_SOURCE_DIR "/profiles")}));

        auto transport = std::make_shared<FakeHidTransport>();
        transport->nodes.append({QStringLiteral("/dev/hidraw4"), 0x3554, 0xf505,
                                 QStringLiteral("VGN 4K"), makeDescWithReportId(8), true});
        QList<uint8_t> sentCmds;
        transport->openers[QStringLiteral("/dev/hidraw4")] = [&](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [&](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                sentCmds.append(tx[1]);
                if (tx[1] == bw::compx::kCmdOnline) {
                    rx.push_back(QByteArray::fromHex("080300000001009528bb000000000000d1"));
                }
            };
            return h;
        };

        bw::CompxHidProvider provider(reg, transport);
        auto r = provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QVERIFY(r.has_value());
        QCOMPARE(r->state, bw::DeviceState::Sleeping);
        QVERIFY(!r->batteryPercent.has_value());
        QCOMPARE(sentCmds, (QList<uint8_t>{bw::compx::kCmdOnline}));
    }

    void testCompxSettingsCadence15s() {
        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({QStringLiteral(BW_SOURCE_DIR "/profiles")}));

        auto transport = std::make_shared<FakeHidTransport>();
        transport->nodes.append({QStringLiteral("/dev/hidraw4"), 0x3554, 0xf505,
                                 QStringLiteral("VGN 4K"), makeDescWithReportId(8), true});
        const auto eeprom = makeSampleEeprom();
        bool awake = true;
        int eepromReads = 0;

        transport->openers[QStringLiteral("/dev/hidraw4")] = [&](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [&](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                if (tx[1] == bw::compx::kCmdOnline) {
                    rx.push_back(awake ? QByteArray::fromHex("080300000001019528bb000000000000d0")
                                       : QByteArray::fromHex("080300000001009528bb000000000000d1"));
                } else if (tx[1] == bw::compx::kCmdBattery) {
                    rx.push_back(QByteArray::fromHex("0804000000021e000e910000000000008a"));
                } else if (tx[1] == bw::compx::kCmdGetEeprom) {
                    eepromReads++;
                    uint16_t addr = static_cast<uint16_t>((uint16_t(tx[3]) << 8) | tx[4]);
                    uint8_t dlen = tx[5];
                    std::array<uint8_t, 17> resp{};
                    resp[0] = 0x08; resp[1] = 0x08; resp[3] = tx[3]; resp[4] = tx[4]; resp[5] = dlen;
                    for (uint8_t i = 0; i < dlen && (addr + i) < eeprom.size(); ++i) resp[6 + i] = eeprom[addr + i];
                    resp[16] = bw::compx::calcCrc(std::span<const uint8_t>(resp).first(16));
                    rx.push_back(QByteArray(reinterpret_cast<const char *>(resp.data()), 17));
                }
            };
            return h;
        };

        bw::CompxHidProvider provider(reg, transport);
        // 1st poll: reads EEPROM (5 chunks)
        provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QCOMPARE(eepromReads, 5);

        // 2nd immediate poll: skips EEPROM
        provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QCOMPARE(eepromReads, 5);

        // Sleep then wake -> triggers EEPROM refresh immediately
        awake = false;
        provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        awake = true;
        provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QCOMPARE(eepromReads, 10);

        // forceSettingsRefresh = true triggers EEPROM immediately
        provider.pollDevice(QStringLiteral("vgn-dragonfly"), true);
        QCOMPARE(eepromReads, 15);
    }

    void testMultiNodeSkipsPermissionDeniedAndArbitrates() {
        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({QStringLiteral(BW_SOURCE_DIR "/profiles")}));

        auto transport = std::make_shared<FakeHidTransport>();
        transport->nodes.append({QStringLiteral("/dev/hidraw4"), 0x3554, 0xf505,
                                 QStringLiteral("VGN 4K"), makeDescWithReportId(8), true});
        transport->nodes.append({QStringLiteral("/dev/hidraw6"), 0x3554, 0xf506,
                                 QStringLiteral("VGN Wired"), makeDescWithReportId(8), true});

        // Case 1: dongle Sleeping, wired Charging 82% -> arbitrates to Charging 82%
        transport->openers[QStringLiteral("/dev/hidraw4")] = [](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                if (tx[1] == bw::compx::kCmdOnline)
                    rx.push_back(QByteArray::fromHex("080300000001009528bb000000000000d1"));
            };
            return h;
        };
        transport->openers[QStringLiteral("/dev/hidraw6")] = [](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                if (tx[1] == bw::compx::kCmdBattery) {
                    // 82% (0x52), charging=1, 4120 mV (0x1018)
                    std::array<uint8_t, 17> resp = {0x08,0x04,0,0,0,0x02,0x52,0x01,0x10,0x18,0,0,0,0,0,0,0};
                    resp[16] = bw::compx::calcCrc(std::span<const uint8_t>(resp).first(16));
                    rx.push_back(QByteArray(reinterpret_cast<const char *>(resp.data()), 17));
                }
            };
            return h;
        };

        bw::CompxHidProvider provider(reg, transport);
        auto r1 = provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QVERIFY(r1.has_value());
        QCOMPARE(r1->state, bw::DeviceState::Charging);
        QCOMPARE(r1->batteryPercent, std::optional<int>{82});

        // Case 2: wired returns EACCES, dongle is Active 45% -> skips wired, returns Active 45%
        transport->nodes[1].readableWritable = false;
        transport->openers[QStringLiteral("/dev/hidraw6")] = [](int *err) {
            if (err) *err = EACCES;
            return nullptr;
        };
        transport->openers[QStringLiteral("/dev/hidraw4")] = [](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                if (tx[1] == bw::compx::kCmdOnline)
                    rx.push_back(QByteArray::fromHex("080300000001019528bb000000000000d0"));
                else if (tx[1] == bw::compx::kCmdBattery) {
                    std::array<uint8_t, 17> resp = {0x08,0x04,0,0,0,0x02,45,0x00,0x0e,0xd8,0,0,0,0,0,0,0};
                    resp[16] = bw::compx::calcCrc(std::span<const uint8_t>(resp).first(16));
                    rx.push_back(QByteArray(reinterpret_cast<const char *>(resp.data()), 17));
                }
            };
            return h;
        };

        auto r2 = provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QVERIFY(r2.has_value());
        QCOMPARE(r2->state, bw::DeviceState::Active);
        QCOMPARE(r2->batteryPercent, std::optional<int>{45});

        // Case 3: all nodes EACCES -> discover() surfaces permissionDenied + udev hint
        transport->nodes[0].readableWritable = false;
        transport->openers[QStringLiteral("/dev/hidraw4")] = [](int *err) {
            if (err) *err = EACCES;
            return nullptr;
        };
        auto discovered = provider.discover();
        QCOMPARE(discovered.size(), 1);
        QCOMPARE(discovered[0].permissionDenied, true);
        QVERIFY(discovered[0].permissionHint.contains(QStringLiteral("3554")));
    }

    void testCompxWiredChargingFallbackAndWiredFlagOverride() {
        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({QStringLiteral(BW_SOURCE_DIR "/profiles")}));

        // Case A: only wired node (3554:f506) plugged in with EACCES -> Charging without clearing cached %
        auto transport = std::make_shared<FakeHidTransport>();
        transport->nodes.append({QStringLiteral("/dev/hidraw4"), 0x3554, 0xf506,
                                 QStringLiteral("compx VGN F1 MOBA"), makeDescWithReportId(8), false});
        transport->openers[QStringLiteral("/dev/hidraw4")] = [](int *err) {
            if (err) *err = EACCES;
            return nullptr;
        };

        bw::CompxHidProvider provider(reg, transport);
        auto rA = provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QVERIFY(rA.has_value());
        QCOMPARE(rA->state, bw::DeviceState::Charging);
        QVERIFY(!rA->batteryPercent.has_value());

        // Case B: dongle present & Sleeping + wired node EACCES -> Charging wins over Sleeping
        transport->nodes.prepend({QStringLiteral("/dev/hidraw7"), 0x3554, 0xf505,
                                  QStringLiteral("VGN 4K"), makeDescWithReportId(8), true});
        transport->openers[QStringLiteral("/dev/hidraw7")] = [](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                if (tx[1] == bw::compx::kCmdOnline) {
                    rx.push_back(QByteArray::fromHex("080300000001009528bb000000000000d1"));
                }
            };
            return h;
        };
        auto rB = provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QVERIFY(rB.has_value());
        QCOMPARE(rB->state, bw::DeviceState::Charging);

        // Case C: wired node readable with firmware charging byte == 0 (e.g. 100% on cable) -> still Charging
        transport->nodes[1].readableWritable = true;
        transport->openers[QStringLiteral("/dev/hidraw4")] = [](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                if (tx[1] == bw::compx::kCmdBattery) {
                    std::array<uint8_t, 17> resp = {0x08,0x04,0,0,0,0x02,100,0x00,0x10,0x68,0,0,0,0,0,0,0};
                    resp[16] = bw::compx::calcCrc(std::span<const uint8_t>(resp).first(16));
                    rx.push_back(QByteArray(reinterpret_cast<const char *>(resp.data()), 17));
                }
            };
            return h;
        };
        auto rC = provider.pollDevice(QStringLiteral("vgn-dragonfly"));
        QVERIFY(rC.has_value());
        QCOMPARE(rC->state, bw::DeviceState::Charging);
        QCOMPARE(rC->batteryPercent, std::optional<int>{100});
    }

    void testHidTemplateOutputAndFeatureAndTimeoutSleep() {
        QTemporaryDir dir;
        auto writeProf = [&](const QString &name, const QByteArray &json) {
            QFile f(dir.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(json);
        };
        writeProf(QStringLiteral("out.json"), R"({
            "id": "tpl-out",
            "name": "Tpl Out",
            "icon": "mouse",
            "protocol": "hid_template",
            "transport": "output",
            "match": [{ "vendor_id": "1111", "product_ids": ["2222"], "report_id": 8 }],
            "request_hex": "08 04 00 00 00 00 00 00 00 00 00 00 00 00 00 00",
            "checksum": "compx_55",
            "response_min_len": 17,
            "response_match_bytes": { "0": 8, "1": 4 },
            "battery_offset": 6,
            "charging_offset": 7,
            "voltage_be_offset": 8
        })");
        writeProf(QStringLiteral("feat.json"), R"({
            "id": "tpl-feat",
            "name": "Tpl Feat",
            "icon": "headphones",
            "protocol": "hid_template",
            "transport": "feature",
            "match": [{ "vendor_id": "3333", "product_ids": ["4444"], "report_id": 6 }],
            "request_hex": "06 01 00 00",
            "checksum": "none",
            "response_min_len": 8,
            "response_match_bytes": { "0": 6 },
            "battery_offset": 3,
            "charging_offset": 4,
            "charging_mask": 2
        })");

        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({dir.path()}));

        auto transport = std::make_shared<FakeHidTransport>();
        transport->nodes.append({QStringLiteral("/dev/hidraw8"), 0x1111, 0x2222,
                                 QStringLiteral("Out Dev"), makeDescWithReportId(8), true});
        transport->nodes.append({QStringLiteral("/dev/hidraw9"), 0x3333, 0x4444,
                                 QStringLiteral("Feat Dev"), makeDescWithReportId(6), true});

        bool timeoutOut = false;
        transport->openers[QStringLiteral("/dev/hidraw8")] = [&](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [&](std::span<const uint8_t> tx, std::deque<QByteArray> &rx) {
                QCOMPARE(tx.size(), size_t{17});
                QCOMPARE(tx[16], uint8_t{0x49}); // compx_55 appended
                if (!timeoutOut) {
                    rx.push_back(QByteArray::fromHex("08040000000240000f5000000000000000"));
                }
            };
            return h;
        };
        transport->openers[QStringLiteral("/dev/hidraw9")] = [&](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onFeatureGet = [](std::span<uint8_t> buf) -> int {
                const uint8_t resp[8] = {0x06, 0x01, 0x00, 91, 0x02, 0, 0, 0};
                memcpy(buf.data(), resp, 8);
                return 8;
            };
            return h;
        };

        bw::HidTemplateProvider provider(reg, transport);
        auto rOut = provider.pollDevice(QStringLiteral("tpl-out"));
        QVERIFY(rOut.has_value());
        QCOMPARE(rOut->state, bw::DeviceState::Active);
        QCOMPARE(rOut->batteryPercent, std::optional<int>{64});
        QCOMPARE(rOut->voltageMv, std::optional<int>{0x0f50});

        // Timeout on open node -> Sleeping (not 0%)
        timeoutOut = true;
        auto rSleep = provider.pollDevice(QStringLiteral("tpl-out"));
        QVERIFY(rSleep.has_value());
        QCOMPARE(rSleep->state, bw::DeviceState::Sleeping);
        QVERIFY(!rSleep->batteryPercent.has_value());

        // Feature report transport -> Charging 91%
        auto rFeat = provider.pollDevice(QStringLiteral("tpl-feat"));
        QVERIFY(rFeat.has_value());
        QCOMPARE(rFeat->state, bw::DeviceState::Charging);
        QCOMPARE(rFeat->batteryPercent, std::optional<int>{91});
    }

    void testHidTemplateMultiNodeArbitration() {
        QTemporaryDir dir;
        QFile f(dir.filePath(QStringLiteral("multi.json")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({
            "id": "tpl-multi",
            "name": "Tpl Multi",
            "icon": "mouse",
            "protocol": "hid_template",
            "transport": "output",
            "match": [
                { "vendor_id": "1111", "product_ids": ["2222", "2223"], "report_id": 8 }
            ],
            "request_hex": "08 04 00 00 00 00 00 00 00 00 00 00 00 00 00 00",
            "checksum": "compx_55",
            "response_min_len": 17,
            "response_match_bytes": { "0": 8, "1": 4 },
            "battery_offset": 6,
            "charging_offset": 7
        })");
        f.close();

        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({dir.path()}));

        auto transport = std::make_shared<FakeHidTransport>();
        transport->nodes.append({QStringLiteral("/dev/hidraw10"), 0x1111, 0x2222,
                                 QStringLiteral("Dongle"), makeDescWithReportId(8), true});
        transport->nodes.append({QStringLiteral("/dev/hidraw11"), 0x1111, 0x2223,
                                 QStringLiteral("Cable"), makeDescWithReportId(8), true});

        // Node 0 times out (Sleeping), Node 1 responds Charging 88% -> must arbitrate to Charging 88%
        transport->openers[QStringLiteral("/dev/hidraw10")] = [](int *) {
            return std::make_unique<FakeHidHandle>(); // empty rxQueue -> timeout (Sleeping)
        };
        transport->openers[QStringLiteral("/dev/hidraw11")] = [](int *) {
            auto h = std::make_unique<FakeHidHandle>();
            h->onWrite = [](std::span<const uint8_t>, std::deque<QByteArray> &rx) {
                // 88% (0x58), charging=1
                rx.push_back(QByteArray::fromHex("08040000000258010f5000000000000000"));
            };
            return h;
        };

        bw::HidTemplateProvider provider(reg, transport);
        auto r = provider.pollDevice(QStringLiteral("tpl-multi"));
        QVERIFY(r.has_value());
        QCOMPARE(r->state, bw::DeviceState::Charging);
        QCOMPARE(r->batteryPercent, std::optional<int>{88});
    }
};

QTEST_MAIN(TestHidProviders)
#include "test_hid_providers.moc"
