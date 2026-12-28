#include <QtTest>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "core/ConfigStore.h"
#include "core/DeviceManager.h"
#include "core/DischargeCycleTracker.h"
#include "core/ProfileRegistry.h"
#include "core/WebHubLauncher.h"
#include "providers/UsbWiredProvider.h"

namespace {

void writeTextFile(const QString &path, const QString &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(text.toUtf8());
    f.close();
}

void createFakeUsbDevice(const QString &root,
                         const QString &busId,
                         const QString &vid,
                         const QString &pid,
                         const QString &devClass,
                         const QString &manufacturer,
                         const QString &product,
                         const QList<QPair<QString, QString>> &interfaces) {
    const QString devDir = root + QLatin1Char('/') + busId;
    writeTextFile(devDir + QStringLiteral("/idVendor"), vid + QLatin1Char('\n'));
    writeTextFile(devDir + QStringLiteral("/idProduct"), pid + QLatin1Char('\n'));
    writeTextFile(devDir + QStringLiteral("/bDeviceClass"), devClass + QLatin1Char('\n'));
    if (!manufacturer.isEmpty()) {
        writeTextFile(devDir + QStringLiteral("/manufacturer"), manufacturer + QLatin1Char('\n'));
    }
    if (!product.isEmpty()) {
        writeTextFile(devDir + QStringLiteral("/product"), product + QLatin1Char('\n'));
    }
    for (int i = 0; i < interfaces.size(); ++i) {
        const QString ifDir = QStringLiteral("%1/%2:1.%3").arg(devDir, busId).arg(i);
        writeTextFile(ifDir + QStringLiteral("/bInterfaceClass"), interfaces[i].first + QLatin1Char('\n'));
        writeTextFile(ifDir + QStringLiteral("/bInterfaceProtocol"), interfaces[i].second + QLatin1Char('\n'));
    }
}

} // namespace

class TestWebHubAndWired : public QObject {
    Q_OBJECT
private slots:
    void testUrlNormalizationAndSecurity() {
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("https://luminkey.club/")),
                 QStringLiteral("https://luminkey.club/"));
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("  hub.atk.pro  ")),
                 QStringLiteral("https://hub.atk.pro"));
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("http://localhost.local/hub")),
                 QStringLiteral("http://localhost.local/hub"));

        // Unsafe / invalid schemes or inputs must be rejected
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("javascript:alert(1)")), QString());
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("file:///etc/passwd")), QString());
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("not a url")), QString());
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("no-dot-host")), QString());
        QCOMPARE(bw::WebHubLauncher::normalizeHubUrl(QStringLiteral("   ")), QString());

        QCOMPARE(bw::WebHubLauncher::shortHostLabel(QStringLiteral("https://www.luminkey.club/app")),
                 QStringLiteral("luminkey.club"));
        QCOMPARE(bw::WebHubLauncher::shortHostLabel(QStringLiteral("https://hub.atk.pro/")),
                 QStringLiteral("hub.atk.pro"));
    }

    void testChromiumOnlySelection() {
        // Prefers google-chrome-stable when available
        QString launchedProg;
        QStringList launchedArgs;
        auto res = bw::WebHubLauncher::openInChromium(
            QStringLiteral("https://luminkey.club/"),
            [](const QString &bin) -> QString {
                if (bin == QLatin1String("google-chrome-stable")) {
                    return QStringLiteral("/usr/bin/google-chrome-stable");
                }
                if (bin == QLatin1String("chromium")) {
                    return QStringLiteral("/usr/bin/chromium");
                }
                return {};
            },
            [&](const QString &prog, const QStringList &args) {
                launchedProg = prog;
                launchedArgs = args;
                return true;
            });
        QVERIFY(res.ok);
        QCOMPARE(launchedProg, QStringLiteral("/usr/bin/google-chrome-stable"));
        QCOMPARE(launchedArgs, QStringList{QStringLiteral("https://luminkey.club/")});

        // Falls back to chromium if Chrome is absent
        launchedProg.clear();
        res = bw::WebHubLauncher::openInChromium(
            QStringLiteral("hub.atk.pro"),
            [](const QString &bin) -> QString {
                return (bin == QLatin1String("chromium")) ? QStringLiteral("/usr/bin/chromium") : QString();
            },
            [&](const QString &prog, const QStringList &args) {
                launchedProg = prog;
                launchedArgs = args;
                return true;
            });
        QVERIFY(res.ok);
        QCOMPARE(launchedProg, QStringLiteral("/usr/bin/chromium"));
        QCOMPARE(launchedArgs, QStringList{QStringLiteral("https://hub.atk.pro")});

        // Never falls back to Firefox or xdg-open when no Chromium browser exists
        bool starterCalled = false;
        res = bw::WebHubLauncher::openInChromium(
            QStringLiteral("https://hub.atk.pro/"),
            [](const QString &) -> QString { return {}; },
            [&](const QString &, const QStringList &) {
                starterCalled = true;
                return true;
            });
        QVERIFY(!res.ok);
        QVERIFY(!starterCalled);
        QVERIFY(!res.errorMessage.isEmpty());
    }

    void testUsbWiredProviderDiscoveryAndLivePolling() {
        QTemporaryDir dir;
        const QString sysfs = dir.path();

        // Load real built-in vgn-dragonfly profile so 3554:f505 is claimed as wireless
        bw::ProfileRegistry profiles;
        QVERIFY(profiles.loadFromDirectories({QStringLiteral(BW_SOURCE_DIR "/profiles")}));
        const auto vgnProf = profiles.findById(QStringLiteral("vgn-dragonfly"));
        QVERIFY(vgnProf.has_value());
        QCOMPARE(vgnProf->hubUrl, QStringLiteral("https://hub.atk.pro/"));

        // Populate fake /sys/bus/usb/devices
        createFakeUsbDevice(sysfs, QStringLiteral("usb1"), QStringLiteral("1d6b"), QStringLiteral("0002"),
                            QStringLiteral("09"), QStringLiteral("Linux"), QStringLiteral("xHCI Hub"),
                            {{QStringLiteral("09"), QStringLiteral("00")}});
        createFakeUsbDevice(sysfs, QStringLiteral("1-1"), QStringLiteral("19f5"), QStringLiteral("fe24"),
                            QStringLiteral("00"), QStringLiteral("G-COME"), QStringLiteral("Magger68"),
                            {{QStringLiteral("03"), QStringLiteral("01")},
                             {QStringLiteral("03"), QStringLiteral("00")}});
        createFakeUsbDevice(sysfs, QStringLiteral("1-2"), QStringLiteral("3554"), QStringLiteral("f505"),
                            QStringLiteral("00"), QStringLiteral("Compx"), QStringLiteral("VGN Dragonfly 4K Receiver"),
                            {{QStringLiteral("03"), QStringLiteral("01")},
                             {QStringLiteral("03"), QStringLiteral("02")}});
        createFakeUsbDevice(sysfs, QStringLiteral("1-3"), QStringLiteral("0bda"), QStringLiteral("b720"),
                            QStringLiteral("ef"), QStringLiteral("Realtek"), QStringLiteral("WLAN Adapter"),
                            {{QStringLiteral("e0"), QStringLiteral("01")}});
        createFakeUsbDevice(sysfs, QStringLiteral("1-4"), QStringLiteral("1234"), QStringLiteral("5678"),
                            QStringLiteral("00"), QStringLiteral("Wooting"), QStringLiteral("Wooting 60HE"),
                            {{QStringLiteral("03"), QStringLiteral("01")}});

        bw::UsbWiredProvider provider(profiles, sysfs, dir.filePath(QStringLiteral("no-hidraw")), QString());
        const QList<bw::DiscoveredDevice> discovered = provider.discover();

        // Only 1234:5678 and 19f5:fe24 should appear (hub, WLAN, and VGN profile are skipped)
        QCOMPARE(discovered.size(), 2);
        QCOMPARE(discovered[0].sourceId, QStringLiteral("1234:5678"));
        QCOMPARE(discovered[0].defaultName, QStringLiteral("Wooting 60HE"));
        QCOMPARE(discovered[0].icon, bw::IconType::Keyboard);
        QVERIFY(discovered[0].isWiredOnly);

        QCOMPARE(discovered[1].sourceId, QStringLiteral("19f5:fe24"));
        QCOMPARE(discovered[1].defaultName, QStringLiteral("Magger 68HE"));
        QCOMPARE(discovered[1].icon, bw::IconType::Keyboard);
        QCOMPARE(discovered[1].defaultHubUrl, QStringLiteral("https://luminkey.club/"));
        QVERIFY(discovered[1].isWiredOnly);

        // Live poll sees Magger 68HE as Active while plugged in
        auto r1 = provider.pollDevice(QStringLiteral("19f5:fe24"));
        QVERIFY(r1.has_value());
        QCOMPARE(r1->state, bw::DeviceState::Active);

        // Manual wired device is always Active
        auto rManual = provider.pollDevice(QStringLiteral("manual"));
        QVERIFY(rManual.has_value());
        QCOMPARE(rManual->state, bw::DeviceState::Active);

        // Unplug Magger 68HE -> poll returns Disconnected
        QVERIFY(QDir(sysfs + QStringLiteral("/1-1")).removeRecursively());
        auto r2 = provider.pollDevice(QStringLiteral("19f5:fe24"));
        QVERIFY(r2.has_value());
        QCOMPARE(r2->state, bw::DeviceState::Disconnected);
    }

    void testConfigStoreAndDeviceManagerWithWiredAndHubUrl() {
        QTemporaryDir dir;
        const QString sysfs = dir.filePath(QStringLiteral("sysfs"));
        QDir().mkpath(sysfs);
        createFakeUsbDevice(sysfs, QStringLiteral("1-1"), QStringLiteral("19f5"), QStringLiteral("fe24"),
                            QStringLiteral("00"), QStringLiteral("G-COME"), QStringLiteral("Magger68"),
                            {{QStringLiteral("03"), QStringLiteral("01")}});

        bw::ProfileRegistry profiles;
        auto usbProv = std::make_shared<bw::UsbWiredProvider>(
            profiles, sysfs, dir.filePath(QStringLiteral("no-hidraw")), QString());
        auto cfgStore = std::make_shared<bw::ConfigStore>(dir.filePath(QStringLiteral("config.json")));
        auto tracker = std::make_shared<bw::DischargeCycleTracker>(dir.filePath(QStringLiteral("state.json")));

        bw::DeviceManager mgr(cfgStore, tracker, {usbProv});
        mgr.initialize();

        bw::DeviceConfig kb;
        kb.id = QStringLiteral("usb:19f5:fe24");
        kb.provider = QStringLiteral("usb_wired");
        kb.sourceId = QStringLiteral("19f5:fe24");
        kb.displayName = QStringLiteral("Magger 68HE");
        kb.icon = bw::IconType::Keyboard;
        kb.hubUrl = QStringLiteral("luminkey.club");
        QVERIFY(mgr.addDevice(kb));

        QTRY_COMPARE_WITH_TIMEOUT(
            mgr.data(mgr.index(0), bw::DeviceManager::IsDisconnectedRole).toBool(), false, 2000);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::IsWiredOnlyRole).toBool(), true);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::HasBatteryRole).toBool(), false);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::StateLabelRole).toString(), QStringLiteral("Підключено"));
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::HubUrlRole).toString(), QStringLiteral("https://luminkey.club"));
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::HasHubUrlRole).toBool(), true);
        QCOMPARE(mgr.data(mgr.index(0), bw::DeviceManager::HubHostRole).toString(), QStringLiteral("luminkey.club"));
        QVERIFY(!tracker->snapshot(kb.id).has_value()); // wired-only devices never create discharge cycles
        QVERIFY(mgr.traySummary().contains(QStringLiteral("Підключено (USB)")));

        // Update hub URL via updateDeviceMeta and verify atomic persistence
        QVERIFY(mgr.updateDeviceMeta(kb.id, QStringLiteral("Magger 68HE"), bw::IconType::Keyboard,
                                     QStringLiteral("https://luminkey.club/"), true));
        const bw::AppConfig reloaded = cfgStore->load();
        QCOMPARE(reloaded.devices.size(), 1);
        QCOMPARE(reloaded.devices[0].hubUrl, QStringLiteral("https://luminkey.club/"));

        mgr.shutdown();
    }

    void testEnumerateAllUsbAndHidMergesUsbHidBluetoothAndUsbIds() {
        QTemporaryDir dir;
        const QString usbRoot = dir.filePath(QStringLiteral("usb"));
        const QString hidRoot = dir.filePath(QStringLiteral("hidraw"));
        const QString usbIds = dir.filePath(QStringLiteral("usb.ids"));
        QDir().mkpath(usbRoot);
        QDir().mkpath(hidRoot);

        // Mini usb.ids database for nameless USB devices
        writeTextFile(usbIds,
                      QStringLiteral("# comment\n"
                                     "046d  Logitech, Inc.\n"
                                     "\t0819  Webcam C210\n"
                                     "C 00  (Defined at Interface level)\n"));

        // Hub (must be skipped)
        createFakeUsbDevice(usbRoot, QStringLiteral("usb1"), QStringLiteral("1d6b"), QStringLiteral("0002"),
                            QStringLiteral("09"), QStringLiteral("Linux"), QStringLiteral("xHCI Hub"),
                            {{QStringLiteral("09"), QStringLiteral("00")}});
        // Wired keyboard (USB + HID)
        createFakeUsbDevice(usbRoot, QStringLiteral("1-1"), QStringLiteral("19f5"), QStringLiteral("fe24"),
                            QStringLiteral("00"), QStringLiteral("G-COME"), QStringLiteral("Magger68"),
                            {{QStringLiteral("03"), QStringLiteral("01")}});
        // Nameless USB webcam (USB-only, name comes from usb.ids)
        createFakeUsbDevice(usbRoot, QStringLiteral("3-2"), QStringLiteral("046d"), QStringLiteral("0819"),
                            QStringLiteral("ef"), QString(), QString(),
                            {{QStringLiteral("01"), QStringLiteral("00")},
                             {QStringLiteral("0e"), QStringLiteral("00")}});
        // USB condenser microphone (USB audio)
        createFakeUsbDevice(usbRoot, QStringLiteral("3-3"), QStringLiteral("0951"), QStringLiteral("171f"),
                            QStringLiteral("00"), QStringLiteral("HyperX"), QStringLiteral("QuadCast S"),
                            {{QStringLiteral("01"), QStringLiteral("00")}});

        // hidraw0 for Magger68 (merges into 19f5:fe24)
        writeTextFile(hidRoot + QStringLiteral("/hidraw0/device/uevent"),
                      QStringLiteral("HID_ID=0003:000019F5:0000FE24\nHID_NAME=G-COME Magger68\n"));
        // hidraw1 for a Bluetooth HID gamepad (not present in /sys/bus/usb)
        writeTextFile(hidRoot + QStringLiteral("/hidraw1/device/uevent"),
                      QStringLiteral("HID_ID=0005:0000054C:00000CE6\nHID_NAME=DualSense Wireless Controller\n"));

        bw::ProfileRegistry profiles;
        bw::UsbWiredProvider provider(profiles, usbRoot, hidRoot, usbIds);
        const QList<bw::SystemHardwareDevice> all = provider.enumerateAllUsbAndHid();

        // Expect 4 entries: DualSense (HID BT), Magger 68HE (USB + HID), Webcam C210 (USB), QuadCast S (USB)
        QCOMPARE(all.size(), 4);

        // Sorted with HID devices first, then VID:PID
        QCOMPARE(all[0].vidPid, QStringLiteral("054c:0ce6"));
        QCOMPARE(all[0].busLabel, QStringLiteral("HID (Bluetooth)"));
        QCOMPARE(all[0].displayName, QStringLiteral("DualSense Wireless Controller"));
        QCOMPARE(all[0].suggestedIcon, bw::IconType::Gamepad);
        QVERIFY(all[0].isBluetoothHid);
        QVERIFY(all[0].detailLabel.contains(QStringLiteral("hidraw1")));

        QCOMPARE(all[1].vidPid, QStringLiteral("19f5:fe24"));
        QCOMPARE(all[1].busLabel, QStringLiteral("USB + HID"));
        QCOMPARE(all[1].displayName, QStringLiteral("Magger 68HE"));
        QCOMPARE(all[1].defaultHubUrl, QStringLiteral("https://luminkey.club/"));
        QVERIFY(all[1].detailLabel.contains(QStringLiteral("hidraw0")));

        QCOMPARE(all[2].vidPid, QStringLiteral("046d:0819"));
        QCOMPARE(all[2].busLabel, QStringLiteral("USB"));
        QCOMPARE(all[2].displayName, QStringLiteral("Logitech, Inc. Webcam C210"));
        QCOMPARE(all[2].suggestedIcon, bw::IconType::Webcam);
        QVERIFY(!all[2].hasHid);

        QCOMPARE(all[3].vidPid, QStringLiteral("0951:171f"));
        QCOMPARE(all[3].busLabel, QStringLiteral("USB"));
        QCOMPARE(all[3].displayName, QStringLiteral("HyperX QuadCast S"));
        QCOMPARE(all[3].suggestedIcon, bw::IconType::Microphone);
        QVERIFY(!all[3].hasHid);

        // Icon serialization round-trip for Microphone and Webcam
        QCOMPARE(bw::iconTypeToString(bw::IconType::Microphone), QStringLiteral("microphone"));
        QCOMPARE(bw::iconTypeToString(bw::IconType::Webcam), QStringLiteral("webcam"));
        QCOMPARE(bw::iconTypeFromString(QStringLiteral("microphone")), bw::IconType::Microphone);
        QCOMPARE(bw::iconTypeFromString(QStringLiteral("mic")), bw::IconType::Microphone);
        QCOMPARE(bw::iconTypeFromString(QStringLiteral("webcam")), bw::IconType::Webcam);
        QCOMPARE(bw::iconTypeFromString(QStringLiteral("camera")), bw::IconType::Webcam);

        // Live polling works for Bluetooth HID-only devices too
        auto btActive = provider.pollDevice(QStringLiteral("054c:0ce6"));
        QVERIFY(btActive.has_value());
        QCOMPARE(btActive->state, bw::DeviceState::Active);

        QVERIFY(QDir(hidRoot + QStringLiteral("/hidraw1")).removeRecursively());
        auto btGone = provider.pollDevice(QStringLiteral("054c:0ce6"));
        QVERIFY(btGone.has_value());
        QCOMPARE(btGone->state, bw::DeviceState::Disconnected);
    }
};

QTEST_MAIN(TestWebHubAndWired)
#include "test_web_hub_and_wired.moc"
