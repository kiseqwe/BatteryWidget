#include <QtTest>
#include <QFile>
#include <QTemporaryDir>
#include "core/ProfileRegistry.h"

class TestProfileRegistry : public QObject {
    Q_OBJECT
private slots:
    void testLoadBuiltInVgnProfile() {
        bw::ProfileRegistry reg;
        const QString builtInDir = QStringLiteral(BW_SOURCE_DIR "/profiles");
        QVERIFY(reg.loadFromDirectories({builtInDir}));

        auto p = reg.findById(QStringLiteral("vgn-dragonfly"));
        QVERIFY(p.has_value());
        QCOMPARE(p->name, QStringLiteral("VGN Dragonfly"));
        QCOMPARE(p->icon, bw::IconType::Mouse);
        QCOMPARE(p->protocol, QStringLiteral("compx_17b"));
        QCOMPARE(p->match.size(), 2);
        QCOMPARE(p->match[0].vendorId, uint16_t{0x3554});
        QCOMPARE(p->match[0].productIds, (QList<uint16_t>{0xf505}));
        QCOMPARE(p->match[0].reportId, uint8_t{8});
        QCOMPARE(p->match[0].wired, false);
        QCOMPARE(p->match[1].productIds, (QList<uint16_t>{0xf506}));
        QCOMPARE(p->match[1].wired, true);
        QCOMPARE(p->match[1].skipOnlineCheck, true);
        QCOMPARE(p->pollBatterySec, 5);
        QCOMPARE(p->pollSettingsSec, 15);
    }

    void testParseHidTemplateValid() {
        const QByteArray json = R"({
            "id": "custom-headset",
            "name": "Custom Headset",
            "icon": "headphones",
            "protocol": "hid_template",
            "transport": "feature",
            "match": [
                { "vendor_id": "1234", "product_ids": ["5678", "9abc"], "report_id": 6, "usage_page": "ff04" }
            ],
            "request_hex": "08 04 00 00",
            "checksum": "xor",
            "response_min_len": 12,
            "response_match_bytes": { "0": 8, "1": 4 },
            "online_offset": 5,
            "online_value": 1,
            "battery_offset": 6,
            "charging_offset": 7,
            "charging_mask": 1,
            "voltage_le_offset": 8,
            "poll_battery_sec": 10
        })";

        QString err;
        auto p = bw::ProfileRegistry::parseProfileJson(json, &err);
        QVERIFY2(p.has_value(), qPrintable(err));
        QCOMPARE(p->id, QStringLiteral("custom-headset"));
        QCOMPARE(p->icon, bw::IconType::Headphones);
        QCOMPARE(p->transport, bw::HidTransportMode::Feature);
        QCOMPARE(p->checksum, bw::ChecksumKind::Xor);
        QCOMPARE(p->requestBytes, QByteArray::fromHex("08040000"));
        QCOMPARE(p->responseMinLen, 12);
        QCOMPARE(p->responseMatchBytes.value(0), uint8_t{8});
        QCOMPARE(p->responseMatchBytes.value(1), uint8_t{4});
        QCOMPARE(p->onlineOffset, std::optional<int>{5});
        QCOMPARE(p->onlineValue, std::optional<uint8_t>{1});
        QCOMPARE(p->batteryOffset, 6);
        QCOMPARE(p->chargingOffset, std::optional<int>{7});
        QCOMPARE(p->chargingMask, uint8_t{1});
        QCOMPARE(p->voltageLeOffset, std::optional<int>{8});
        QCOMPARE(p->match[0].usagePage, std::optional<uint16_t>{0xff04});
        QCOMPARE(p->pollBatterySec, 10);
    }

    void testUserOverrideAndMalformedJsonSkipped() {
        QTemporaryDir userDir;
        QVERIFY(userDir.isValid());

        auto writeFile = [&](const QString &name, const QByteArray &data) {
            QFile f(userDir.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(data);
        };

        // Override built-in VGN profile name
        writeFile(QStringLiteral("vgn-override.json"), R"({
            "id": "vgn-dragonfly",
            "name": "My VGN F1 Pro",
            "icon": "mouse",
            "protocol": "compx_17b",
            "match": [{ "vendor_id": "3554", "product_ids": ["f505"], "report_id": 8 }]
        })");
        // Corrupt JSON
        writeFile(QStringLiteral("broken.json"), "{not valid json");
        // Missing required battery_offset for hid_template
        writeFile(QStringLiteral("incomplete.json"), R"({
            "id": "bad-template",
            "name": "Bad",
            "icon": "mouse",
            "protocol": "hid_template",
            "match": [{ "vendor_id": "1111", "product_ids": ["2222"], "report_id": 1 }],
            "request_hex": "01 02"
        })");

        bw::ProfileRegistry reg;
        QVERIFY(reg.loadFromDirectories({QStringLiteral(BW_SOURCE_DIR "/profiles"), userDir.path()}));
        QCOMPARE(reg.allProfiles().size(), 1);
        auto p = reg.findById(QStringLiteral("vgn-dragonfly"));
        QVERIFY(p.has_value());
        QCOMPARE(p->name, QStringLiteral("My VGN F1 Pro"));
        QVERIFY(!reg.findById(QStringLiteral("bad-template")).has_value());
    }
};

QTEST_MAIN(TestProfileRegistry)
#include "test_profile_registry.moc"
