# BatteryWidget Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a native C++20/Qt6/QML Wayland desktop battery widget for CachyOS KDE Plasma 6.8.4 that reads live telemetry from a Compx VGN Dragonfly 4K mouse (`3554:f505`) and extensible `UPower`/JSON-profiled wireless devices, tracks active & calendar discharge cycles, and lives on the desktop wallpaper with a system tray menu (`Додати девайс…`, `Вийти`).

**Architecture:** Single native executable `battery-widget` linking against `Qt6` (Core/Gui/Widgets/Quick/Qml/DBus/Svg), `LayerShellQt::Interface`, and `KF6::WindowSystem`. Core logic (`battery_core` static library) separates pure protocol parsing (`CompxProtocol`), pluggable providers (`CompxHidProvider`, `HidTemplateProvider`, `UPowerProvider`) over an injectable `IHidTransport`, declarative JSON profiles (`ProfileRegistry`), and atomic JSON persistence (`DischargeCycleTracker`, `ConfigStore`) from the QML/QtWidgets UI shell (`DesktopWidgetWindow`, `TrayController`, `AddDeviceDialog`).

**Tech Stack:** C++20, CMake + Ninja, Qt 6.12 (`Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets`, `Qt6::Quick`, `Qt6::Qml`, `Qt6::DBus`, `Qt6::Svg`, `Qt6::Test`), `LayerShellQt::Interface` (6.8.4), `KF6::WindowSystem` (6.33), POSIX `/dev/hidraw` + `ioctl`.

**Spec:** `docs/superpowers/specs/2026-12-28-battery-widget-design.md`

## Global Constraints

- **No Python:** Pure C++20 + QML + CMake/Ninja only; zero Python runtime or build dependencies.
- **Read-only hardware access:** Never write EEPROM or configuration commands (`0x07` etc.) to any mouse/HID device; only read-only queries (`0x03`, `0x04`, `0x08` and user-configured read queries in `hid_template`).
- **Platform:** CachyOS Linux, KDE Plasma 6.8.4 on Wayland (`LayerShellQt::Window::LayerBottom`, `AnchorTop | AnchorLeft`, `exclusiveZone = -1`, `KeyboardInteractivityNone`, `activateOnShow = false`).
- **UI copy language:** Ukrainian UI labels (`Додати девайс…`, `Вийти`, `Активна`, `Спить`, `Заряджається`, `Відключено`, `Активно:`, `Календарно:`, `Скинути цикл`, `Оновити`, `Додати`, `Видалити`, `Відкрити папку профілів…`).
- **Exact paths:** Config in `~/.config/battery-widget/config.json`, user profiles in `~/.config/battery-widget/profiles/*.json`, cycle state in `~/.local/share/battery-widget/state.json` (respecting `XDG_CONFIG_HOME` / `XDG_DATA_HOME` via `QStandardPaths` or overridable path parameters for tests).
- **Exact CMake targets (verified on system):** `find_package(LayerShellQt REQUIRED)` → `LayerShellQt::Interface`; `find_package(KF6WindowSystem REQUIRED)` → `KF6::WindowSystem`.
- **Clean exit & no bogus `0%`:** Never overwrite valid cached `%` with `0%` on sleep, timeout, or invalid packet; tray «Вийти» flushes state and terminates the entire process cleanly.

## Review Focus

1. **System suspend / negative clock jump during active tracking:** PC suspends for hours while mouse was `Active` or NTP steps clock backward → `DischargeCycleTracker` must clamp/ignore `dt > 30s` and `dt <= 0` so suspend hours are never added to `active_seconds` (pinned in Task 3).
2. **Corrupt or truncated `config.json` / `state.json` on disk:** Sudden power loss leaves invalid JSON → `ConfigStore` and `DischargeCycleTracker` must fall back cleanly without crashing and recover on next atomic write (pinned in Task 3).
3. **Sleep race & unsolicited HID traffic on `/dev/hidraw4`:** Mouse goes to sleep between `0x03` and `0x04`, returns `level == 0 && voltage == 0`, bad checksum, non-zero status, or `/dev/hidraw4` emits unrelated Report IDs (`0x10`/`0x02`/`0x05`) → `CompxProtocol` and `CompxHidProvider` must skip unrelated packets, reject invalid frames, and preserve last cached `%` (pinned in Task 1 & Task 4).
4. **Simultaneous dongle (`f505`) + cable (`f506`) with `EACCES` on one node:** Two matching `hidraw` nodes exist, one lacks udev read rights → `CompxHidProvider` must silently skip `EACCES` nodes (recording a permission hint for discovery UI) and arbitrate remaining nodes by `Charging > Active > Sleeping > Disconnected` (pinned in Task 4).
5. **Voltage rebound & single-sample jump:** Cell voltage bounces `+2..4%` at rest or spikes `+12%` for one reading then drops → `DischargeCycleTracker` must NOT reset cycle unless off-PC jump is `>= +10%` above `min_level_in_cycle` for 2 consecutive readings (pinned in Task 3).

---

## File Structure

- `.gitignore` — Ignore `build/`, `.superpowers/`, editor artifacts.
- `CMakeLists.txt` — Builds `battery_core` (static library), `battery-widget` (executable), unit test binaries registered with `CTest`, and install targets.
- `profiles/vgn-dragonfly.json` — Built-in `compx_17b` profile for `3554:f505` + best-effort `3554:f506`.
- `src/core/DeviceTypes.h` — Shared enums (`DeviceState`, `IconType`, `HidTransportMode`, `ChecksumKind`) and value structs (`DeviceReading`, `DeviceConfig`, `DiscoveredDevice`, `CycleSnapshot`, `HidMatchRule`, `DeviceProfile`).
- `src/providers/CompxProtocol.{h,cpp}` — Pure Compx 17-byte packet builder, `0x55` CRC, response validator, `0x03`/`0x04`/`0x08` parsers, EEPROM paired-CRC & PixArt 3-byte DPI decoder.
- `src/core/ProfileRegistry.{h,cpp}` — Loads built-in + user `~/.config/battery-widget/profiles/*.json` with user override by `id` and schema validation.
- `src/core/DischargeCycleTracker.{h,cpp}` — Per-device discharge cycle state machine, duration formatting, atomic JSON load/save.
- `src/core/ConfigStore.{h,cpp}` — Window position + tracked device list atomic JSON load/save.
- `src/providers/IDeviceProvider.h` — Polymorphic provider interface (`discover`, `pollDevice`, `providerType`).
- `src/providers/IHidTransport.h` — Injectable POSIX hidraw abstraction (`enumerateHidraw`, `openDevice`, `writeAndRead`, `exchangeFeatureReport`).
- `src/providers/LinuxHidTransport.{h,cpp}` — Concrete Linux `/sys/class/hidraw` + `/dev/hidraw*` (`open`/`poll`/`read`/`write`/`HIDIOCSFEATURE`/`HIDIOCGFEATURE`) implementation.
- `src/providers/CompxHidProvider.{h,cpp}` — Multi-node Compx provider with 5s battery / 15s EEPROM cadence, hotplug recovery, and arbitration.
- `src/providers/HidTemplateProvider.{h,cpp}` — Generic data-driven `hid_template` provider supporting Output/Input and Feature Reports.
- `src/providers/UPowerProvider.{h,cpp}` — System D-Bus `org.freedesktop.UPower` discovery and live signal watcher.
- `src/core/DeviceManager.{h,cpp}` — `QAbstractListModel` for QML, background HID worker thread, first-run auto-add, add/remove/rename/icon/reset-cycle operations, periodic atomic saves.
- `resources/resources.qrc` & `resources/icons/*.svg` — Vector icons (`mouse`, `headphones`, `keyboard`, `gamepad`, `laptop`, `generic`, `bolt`, `tray`).
- `resources/qml/{DeviceRing,MainWidget}.qml` — Adaptive macOS glass widget (Layout A) and circular ring indicator (hover tooltip rendered as an unclipped native popup via `DesktopWidgetWindow`).
- `src/ui/DesktopWidgetWindow.{h,cpp}` — `QQuickView` configured with `LayerShellQt::Window` (`LayerBottom`), drag via `setMargins`, screen clamping, `KWindowEffects::enableBlurBehind` rounded mask.
- `src/ui/TrayController.{h,cpp}` — `QSystemTrayIcon` with `Додати девайс…` and `Вийти` + summary tooltip.
- `src/ui/AddDeviceDialog.{h,cpp}` — Native QtWidgets dialog for scanning/adding/managing tracked devices, udev permission hints, and opening `~/.config/battery-widget/profiles/`.
- `src/main.cpp` — `QApplication`, `QLocalServer` single-instance guard, graceful shutdown on SIGTERM/SIGINT and tray exit.
- `packaging/battery-widget.desktop.in` & `README.md` — Autostart desktop entry template and user/developer documentation.
- `tests/{test_compx_protocol,test_profile_registry,test_cycle_tracker,test_hid_providers,test_device_manager}.cpp` — `Qt6::Test` unit test suites.

---

### Task 1: Project Skeleton, Core Types & `CompxProtocol` Parser

**Files:**
- Create: `.gitignore`
- Create: `CMakeLists.txt`
- Create: `src/core/DeviceTypes.h`
- Create: `src/providers/CompxProtocol.h`
- Create: `src/providers/CompxProtocol.cpp`
- Test: `tests/test_compx_protocol.cpp`

**Interfaces:**
- Consumes: Qt6 (`Core`, `Test`), C++20 STL (`<array>`, `<cstdint>`, `<optional>`, `<span>`).
- Produces:
  - `namespace bw` in `src/core/DeviceTypes.h`:
    - `enum class DeviceState { Active, Sleeping, Charging, Disconnected };`
    - `enum class IconType { Mouse, Headphones, Keyboard, Gamepad, Laptop, Generic };`
    - `enum class HidTransportMode { OutputInput, Feature };`
    - `enum class ChecksumKind { None, Compx55, Xor };`
    - `struct DeviceReading { DeviceState state = DeviceState::Disconnected; std::optional<int> batteryPercent; std::optional<int> voltageMv; std::optional<int> pollingRateHz; std::optional<int> activeDpiX; std::optional<int> activeDpiY; QList<int> dpiStages; };`
    - `struct HidMatchRule { uint16_t vendorId = 0; QList<uint16_t> productIds; uint8_t reportId = 0; std::optional<uint16_t> usagePage; bool wired = false; bool skipOnlineCheck = false; };`
    - `struct DeviceProfile` (all `compx_17b` and `hid_template` fields from spec §4.1).
    - `struct DeviceConfig { QString id; QString provider; QString sourceId; QString displayName; IconType icon = IconType::Generic; };`
    - `struct DiscoveredDevice { QString id; QString defaultName; IconType icon; QString provider; QString sourceId; std::optional<int> batteryPercent; bool connected = false; bool permissionDenied = false; QString permissionHint; };`
    - `struct CycleSnapshot { QDateTime cycleStartedAt; int cycleStartLevel = -1; int minLevelInCycle = 100; uint64_t activeSeconds = 0; std::optional<int> lastKnownLevel; std::optional<int> lastKnownVoltageMv; std::optional<int> lastKnownPollingHz; std::optional<int> lastKnownDpiX; std::optional<int> lastKnownDpiY; QDateTime lastSeenAt; };`
    - Icon string helpers: `QString iconTypeToString(IconType)`, `IconType iconTypeFromString(const QString &)`.
  - `namespace bw::compx` in `src/providers/CompxProtocol.h`:
    - `constexpr uint8_t kReportId = 0x08; constexpr uint8_t kCmdOnline = 0x03; constexpr uint8_t kCmdBattery = 0x04; constexpr uint8_t kCmdGetEeprom = 0x08; constexpr size_t kPacketSize = 17; constexpr size_t kEepromReadLen = 48; constexpr uint8_t kEepromChunk = 10;`
    - `uint8_t calcCrc(std::span<const uint8_t> bytes);`
    - `std::array<uint8_t, 17> buildRequest(uint8_t cmd, uint16_t addr = 0, uint8_t dlen = 0);`
    - `bool isValidResponse(std::span<const uint8_t> frame, uint8_t expectedCmd, std::optional<uint16_t> expectedAddr = std::nullopt);`
    - `std::optional<bool> parseOnlineResponse(std::span<const uint8_t> frame);`
    - `struct BatteryData { int percent; bool charging; int voltageMv; };`
    - `std::optional<BatteryData> parseBatteryResponse(std::span<const uint8_t> frame);`
    - `struct EepromSettings { std::optional<int> pollingRateHz; std::optional<int> activeDpiX; std::optional<int> activeDpiY; QList<int> dpiStages; };`
    - `std::optional<int> rateCodeToHz(uint8_t code);`
    - `std::pair<int, int> decodePixArtDpi(uint8_t x, uint8_t y, uint8_t ex);`
    - `EepromSettings parseEepromImage(std::span<const uint8_t> eeprom48);`

- [ ] **Step 1: Initialize git repo, `.gitignore`, `CMakeLists.txt`, and `src/core/DeviceTypes.h`**

Initialize git in `/home/rem/Projects/BatteryWidget`, create `.gitignore` ignoring `build/` and `.superpowers/`, create `src/core/DeviceTypes.h` with all shared types above, and create `CMakeLists.txt` defining `battery_core` (STATIC, C++20, `CMAKE_AUTOMOC ON`), `enable_testing()`, and test target `test_compx_protocol` linking `battery_core` + `Qt6::Test`.

- [ ] **Step 2: Write the failing test `tests/test_compx_protocol.cpp`**

Include `QTest` test methods using the exact verified hardware hex dumps from spec §4.2:
```cpp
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
    std::array<uint8_t, 17> zeroBogus = {0x08,0x04,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x00,0,0,0,0,0,0,0x47};
    QVERIFY(!bw::compx::parseBatteryResponse(zeroBogus).has_value());
    auto badCrc = live; badCrc[16] ^= 0x01;
    QVERIFY(!bw::compx::parseBatteryResponse(badCrc).has_value());
    auto badStatus = live; badStatus[2] = 0x01; badStatus[16] = bw::compx::calcCrc(std::span(badStatus).first(16));
    QVERIFY(!bw::compx::parseBatteryResponse(badStatus).has_value());
}

void testParseEepromPollingRateAndPixArtDpi() {
    // Verify 400 / 800 / 1600 (active) / 3200 DPI, 1000 Hz (code=1), plus corrupt-CRC pair ignored
    std::array<uint8_t, 48> img{};
    auto putPair = [&](size_t at, uint8_t v) { img[at] = v; img[at + 1] = bw::compx::calcCrc({&v, 1}); };
    auto putDpi = [&](size_t stage, uint32_t dx, uint32_t dy) {
        uint32_t rx = dx / 50 - 1, ry = dy / 50 - 1;
        uint8_t ex = uint8_t((((ry >> 8) & 3) << 6) | (((rx >> 8) & 3) << 2));
        uint8_t trio[3] = {uint8_t(rx & 0xFF), uint8_t(ry & 0xFF), ex};
        size_t at = 12 + stage * 4;
        img[at] = trio[0]; img[at+1] = trio[1]; img[at+2] = trio[2];
        img[at+3] = bw::compx::calcCrc(trio);
    };
    putPair(0, 1); // 1000 Hz
    putPair(2, 4); // 4 stages
    putPair(4, 2); // active = stage 2 (1600)
    putDpi(0, 400, 400); putDpi(1, 800, 800); putDpi(2, 1600, 1600); putDpi(3, 3200, 3200);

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
```

- [ ] **Step 3: Run build/test to verify it fails (stub `CompxProtocol.cpp` returning empty/default values)**

Run: `cmake -B build -G Ninja && cmake --build build --target test_compx_protocol && ctest --test-dir build -R test_compx_protocol --output-on-failure`
Expected: FAIL on assertions in `test_compx_protocol`.

- [ ] **Step 4: Implement `CompxProtocol.{h,cpp}`**

Implement `calcCrc`, `buildRequest`, `isValidResponse`, `parseOnlineResponse`, `parseBatteryResponse`, `rateCodeToHz` (`8→125, 4→250, 2→500, 1→1000, 16→2000, 32→4000, 64→8000`), `decodePixArtDpi` (exact spec §4.2 formula including `0x01`/`0x10` 2× multiplier bits), and `parseEepromImage` (paired CRC validation at `0`/`2`/`4` and 4-byte DPI CRC at `12 + i*4`).

- [ ] **Step 5: Run tests to verify they pass**

Run: `cmake --build build --target test_compx_protocol && ctest --test-dir build -R test_compx_protocol --output-on-failure`
Expected: PASS (100% tests passed).

- [ ] **Step 6: Commit**

```bash
git add .gitignore CMakeLists.txt docs/ src/core/DeviceTypes.h src/providers/CompxProtocol.h src/providers/CompxProtocol.cpp tests/test_compx_protocol.cpp
git commit -m "feat: scaffold CMake project and implement Compx 17-byte HID protocol parser"
```

---

### Task 2: `ProfileRegistry` & Built-in VGN Profile (`compx_17b` + `hid_template`)

**Files:**
- Create: `profiles/vgn-dragonfly.json`
- Create: `src/core/ProfileRegistry.h`
- Create: `src/core/ProfileRegistry.cpp`
- Modify: `CMakeLists.txt` (add `ProfileRegistry.cpp` to `battery_core`, add `test_profile_registry`)
- Test: `tests/test_profile_registry.cpp`

**Interfaces:**
- Consumes: `bw::DeviceProfile`, `bw::HidMatchRule`, `bw::HidTransportMode`, `bw::ChecksumKind`, `bw::IconType` from `src/core/DeviceTypes.h`.
- Produces:
  - `class bw::ProfileRegistry`:
    - `bool loadFromDirectories(const QStringList &dirs);` (later directories override earlier profiles with same `id`; invalid JSON files are logged and skipped without failing the rest).
    - `static std::optional<DeviceProfile> parseProfileJson(const QByteArray &jsonBytes, QString *errorOut = nullptr);`
    - `QList<DeviceProfile> allProfiles() const;`
    - `QList<DeviceProfile> profilesByProtocol(const QString &protocol) const;`
    - `std::optional<DeviceProfile> findById(const QString &id) const;`
    - `static QString userProfilesDir();` (`QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/battery-widget/profiles"`).

- [ ] **Step 1: Create `profiles/vgn-dragonfly.json` matching spec §4.1 verbatim**

Include `id: "vgn-dragonfly"`, `name: "VGN Dragonfly"`, `icon: "mouse"`, `protocol: "compx_17b"`, `match` entries for `3554:f505` (`wired: false`) and `3554:f506` (`wired: true`, `skip_online_check: true`), `capabilities: ["battery", "voltage", "polling_rate", "dpi"]`, `poll_battery_sec: 5`, `poll_settings_sec: 15`.

- [ ] **Step 2: Write the failing test `tests/test_profile_registry.cpp`**

Test cases:
- `testLoadBuiltInVgnProfile`: loads `profiles/vgn-dragonfly.json` from source tree; verifies `id == "vgn-dragonfly"`, `match.size() == 2`, `match[0].vendorId == 0x3554`, `match[0].productIds == {0xf505}`, `match[1].skipOnlineCheck == true`, `pollBatterySec == 5`, `pollSettingsSec == 15`.
- `testParseHidTemplateValid`: parses a `hid_template` JSON with `transport: "feature"`, `checksum: "xor"`, `request_hex: "08 04 00 00"`, `response_match_bytes: {"0": 8, "1": 4}`, `online_offset: 5`, `online_value: 1`, `battery_offset: 6`, `charging_offset: 7`, `charging_mask: 1`, `voltage_le_offset: 8`, and verifies all parsed fields.
- `testUserOverrideAndMalformedJsonSkipped`: loads dir1 (built-in) + dir2 (user override with same `id` changing `name`, plus a second file containing `{broken json` and a third missing required `battery_offset`); verifies override took effect, broken files were skipped without crashing, and valid profiles remain loaded.

- [ ] **Step 3: Run test to verify it fails**

Run: `cmake --build build --target test_profile_registry && ctest --test-dir build -R test_profile_registry --output-on-failure`
Expected: FAIL.

- [ ] **Step 4: Implement `ProfileRegistry.{h,cpp}`**

Parse hex strings (`"3554"`, `"f505"`, `"08 04 ..."` ignoring whitespace) safely, validate required fields per protocol (`compx_17b` vs `hid_template`), clamp poll intervals (`>= 1s`), and merge directories in order so user profiles override built-ins by `id`.

- [ ] **Step 5: Run tests to verify they pass**

Run: `cmake --build build --target test_profile_registry && ctest --test-dir build -R test_profile_registry --output-on-failure`
Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add profiles/vgn-dragonfly.json src/core/ProfileRegistry.h src/core/ProfileRegistry.cpp tests/test_profile_registry.cpp CMakeLists.txt
git commit -m "feat: add ProfileRegistry with compx_17b and hid_template JSON schemas"
```

---

### Task 3: `DischargeCycleTracker` & `ConfigStore`

**Files:**
- Create: `src/core/DischargeCycleTracker.h`
- Create: `src/core/DischargeCycleTracker.cpp`
- Create: `src/core/ConfigStore.h`
- Create: `src/core/ConfigStore.cpp`
- Modify: `CMakeLists.txt` (add both to `battery_core`, add `test_cycle_tracker`)
- Test: `tests/test_cycle_tracker.cpp`

**Interfaces:**
- Consumes: `bw::DeviceReading`, `bw::DeviceState`, `bw::CycleSnapshot`, `bw::DeviceConfig`, `bw::IconType` from `src/core/DeviceTypes.h`.
- Produces:
  - `class bw::DischargeCycleTracker`:
    - `explicit DischargeCycleTracker(QString stateFilePath);`
    - `bool load();` (falls back cleanly to empty state on missing or corrupt JSON).
    - `bool saveAtomic() const;` (uses `QSaveFile` for atomic `.tmp` + rename).
    - `void updateReading(const QString &deviceId, const DeviceReading &reading, const QDateTime &nowUtc);`
    - `void resetCycle(const QString &deviceId, const QDateTime &nowUtc);`
    - `void removeDevice(const QString &deviceId);`
    - `std::optional<CycleSnapshot> snapshot(const QString &deviceId) const;`
    - `static QString formatCompactDuration(uint64_t seconds);` (`< 3600` → `"45 хв"`, `>= 3600` → `"18г 40хв"`, `>= 86400` → `"2д 4г"`).
    - `static QString formatDetailedDuration(uint64_t seconds);` (`"18 год 40 хв"`, `"3 дн. 5 год"`).
  - `struct bw::AppConfig { int windowX = -1; int windowY = -1; QString screenName; QList<DeviceConfig> devices; };`
  - `class bw::ConfigStore`:
    - `explicit ConfigStore(QString configFilePath);`
    - `bool exists() const;`
    - `AppConfig load() const;` (returns default `AppConfig` on missing/corrupt JSON).
    - `bool saveAtomic(const AppConfig &config) const;` (`QSaveFile`).
    - `static QString defaultConfigPath();` / `static QString defaultStatePath();`

- [ ] **Step 1: Write the failing test `tests/test_cycle_tracker.cpp`**

Test cases (including Review Focus items #1, #2, #5):
- `testActiveTimeAccumulatesOnlyWhileActiveAndPausesOnSleep`: `Active` at `t=0, 10s, 20s` adds `20s`; transition to `Sleeping` at `t=30s` and `t=60s` adds `0s` and preserves `lastKnownLevel` / `lastKnownPollingHz` / `lastKnownDpiX`.
- `testSuspendAndClockSkewDoNotInflateActiveTime` *(Review Focus #1)*: `Active` at `t=0`, next `Active` at `t=7200s` (2h suspend) → `dt > 30s` is ignored/not added (`activeSeconds == 0`); negative `dt` (`t` moves backward by 120s) is also ignored.
- `testChargingTransitionResetsCycle`: `Active` at `40%` (`activeSeconds = 600`) → `Charging` (`40% -> 85%`) → `Active` at `85%` (`+45% >= 5%`) resets `activeSeconds = 0`, `cycleStartLevel = 85`, `cycleStartedAt = now`. Also verify unplugging at `>= 95%` resets even if `preChargeLevel` was `93%`.
- `testReboundAndSingleSpikeDoNotResetCycle` *(Review Focus #5)*: discharging `50% -> 30%`, then rebounds `+4%` (`34%`) repeatedly → NO reset; single spike `30% -> 42%` followed by `31%` → NO reset; two consecutive readings `30% -> 45% -> 45%` (`>= min + 10%` twice) → resets cycle (`activeSeconds = 0`, `cycleStartLevel = 45`).
- `testAtomicPersistenceAndCorruptJsonFallsBackCleanly` *(Review Focus #2)*: round-trip `DischargeCycleTracker` and `ConfigStore` via `QTemporaryDir`, verify fields survive reload; write truncated `"{bad"` to both files and verify `load()` returns clean defaults without crash and subsequent `saveAtomic()` succeeds.
- `testManualResetAndDurationFormatting`: verify `resetCycle()` zeroes `activeSeconds` and sets `cycleStartLevel = lastKnownLevel`, and verify `formatCompactDuration` / `formatDetailedDuration` for `0s`, `2700s`, `67200s`, `277200s`.

- [ ] **Step 2: Run test to verify it fails**

Run: `cmake --build build --target test_cycle_tracker && ctest --test-dir build -R test_cycle_tracker --output-on-failure`
Expected: FAIL.

- [ ] **Step 3: Implement `DischargeCycleTracker.{h,cpp}` and `ConfigStore.{h,cpp}`**

Key state-machine rules:
- Track per-device runtime fields: `lastState`, `lastTickUtc`, `preChargeLevel`, `highJumpStreak` (resets to 0 whenever `level < minLevelInCycle + 10`).
- `kMaxActiveDtSeconds = 30`: if `prevState == Active && reading.state == Active && dt > 0 && dt <= 30`, add `dt` to `activeSeconds`.
- Update cached `lastKnown*` only from `std::optional` fields that `has_value()`.
- Use `QSaveFile` (`QDir().mkpath(parentDir)` first) for crash-safe atomic writes.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build --target test_cycle_tracker && ctest --test-dir build -R test_cycle_tracker --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/core/DischargeCycleTracker.h src/core/DischargeCycleTracker.cpp src/core/ConfigStore.h src/core/ConfigStore.cpp tests/test_cycle_tracker.cpp CMakeLists.txt
git commit -m "feat: implement DischargeCycleTracker state machine and atomic ConfigStore"
```

---

### Task 4: `IHidTransport`, `LinuxHidTransport`, `CompxHidProvider` & `HidTemplateProvider`

**Files:**
- Create: `src/providers/IDeviceProvider.h`
- Create: `src/providers/IHidTransport.h`
- Create: `src/providers/LinuxHidTransport.h`
- Create: `src/providers/LinuxHidTransport.cpp`
- Create: `src/providers/CompxHidProvider.h`
- Create: `src/providers/CompxHidProvider.cpp`
- Create: `src/providers/HidTemplateProvider.h`
- Create: `src/providers/HidTemplateProvider.cpp`
- Modify: `CMakeLists.txt` (add files to `battery_core`, add `test_hid_providers`)
- Test: `tests/test_hid_providers.cpp`

**Interfaces:**
- Consumes: `bw::DeviceTypes.h`, `bw::ProfileRegistry`, `bw::compx::*`.
- Produces:
  - `struct bw::HidNodeInfo { QString devPath; uint16_t vendorId = 0; uint16_t productId = 0; QString hidName; QByteArray reportDescriptor; bool readableWritable = false; };`
  - `class bw::IHidHandle`:
    - `virtual ~IHidHandle() = default;`
    - `virtual int writeReport(std::span<const uint8_t> data) = 0;` (`< 0` sets negative `-errno`)
    - `virtual int readReport(std::span<uint8_t> out, int timeoutMs) = 0;` (`0` on timeout, `> 0` bytes read, `< 0` `-errno`)
    - `virtual int sendFeatureReport(std::span<const uint8_t> data) = 0;`
    - `virtual int getFeatureReport(std::span<uint8_t> buf) = 0;` (`buf[0]` holds report ID)
  - `class bw::IHidTransport`:
    - `virtual QList<HidNodeInfo> enumerateNodes() = 0;`
    - `virtual std::unique_ptr<IHidHandle> openNode(const QString &devPath, int *errnoOut = nullptr) = 0;`
    - `static bool descriptorHasReportId(const QByteArray &desc, uint8_t reportId);` (checks `[0x85, reportId]`).
  - `class bw::IDeviceProvider`:
    - `virtual QString providerType() const = 0;` (`"compx_17b"`, `"hid_template"`, `"upower"`)
    - `virtual QList<DiscoveredDevice> discover() = 0;`
    - `virtual std::optional<DeviceReading> pollDevice(const QString &sourceId, bool forceSettingsRefresh = false) = 0;`
  - `class bw::CompxHidProvider : public IDeviceProvider` (`CompxHidProvider(const ProfileRegistry &registry, std::shared_ptr<IHidTransport> transport)`).
  - `class bw::HidTemplateProvider : public IDeviceProvider` (`HidTemplateProvider(const ProfileRegistry &registry, std::shared_ptr<IHidTransport> transport)`).

- [ ] **Step 1: Write the failing test `tests/test_hid_providers.cpp`**

Create an in-memory `FakeHidTransport` + `FakeHidHandle` and test:
- `testCompxSkipsUnrelatedPacketsAndReadsBatteryPlusEeprom` *(Review Focus #3)*: fake `/dev/hidraw4` emits an unsolicited `0x10` packet and a `0x02` packet before the real `0x03` awake response (`01 95 28 bb`), then returns live `0x04` (`30%`, `3729 mV`), then 5 EEPROM chunks (`0x0000..0x002F`) with `1000 Hz` and `1600 DPI`; verify `pollDevice("vgn-dragonfly")` returns `Active`, `30%`, `3729 mV`, `1000 Hz`, `1600 DPI`.
- `testCompxSleepDoesNotSendBatteryOrEeprom`: fake returns `0x03` sleeping (`00 95 28 bb`); verify `pollDevice` returns `Sleeping` with `batteryPercent == std::nullopt` AND fake recorded ZERO `0x04` or `0x08` writes.
- `testCompxSettingsCadence15s`: second `pollDevice` within 5s sends `0x03` + `0x04` but does NOT re-read EEPROM `0x08`; wake transition (`Sleeping -> Active`) or `forceSettingsRefresh = true` triggers EEPROM read immediately.
- `testMultiNodeSkipsPermissionDeniedAndArbitrates` *(Review Focus #4)*: both `3554:f505` (dongle, `Sleeping`) and `3554:f506` (wired, `Charging` 82%) present → returns `Charging` 82%; next case where `f506` returns `EACCES` on `openNode` and `f505` returns `Active` 45% → skips `f506` cleanly, returns `Active` 45%, and `discover()` surfaces permission hint if all nodes for a profile are `EACCES`.
- `testHidTemplateOutputAndFeatureAndTimeoutSleep`: test `hid_template` with `transport: "output"` (valid battery/charging/voltage), `transport: "feature"` (`HIDIOCSFEATURE`/`HIDIOCGFEATURE` mock), and read timeout returning `Sleeping` (not `0%`).

- [ ] **Step 2: Run test to verify it fails**

Run: `cmake --build build --target test_hid_providers && ctest --test-dir build -R test_hid_providers --output-on-failure`
Expected: FAIL.

- [ ] **Step 3: Implement `LinuxHidTransport`, `CompxHidProvider`, and `HidTemplateProvider`**

- `LinuxHidTransport`: scans `/sys/class/hidraw/hidraw*`, parses `HID_ID=BBBB:VVVVVVVV:PPPPPPPP` and `HID_NAME=` from `device/uevent`, reads `device/report_descriptor`, checks `access("/dev/hidrawX", R_OK | W_OK) == 0`; `openNode` opens with `O_RDWR | O_NONBLOCK`; `readReport` uses `poll(POLLIN, timeoutMs)`; feature reports use `<linux/hidraw.h>` `HIDIOCSFEATURE(len)` / `HIDIOCGFEATURE(len)`.
- `CompxHidProvider`: matches all nodes per profile's `match` list, retries up to 2 times with `500 ms` deadline, skips packets whose `buf[0] != 0x08 || buf[1] != cmd` (and address mismatch for `0x08`), arbitrates multi-node results by `Charging > Active > Sleeping > Disconnected`, closes handles on `ENODEV`/`EIO` for automatic hotplug recovery.
- `HidTemplateProvider`: builds request from `request_hex` + `checksum` (`none`/`compx_55`/`xor`), uses `writeReport`/`readReport` or `sendFeatureReport`/`getFeatureReport`, checks `response_min_len` and `response_match_bytes`, maps timeout / `online_offset` mismatch to `Sleeping`, and guards against `battery == 0 && voltage == 0`.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build --target test_hid_providers && ctest --test-dir build -R test_hid_providers --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/providers/IDeviceProvider.h src/providers/IHidTransport.h src/providers/LinuxHidTransport.h src/providers/LinuxHidTransport.cpp src/providers/CompxHidProvider.h src/providers/CompxHidProvider.cpp src/providers/HidTemplateProvider.h src/providers/HidTemplateProvider.cpp tests/test_hid_providers.cpp CMakeLists.txt
git commit -m "feat: implement LinuxHidTransport, CompxHidProvider, and HidTemplateProvider"
```

---

### Task 5: `UPowerProvider` & `DeviceManager` (`QAbstractListModel` + Background Polling)

**Files:**
- Create: `src/providers/UPowerProvider.h`
- Create: `src/providers/UPowerProvider.cpp`
- Create: `src/core/DeviceManager.h`
- Create: `src/core/DeviceManager.cpp`
- Modify: `CMakeLists.txt` (link `Qt6::DBus` in `battery_core`, add `test_device_manager`)
- Test: `tests/test_device_manager.cpp`

**Interfaces:**
- Consumes: `IDeviceProvider`, `CompxHidProvider`, `HidTemplateProvider`, `ProfileRegistry`, `DischargeCycleTracker`, `ConfigStore`.
- Produces:
  - `class bw::UPowerProvider : public QObject, public IDeviceProvider`:
    - Connects to `org.freedesktop.UPower` on `QDBusConnection::systemBus()`, subscribes to `DeviceAdded`/`DeviceRemoved` and per-device `org.freedesktop.DBus.Properties.PropertiesChanged`.
    - Filters out `DisplayDevice` (`Type == 0`), `LinePower` (`Type == 1`), and `!IsPresent`.
    - Maps `UPower.Type`: `5 -> Mouse`, `6 -> Keyboard`, `12 -> Gamepad`, `16/17/18/19 -> Headphones`, `2 -> Laptop`, else `Generic`.
    - Signal: `void deviceUpdated(const QString &sourceId, const bw::DeviceReading &reading);`
    - Signal: `void devicesChanged();`
  - `class bw::DeviceManager : public QAbstractListModel`:
    - `Q_PROPERTY(int count READ rowCount NOTIFY countChanged)`
    - `Q_PROPERTY(QString traySummary READ traySummary NOTIFY traySummaryChanged)`
    - QML Roles: `IdRole`, `NameRole`, `IconRole`, `StateRole`, `StateLabelRole`, `BatteryPercentRole`, `HasBatteryRole`, `VoltageTextRole`, `PollingTextRole`, `DpiTextRole`, `ActiveTimeCompactRole`, `ActiveTimeDetailedRole`, `CalendarTimeDetailedRole`, `CycleStartDateRole`, `CycleDeltaTextRole`, `IsChargingRole`, `IsSleepingRole`, `IsDisconnectedRole`.
    - Methods:
      - `DeviceManager(std::shared_ptr<ConfigStore> configStore, std::shared_ptr<DischargeCycleTracker> cycleTracker, std::vector<std::shared_ptr<IDeviceProvider>> providers, QObject *parent = nullptr);`
      - `void initialize();` (loads state & config; if `configStore->exists()` is false, auto-discovers and adds matching `compx_17b` devices like VGN Dragonfly; starts background `QThread` polling timer at 5s + 60s periodic state flush).
      - `void shutdown();` (stops worker thread cleanly and flushes `config.json` + `state.json`).
      - `QList<DiscoveredDevice> discoverAll();`
      - `bool addDevice(const DeviceConfig &cfg);`
      - `bool removeDevice(const QString &deviceId);`
      - `bool updateDeviceMeta(const QString &deviceId, const QString &displayName, IconType icon);`
      - `Q_INVOKABLE void resetDeviceCycle(const QString &deviceId);`
      - `QList<DeviceConfig> trackedDevices() const;`
      - `AppConfig currentConfig() const;` / `void saveWindowGeometry(int x, int y, const QString &screenName);`

- [ ] **Step 1: Write the failing test `tests/test_device_manager.cpp`**

Use a lightweight `MockProvider` (no real hardware or D-Bus required) and test:
- `testFirstRunAutoAddsCompxDevice`: when `config.json` does not exist and `MockProvider("compx_17b")` discovers `vgn-dragonfly`, `initialize()` automatically adds it (`rowCount() == 1`) and saves `config.json`.
- `testAddRenameRemoveAndModelRoles`: adding a 2nd device emits `countChanged` (`count == 2`), polling updates `BatteryPercentRole` (`30`), `PollingTextRole` (`"1K Hz"`), `DpiTextRole` (`"1600 DPI"`), `VoltageTextRole` (`"3.73 В"`), `ActiveTimeCompactRole`, `traySummary`; renaming and removing update model and persist to `config.json`.
- `testSleepPreservesCachedRoleValues`: after receiving `Active` 30% / 1000 Hz / 1600 DPI, receiving `Sleeping` keeps `BatteryPercentRole == 30`, `PollingTextRole == "1K Hz"`, `DpiTextRole == "1600 DPI"`, sets `IsSleepingRole == true`, `StateLabelRole == "Спить"`.

- [ ] **Step 2: Run test to verify it fails**

Run: `cmake --build build --target test_device_manager && ctest --test-dir build -R test_device_manager --output-on-failure`
Expected: FAIL.

- [ ] **Step 3: Implement `UPowerProvider.{h,cpp}` and `DeviceManager.{h,cpp}`**

Ensure all HID `pollDevice` calls execute on a dedicated background worker `QObject` living in a `QThread` (marshaling `DeviceReading` back to the GUI thread via queued signal/slot so `/dev/hidraw` timeouts never freeze QML or tray interactions). Format polling rate cleanly (`>= 1000` and divisible by 1000 → `"1K Hz"`, `"4K Hz"`, else `"500 Hz"`).

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build --target test_device_manager && ctest --test-dir build -R test_device_manager --output-on-failure`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add src/providers/UPowerProvider.h src/providers/UPowerProvider.cpp src/core/DeviceManager.h src/core/DeviceManager.cpp tests/test_device_manager.cpp CMakeLists.txt
git commit -m "feat: implement UPowerProvider and DeviceManager model with background HID polling"
```

---

### Task 6: SVG Icons & QML Adaptive macOS Glass Widget (Layout A)

**Files:**
- Create: `resources/icons/mouse.svg`
- Create: `resources/icons/headphones.svg`
- Create: `resources/icons/keyboard.svg`
- Create: `resources/icons/gamepad.svg`
- Create: `resources/icons/laptop.svg`
- Create: `resources/icons/generic.svg`
- Create: `resources/icons/bolt.svg`
- Create: `resources/icons/tray.svg`
- Create: `resources/qml/DeviceRing.qml`
- Create: `resources/qml/MainWidget.qml`
- Create: `resources/resources.qrc`
- Modify: `CMakeLists.txt` (enable `CMAKE_AUTORCC ON`, add `resources/resources.qrc` embedding `icons/`, `qml/`, and `profiles/vgn-dragonfly.json`)

**Interfaces:**
- Consumes: `deviceManager` context property (`bw::DeviceManager*`) and `windowController` context property (`bw::DesktopWidgetWindow*` with `Q_INVOKABLE void beginDrag(double localX, double localY)`, `Q_INVOKABLE void dragBy(double dx, double dy)`, `Q_INVOKABLE void endDrag()`, `Q_INVOKABLE void updateContentSize(int w, int h)`, `Q_INVOKABLE void showContextMenu(const QString &deviceId, double localX, double localY)`, `Q_INVOKABLE void showHoverTooltip(int index, double localX, double localY)`, `Q_INVOKABLE void hideHoverTooltip()`).
- Produces: QML entrypoint `qrc:/qml/MainWidget.qml`, embedded `qrc:/icons/*.svg` assets, and built-in `qrc:/profiles/vgn-dragonfly.json`.

- [ ] **Step 1: Create crisp monochrome white SVG icons in `resources/icons/`**

Create clean 24×24 viewBox SVGs matching the macOS battery widget look (`mouse.svg`, `headphones.svg`, `keyboard.svg`, `gamepad.svg`, `laptop.svg`, `generic.svg`, `bolt.svg`, and `tray.svg`).

- [ ] **Step 2: Create `resources/qml/DeviceRing.qml`**

Canvas/QtQuick.Shapes circular progress arc:
- Properties: `size`, `percent` (0..100), `hasBattery`, `iconName`, `isCharging`, `isSleeping`, `isDisconnected`.
- Track stroke `rgba(255,255,255,0.22)`, active arc starting at `-90°` with rounded caps and smooth `Behavior on animatedPercent`.
- Exact spec §5.2 colors: `> 30` → `#34D859`, `16..30` → `#FFCC00`, `<= 15` → `#FF453A`; `isCharging` → `#34D859` + `bolt.svg` badge; `isSleeping || isDisconnected` → `opacity: 0.55`.

- [ ] **Step 3: Create `resources/qml/MainWidget.qml`**

- `MainWidget.qml`:
  - Transparent root background, macOS frosted glass card (`radius: 22`, `color: Qt.rgba(185/255, 195/255, 210/255, 0.24)`, `border.width: 1`, `border.color: Qt.rgba(1, 1, 1, 0.22)`).
  - **Adaptive Layout A:**
    - `deviceManager.count <= 1`: horizontal capsule (`~255 × 96` logical px) — left `58×58` `DeviceRing` + `%`, right column with device `name`, telemetry pill badges (`pollingText`, `dpiText` hidden when empty), and active cycle line (`Активно: 18г 40хв` / `Спить · 18г 40хв` / `Заряджається…`). Empty state if 0 devices: concise prompt `Додайте девайс у треї`.
    - `deviceManager.count >= 2`: horizontal strip (`76 px` per slot) with `50×50` `DeviceRing` + `%` + compact subline (`1K · 18г` or `6г 15хв` or `Спить`).
  - Left-button drag handler calls `windowController.beginDrag(...)` / `dragBy(dx, dy)` / `endDrag()` (using press-local anchor to avoid jitter).
  - Right-click on a device slot calls `windowController.showContextMenu(model.deviceId, ...)`.
  - Hovering a slot for `300 ms` calls `windowController.showHoverTooltip(index, localX, localY)` (and `hideHoverTooltip()` on exit/drag) so the rich tooltip renders outside the compact Wayland `LayerShell` surface without clipping.
  - Reports implicit card size changes to `windowController.updateContentSize(w, h)`.

- [ ] **Step 4: Register `resources/resources.qrc` in `CMakeLists.txt` and verify QML syntax**

Run: `cmake -B build -G Ninja && cmake --build build && (command -v qmllint-qt6 >/dev/null && qmllint-qt6 resources/qml/*.qml || echo "qmllint not installed")`
Expected: Build succeeds and `qmllint` reports zero syntax errors.

- [ ] **Step 5: Commit**

```bash
git add resources/ CMakeLists.txt
git commit -m "feat: add SVG icons and adaptive macOS glass QML widget (Layout A)"
```

---

### Task 7: `DesktopWidgetWindow`, `TrayController`, `AddDeviceDialog` & `main.cpp`

**Files:**
- Create: `src/ui/DesktopWidgetWindow.h`
- Create: `src/ui/DesktopWidgetWindow.cpp`
- Create: `src/ui/TrayController.h`
- Create: `src/ui/TrayController.cpp`
- Create: `src/ui/AddDeviceDialog.h`
- Create: `src/ui/AddDeviceDialog.cpp`
- Create: `src/main.cpp`
- Modify: `CMakeLists.txt` (define `battery-widget` executable linking `battery_core`, `Qt6::Gui`, `Qt6::Widgets`, `Qt6::Quick`, `Qt6::Qml`, `Qt6::Svg`, `LayerShellQt::Interface`, `KF6::WindowSystem`)

**Interfaces:**
- Consumes: `bw::DeviceManager`, `bw::ProfileRegistry`, `bw::ConfigStore`, `bw::DischargeCycleTracker`, `bw::CompxHidProvider`, `bw::HidTemplateProvider`, `bw::UPowerProvider`, `qrc:/qml/MainWidget.qml`.
- Produces: Executable `build/battery-widget`.

- [ ] **Step 1: Implement `DesktopWidgetWindow.{h,cpp}`**

Subclass/wrap `QQuickView`:
- Transparent surface format (`QSurfaceFormat::setAlphaBufferSize(8)`, `setColor(Qt::transparent)`, `Qt::FramelessWindowHint`).
- Configure `LayerShellQt::Window::get(view)` BEFORE `show()`:
  - `setLayer(LayerShellQt::Window::LayerBottom)`
  - `setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft))`
  - `setExclusiveZone(-1)`
  - `setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone)`
  - `setActivateOnShow(false)`
  - `setScope(QStringLiteral("battery-widget"))`
- Position restoration: restore `(x, y, screenName)` from `DeviceManager::currentConfig()`, clamped inside target screen's available geometry; default to top-right (`screenWidth - width - 24`, `24`) when `windowX < 0`.
- Dragging: `dragBy(dx, dy)` updates integer `(m_x, m_y)` clamped to screen bounds, applies `layerWindow->setMargins(QMargins(m_x, m_y, 0, 0))` and triggers `view->requestUpdate()` / surface commit; `endDrag()` persists `(m_x, m_y, screenName)` via `DeviceManager::saveWindowGeometry(...)`.
- Glass blur: on resize/show, build rounded `QPainterPath` → `QRegion` (`radius = 22`) and call `KWindowEffects::enableBlurBehind(view, true, roundedRegion)` whenever `KWindowEffects::isEffectAvailable(KWindowEffects::BlurBehind)`.
- Context menu (`showContextMenu`): opens `QMenu` with `Скинути цикл` and `Додати девайс…`.
- Rich hover tooltip: show a styled `QToolTip` / frameless `Qt::ToolTip` widget cleanly positioned near the hovered device so tooltips are never clipped by the compact `LayerShell` window bounds!

- [ ] **Step 2: Implement `TrayController.{h,cpp}` and `AddDeviceDialog.{h,cpp}`**

- `TrayController`: `QSystemTrayIcon` using `qrc:/icons/tray.svg`, updates tray tooltip on `DeviceManager::traySummaryChanged`, context menu has exactly 2 items: `Додати девайс…` and `Вийти` (connected to clean quit).
- `AddDeviceDialog` (`QDialog`, native KDE Breeze Widgets):
  - Top section «Знайдені пристрої» + button «Оновити»: displays `DeviceManager::discoverAll()` results (name, source type `HID`/`UPower`, battery `%` if readable, warning label with exact udev rule hint if `permissionDenied == true`), inline name input + icon combo (`Миша`, `Навушники`, `Клавіатура`, `Геймпад`, `Ноутбук`, `Інше`) + «Додати» button.
  - Bottom section «Додані у віджет»: lists `trackedDevices()` with inline rename/icon change, «Скинути цикл», and «Видалити» buttons.
  - Footer button «Відкрити папку профілів…» (`QDir().mkpath(ProfileRegistry::userProfilesDir())` + `QDesktopServices::openUrl(QUrl::fromLocalFile(...))`).

- [ ] **Step 3: Implement `src/main.cpp` and wire `battery-widget` in `CMakeLists.txt`**

- `QApplication` (`setQuitOnLastWindowClosed(false)` so closing `AddDeviceDialog` never quits the app!).
- Single-instance guard via `QLocalServer` (`"battery-widget-" + qEnvironmentVariable("USER")`): if another instance is already listening, exit 0 cleanly with a console log instead of spawning a duplicate desktop widget.
- Install POSIX `SIGTERM`/`SIGINT` handler (using self-pipe / `QSocketNotifier`) to invoke `QCoreApplication::quit()` cleanly.
- Connect `QCoreApplication::aboutToQuit` → `deviceManager->shutdown()`.
- Load profiles from `:/profiles`, `<exeDir>/../share/battery-widget/profiles`, `<exeDir>/profiles`, and `ProfileRegistry::userProfilesDir()`.

- [ ] **Step 4: Build entire project and run all unit tests**

Run: `cmake -B build -G Ninja && cmake --build build && ctest --test-dir build --output-on-failure`
Expected: Clean compile (zero errors), `build/battery-widget` created, all `CTest` suites PASS.

- [ ] **Step 5: Commit**

```bash
git add src/ui/ src/main.cpp CMakeLists.txt
git commit -m "feat: implement Wayland LayerShell desktop widget, tray controller, and AddDeviceDialog"
```

---

### Task 8: Packaging, Autostart Template, `README.md` & End-to-End Live Verification

**Files:**
- Create: `packaging/battery-widget.desktop.in`
- Create: `README.md`
- Modify: `CMakeLists.txt` (add `install(TARGETS battery-widget ...)`, install `profiles/*.json` and generated `battery-widget.desktop`)

**Interfaces:**
- Consumes: built `build/battery-widget` binary and `profiles/vgn-dragonfly.json`.
- Produces: installable binary + desktop autostart entry + documentation.

- [ ] **Step 1: Add `packaging/battery-widget.desktop.in`, install rules in `CMakeLists.txt`, and `README.md`**

`README.md` (Ukrainian) covers:
- Build & run commands (`cmake -B build -G Ninja && cmake --build build && ./build/battery-widget`).
- Running tests (`ctest --test-dir build --output-on-failure`).
- Optional autostart installation (`cp build/battery-widget.desktop ~/.config/autostart/`).
- Optional udev rule for wired VGN charging (`3554:f506` or all `3554` devices).
- How to add custom HID devices via `~/.config/battery-widget/profiles/*.json` (`compx_17b` and `hid_template` examples).

- [ ] **Step 2: Run full build + all unit tests + live Wayland smoke test**

Run:
1. `cmake -B build -G Ninja && cmake --build build && ctest --test-dir build --output-on-failure`
2. Launch `./build/battery-widget` briefly in the live KDE Plasma 6.8.4 Wayland session (`WAYLAND_DISPLAY=wayland-1`), verify zero QML/LayerShell errors in stderr, verify `config.json` and `state.json` are created with `vgn-dragonfly` auto-added, verify second launch exits cleanly (single-instance guard), and stop cleanly via `SIGTERM`.

- [ ] **Step 3: Commit**

```bash
git add packaging/ README.md CMakeLists.txt
git commit -m "docs: add README, autostart desktop template, and install targets"
```
