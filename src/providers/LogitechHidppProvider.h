#pragma once

#include "core/ChargingInferenceTracker.h"
#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <QHash>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace bw {

namespace logitech {

inline constexpr uint16_t kVendorId = 0x046D;
inline constexpr uint16_t kPidG435Acb = 0x0ACB;
inline constexpr uint16_t kPidG435Adf = 0x0ADF;

inline constexpr uint8_t kHidppShortReport = 0x10;
inline constexpr uint8_t kHidppLongReport = 0x11;
inline constexpr size_t kHidppShortLen = 7;
inline constexpr size_t kHidppLongLen = 20;
inline constexpr uint8_t kHidppDeviceDirect = 0xFF;

inline constexpr uint16_t kFeatureRoot = 0x0000;
inline constexpr uint16_t kFeatureDeviceName = 0x0005;
inline constexpr uint16_t kFeatureBatteryStatus = 0x1000;
inline constexpr uint16_t kFeatureBatteryVoltage = 0x1001;
inline constexpr uint16_t kFeatureUnifiedBattery = 0x1004;
inline constexpr uint16_t kFeatureAdcMeasurement = 0x1F20;

// G435 SoC commands (Airoha/Audiowise "PA"/"PI" layer)
inline constexpr uint8_t kG435CatOta = 0x06;
inline constexpr uint8_t kG435CatWireless = 0x0E;
inline constexpr uint8_t kG435RemoteGetMode = 0xE0;
inline constexpr uint8_t kG435RemoteSetMode = 0xE1;
inline constexpr uint8_t kG435RemoteGetConnect = 0xE3;

struct BatteryResult {
    int percent = 0;
    bool charging = false;
    std::optional<int> voltageMv;
};

using G435ChargingTracker = ChargingInferenceTracker;

// Pure G435 protocol helpers
uint16_t g435Crc16Xmodem(std::span<const uint8_t> data);
std::vector<uint8_t> g435PaCommand(uint8_t category, uint8_t seq, uint8_t len,
                                   std::span<const uint8_t> payload);
std::array<uint8_t, 64> g435AdfFrame(uint8_t cmd, std::span<const uint8_t> body);
std::optional<uint16_t> g435ParseBatteryRaw(std::span<const uint8_t> buf);
bool g435IsBatteryMv(uint16_t mv);
std::optional<uint16_t> g435ParseBatteryMv(std::span<const uint8_t> buf);
std::optional<uint8_t> g435ParseRemoteValue(std::span<const uint8_t> buf, uint8_t cmd);
int g435MillivoltsToPercent(uint16_t mv);
bool isG435AudioBusy(const QString &asoundDir = QStringLiteral("/proc/asound"));

// Pure HID++ 2.0 protocol helpers
std::array<uint8_t, kHidppLongLen> hidppBuildLongRequest(uint8_t deviceIndex,
                                                         uint8_t featureIndex,
                                                         uint8_t funcSwId,
                                                         uint8_t p0 = 0,
                                                         uint8_t p1 = 0,
                                                         uint8_t p2 = 0);
std::optional<BatteryResult> hidppDecipherUnifiedBattery(std::span<const uint8_t> params);
std::optional<BatteryResult> hidppDecipherBatteryStatus(std::span<const uint8_t> params);
std::optional<BatteryResult> hidppDecipherBatteryVoltage(std::span<const uint8_t> params);
std::optional<BatteryResult> hidppDecipherAdcMeasurement(std::span<const uint8_t> params);
int hidppVoltageToPercent(uint16_t mv);
IconType hidppMapDeviceType(uint8_t deviceType);
IconType guessLogitechIcon(uint16_t pid, const QString &name);

} // namespace logitech

class LogitechHidppProvider : public IDeviceProvider {
public:
    explicit LogitechHidppProvider(std::shared_ptr<IHidTransport> transport,
                                   QString asoundDir = QStringLiteral("/proc/asound"));

    QString providerType() const override { return QStringLiteral("logitech_hidpp"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh) override;

private:
    struct G435Cache {
        std::optional<DeviceReading> lastReading;
        std::chrono::steady_clock::time_point lastAttempt{};
        std::chrono::steady_clock::time_point lastSuccess{};
        bool hasPolledOnce = false;
        logitech::G435ChargingTracker chargingTracker;
    };

    struct HidppFeatureCache {
        uint16_t featureId = 0;
        uint8_t featureIndex = 0;
        bool valid = false;
    };

    std::optional<DeviceReading> pollG435(uint16_t pid, const QList<HidNodeInfo> &nodes,
                                          bool forceRefresh);
    std::optional<DeviceReading> pollG435Acb(const HidNodeInfo &node, bool forceRefresh);
    std::optional<DeviceReading> pollG435Adf(const HidNodeInfo &node, bool forceRefresh);
    std::optional<DeviceReading> pollHidpp(uint16_t pid, uint8_t deviceIndex,
                                           const QList<HidNodeInfo> &nodes);

    std::shared_ptr<IHidTransport> m_transport;
    QString m_asoundDir;
    std::mutex m_mutex;
    QHash<uint16_t, G435Cache> m_g435Cache;
    QHash<QString, HidppFeatureCache> m_featureCache;
};

} // namespace bw
