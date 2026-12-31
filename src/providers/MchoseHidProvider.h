#pragma once

#include "providers/IDeviceProvider.h"
#include "providers/IHidTransport.h"

#include <QHash>
#include <QString>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace bw {

namespace mchose {

// 1) BY / MchoseHub 2.4 GHz Receiver & Wired USB-C family:
//    X75, X75 V2, G75 Pro, G75 V2, G87, G87 V2, G98, G98 Pro, G98 V2,
//    GX87, GX87 V2, K87, K99, K99 V2, KX75, UT98, Z75, Z75S
inline constexpr uint16_t kVendorByReceiver = 0x41E4;
inline constexpr uint16_t kPidByReceiver    = 0x2001;
inline constexpr uint8_t  kByReportId       = 0x13;
inline constexpr uint8_t  kByCmdSignature   = 0x05;
inline constexpr uint8_t  kByCmdBattery     = 0x4A;

inline constexpr uint16_t kVendorByWired    = 0x258A;
inline constexpr uint16_t kPidByWired       = 0x010C;
inline constexpr uint8_t  kByWiredReportA   = 0x06;
inline constexpr uint8_t  kByWiredReportB   = 0x09;

// 2) Modern MCHOSE VID (0x3837):
//    - GLW keyboards (G75 V2, G87 V2, K99 V3, Mix 87-III):
//      0x3033 (2.4G), 0x300D (Mix 87-III), 0x2015 / 0x2020 / 0x2021 (USB cable)
//    - QHW Modern keyboards (K87 V3, G98 V3): 0x1015 (2.4G, report 0x4D, page 0xFF80)
//    - QHW Modern mice (K7 V2 Ultra+, A7 V3 Pro, V7 Pro, etc.):
//      0x1014, 0x1016, 0x1018, 0x101D, 0x102C, 0x102D, 0x4028, 0x4031 (report 0x4D)
inline constexpr uint16_t kVendorMchose     = 0x3837;
inline constexpr uint8_t  kGlwFlagRequest   = 0x55;
inline constexpr uint8_t  kGlwFlagReply     = 0xAA;
inline constexpr uint8_t  kGlwCmdFuncConfig = 0x05;

inline constexpr uint8_t  kModernReportId   = 0x4D;
inline constexpr uint16_t kModernCmdInfo    = 0x0900;

enum class ProtocolKind {
    None,
    ByReceiver,
    ByWired,
    GlwKeyboard,
    ModernKeyboard,
    ModernMouse,
};

struct ByPacket {
    uint8_t command = 0;
    uint8_t count = 0;
    uint8_t sequence = 0;
    uint8_t layerOrPage = 0;
    uint8_t payloadLen = 0;
    std::array<uint8_t, 14> payload{};
};

struct BatteryReply {
    int percent = 0;
    bool charging = false;
    bool full = false;
    bool linked = true;
    uint16_t pairedModelId = 0;
};

ProtocolKind classifyDevice(uint16_t vid, uint16_t pid);
bool isSupportedDevice(uint16_t vid, uint16_t pid);
QString fallbackModelName(uint16_t vid, uint16_t pid);
QString cleanDisplayName(const QString &hidName, const QString &fallback);

// --- Protocol 1: BY 2.4 GHz Receiver (41E4:2001) ---
uint8_t byReceiverChecksum(std::span<const uint8_t> bytes);
std::array<uint8_t, 20> buildByReceiverRequest(uint8_t command);
std::optional<ByPacket> parseByReceiverPacket(std::span<const uint8_t> raw,
                                              std::optional<uint8_t> expectedCommand = std::nullopt);
std::optional<BatteryReply> parseByBatteryPayload(std::span<const uint8_t> payload);
QString lookupByWirelessSignature(std::span<const uint8_t> signature);

// --- Protocol 2: BY USB-C Wired (258A:010C) ---
std::array<uint8_t, 520> buildByWiredBatteryRequest(uint8_t reportId);
std::optional<BatteryReply> parseByWiredBatteryResponse(uint8_t expectedReportId,
                                                        std::span<const uint8_t> resp);

// --- Protocol 3: GLW Keyboards (3837:3033 / 300D / 2015 / 2020 / 2021) ---
std::array<uint8_t, 65> buildGlwFuncConfigRequest();
std::optional<BatteryReply> parseGlwFuncConfigReply(std::span<const uint8_t> raw);

// --- Protocol 4: QHW Modern (3837:1015 keyboards & 3837 modern mice) ---
uint8_t xorRange(std::span<const uint8_t> buf, size_t from, size_t to);
std::array<uint8_t, 64> buildModernDeviceInfoRequest();
std::optional<BatteryReply> parseModernDeviceInfoReply(std::span<const uint8_t> raw,
                                                       bool isKeyboard);
QString modernKeyboardModelName(uint16_t modelId);

} // namespace mchose

// Native HID battery provider for MCHOSE wireless/wired keyboards (X75, X75 V2,
// G75 Pro/V2, G87/V2, G98/Pro/V2/V3, GX87/V2, K87/V3, K99/V2/V3, KX75, UT98,
// Z75/Z75S, Mix 87-III) and modern 0x3837 MCHOSE mice.
class MchoseHidProvider : public IDeviceProvider {
public:
    explicit MchoseHidProvider(std::shared_ptr<IHidTransport> transport,
                               int ioTimeoutMs = 350,
                               int wiredSettleMs = 160);

    QString providerType() const override { return QStringLiteral("mchose_hid"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

private:
    struct CachedPoll {
        std::chrono::steady_clock::time_point nextAsk{};
        DeviceReading reading;
    };

    std::optional<DeviceReading> queryByReceiver(const HidNodeInfo &node,
                                                 QString *detectedModelOut,
                                                 bool querySignature,
                                                 bool &fatalIoOut);
    std::optional<DeviceReading> queryByWired(const HidNodeInfo &node, bool &fatalIoOut);
    std::optional<DeviceReading> queryGlwKeyboard(const HidNodeInfo &node, bool &fatalIoOut);
    std::optional<DeviceReading> queryModernDevice(const HidNodeInfo &node,
                                                   bool isKeyboard,
                                                   QString *detectedModelOut,
                                                   bool &fatalIoOut);

    std::shared_ptr<IHidTransport> m_transport;
    int m_ioTimeoutMs = 350;
    int m_wiredSettleMs = 160;
    QHash<QString, CachedPoll> m_pollCache;
    std::mutex m_mutex;
};

} // namespace bw
