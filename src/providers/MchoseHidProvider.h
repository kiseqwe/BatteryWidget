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
#include <vector>

namespace bw {

namespace mchose {

// 1) BY / V1 2.4 GHz Receivers & Wired USB-C keyboards:
//    X75, X75 V2, G75 Pro, G75 V2, G87, G87 V2, G98, G98 Pro, G98 V2,
//    GX87, GX87 V2, K87, K99, K99 V2, KX75, UT98, Z75, Z75S
inline constexpr uint16_t kVendorByReceiver = 0x41E4;
inline constexpr uint16_t kPidByReceiver    = 0x2001;
inline constexpr uint16_t kPidByG98V2       = 0x2004;
inline constexpr uint16_t kVendorCompxBy    = 0x3554;
inline constexpr uint16_t kPidCompxByFa09   = 0xFA09;
inline constexpr uint16_t kPidCompxByFa08   = 0xFA08;
inline constexpr uint16_t kPidCompxByFb40   = 0xFB40;
inline constexpr uint16_t kVendorAppleBy    = 0x05AC;
inline constexpr uint16_t kPidAppleBy       = 0x024F;
inline constexpr uint8_t  kByReportId       = 0x13;
inline constexpr uint8_t  kByCmdSignature   = 0x05;
inline constexpr uint8_t  kByCmdPush        = 0x0A;
inline constexpr uint8_t  kByCmdBattery     = 0x4A;

inline constexpr uint16_t kVendorByWired    = 0x258A;
inline constexpr uint16_t kPidByWired       = 0x010C;
inline constexpr uint16_t kPidByZ75S        = 0x01BB;
inline constexpr uint8_t  kByWiredReportA   = 0x06;
inline constexpr uint8_t  kByWiredReportB   = 0x09;

// 2) Modern MCHOSE VID (0x3837):
//    - BY/V1 receiver: 0x201B (G87 V2)
//    - GLW / CZ keyboards: 0x3033, 0x2010 (dongles), 0x300D, 0x302C (Mix 87-III),
//      0x200F (K87S), 0x2015 / 0x2019 (G87 V2), 0x201F / 0x2020 (K99 V3), 0x2021 / 0x2022 (G75 V2)
//    - V3 0x4D keyboards: 0x1015 (dongle), 0x2023/2024 (K87 V3), 0x2025/2026 (G98 V3), 0x2029/202A (G87 V3)
//    - Modern 0x4D mice: receivers 0x1014/1016/1018/101C/101D/102C/102D + all 23 wired PIDs (0x4026..0x4042)
//    - Classic / Realtek inverted-feature mice: 0x1000/1001/1009/100A/100B/100C/1012 + wired 0x4010..0x4150
//    - G3 V2 Gmouse: 0x4245 (2.4G), 0x418C (wired)
//    - Headsets: 0x6045 (X9), 0x6009/600A/600D (V9 Turbo), 0x6011 (V9 Pro 2), 0x6013 (R9)
inline constexpr uint16_t kVendorMchose     = 0x3837;
inline constexpr uint16_t kVendorClassic    = 0x5253;
inline constexpr uint16_t kVendorRealtek    = 0x0BDA;
inline constexpr uint16_t kPidRealtekA5U    = 0x4762;
inline constexpr uint16_t kVendorA5Gen1     = 0x2023;
inline constexpr uint16_t kVendorHeadsetBlk = 0x291D;
inline constexpr uint16_t kPidHeadsetV9Pro  = 0x385D;

inline constexpr uint8_t  kGlwFlagRequest   = 0x55;
inline constexpr uint8_t  kGlwFlagReply     = 0xAA;
inline constexpr uint8_t  kGlwCmdFuncConfig = 0x05;

inline constexpr uint8_t  kModernReportId   = 0x4D;
inline constexpr uint16_t kModernCmdInfo    = 0x0900;
inline constexpr uint16_t kModernCmdEvent   = 0x0600;

inline constexpr uint8_t  kClassicCmdStatus = 0x06;
inline constexpr uint8_t  kClassicReport12  = 0x12;
inline constexpr uint8_t  kClassicReport11  = 0x11;

inline constexpr uint8_t  kHeadsetReportId  = 0x55;
inline constexpr uint8_t  kHeadsetBlkCmd    = 0x65;
inline constexpr uint8_t  kHeadsetBlkOff    = 0x0A;
inline constexpr uint8_t  kHeadsetMcStart   = 0xAA;
inline constexpr uint8_t  kHeadsetMcVer     = 0x01;
inline constexpr uint8_t  kHeadsetMcReadBat = 0x0B;
inline constexpr uint8_t  kHeadsetMcNotify  = 0x22;

enum class ProtocolKind {
    None,
    ByReceiver,
    ByWired,
    GlwKeyboard,
    ModernKeyboard,
    ModernMouse,
    ClassicMouse,
    Gmouse,
    A5Gen1Mouse,
    HeadsetBlk,
    HeadsetMc,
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
    bool percentValid = true;
    bool charging = false;
    bool full = false;
    bool linked = true;
    uint16_t pairedVid = 0;
    uint16_t pairedModelId = 0;
};

ProtocolKind classifyDevice(uint16_t vid, uint16_t pid, const QString &hidName = {});
bool isSupportedDevice(uint16_t vid, uint16_t pid, const QString &hidName = {});
IconType iconForKind(ProtocolKind kind);
QString fallbackModelName(uint16_t vid, uint16_t pid);
QString cleanDisplayName(const QString &hidName, const QString &fallback);

// --- Protocol 1: BY / V1 2.4 GHz Receiver ---
uint8_t byReceiverChecksum(std::span<const uint8_t> bytes);
std::array<uint8_t, 20> buildByReceiverRequest(uint8_t command, uint8_t packetParam = 0x01);
std::optional<ByPacket> parseByReceiverPacket(std::span<const uint8_t> raw,
                                              std::optional<uint8_t> expectedCommand = std::nullopt);
std::optional<BatteryReply> parseByBatteryPayload(std::span<const uint8_t> payload,
                                                  bool g98V2ChargingQuirk = false);
std::optional<BatteryReply> parseByPushPacket(std::span<const uint8_t> raw);
QString lookupByWirelessSignature(std::span<const uint8_t> signature);
QString lookupBySessionAck(std::span<const uint8_t> raw);

// --- Protocol 2: BY USB-C Wired (258A:010C) ---
std::array<uint8_t, 520> buildByWiredBatteryRequest(uint8_t reportId);
std::optional<BatteryReply> parseByWiredBatteryResponse(uint8_t expectedReportId,
                                                        std::span<const uint8_t> resp);

// --- Protocol 3: GLW / CZ Keyboards (3837:3033 / 2010 / 300D / 200F..2022) ---
std::array<uint8_t, 65> buildGlwFuncConfigRequest();
std::optional<BatteryReply> parseGlwFuncConfigReply(std::span<const uint8_t> raw);

// --- Protocol 4 & 5: QHW Modern 0x4D (V3 Keyboards & Modern Mice) ---
uint8_t xorRange(std::span<const uint8_t> buf, size_t from, size_t to);
std::array<uint8_t, 64> buildModernDeviceInfoRequest(uint8_t flags = 0x01);
std::optional<BatteryReply> parseModernDeviceInfoReply(std::span<const uint8_t> raw,
                                                       bool isKeyboard);
std::optional<BatteryReply> parseModernStatusEvent(std::span<const uint8_t> raw);
QString modernKeyboardModelName(uint16_t modelId);
QString modernMouseModelName(uint16_t modelId);

// --- Protocol 6: Classic / Realtek Inverted-Feature Mice + E2 Passive ---
std::vector<uint8_t> buildClassicFeatureRequest(uint8_t reportId, size_t length = 65);
std::optional<BatteryReply> parseClassicFeatureReply(std::span<const uint8_t> raw,
                                                     uint8_t expectedReportId,
                                                     uint16_t usbVid,
                                                     uint16_t usbPid);
std::optional<BatteryReply> parseMouseV2E2Frame(std::span<const uint8_t> raw);
QString classicMouseModelName(uint16_t modelId);

// --- Protocol 7: Gmouse (MCHOSE G3 V2: 3837:4245 / 418C) ---
std::array<uint8_t, 65> buildGmouseBatteryRequest();
std::optional<BatteryReply> parseGmouseBatteryReply(std::span<const uint8_t> raw);

// --- Protocol 8: A5 Gen-1 Mice (2023:F013 / F015 / F017 / F018 / F019) ---
std::array<uint8_t, 65> buildA5Gen1BatteryRequest();
std::optional<BatteryReply> parseA5Gen1BatteryReply(std::span<const uint8_t> raw);

// --- Protocol 9: Headsets BLK / Bare 0x55 0x65 (V9 Pro, X9, V9 Turbo) ---
std::array<uint8_t, 64> buildHeadsetBlkRequest();
std::optional<BatteryReply> parseHeadsetBlkReply(std::span<const uint8_t> raw,
                                                 bool acceptUnsetState = false);

// --- Protocol 10: Headsets MC 0x55 0xAA (V9 Pro 2, R9) ---
std::array<uint8_t, 64> buildHeadsetMcRequest();
std::optional<BatteryReply> parseHeadsetMcReply(std::span<const uint8_t> raw);

} // namespace mchose

// Native HID battery provider for the full MCHOSE device ecosystem:
// - Wireless/wired keyboards (BY/V1, GLW/CZ, V3 0x4D)
// - Wireless/wired mice (Modern 0x4D, Classic/Realtek inverted feature, G3 V2 Gmouse, A5 Gen-1)
// - Wireless headsets (V9/V9 Pro/S9 Pro/G9 Pro/X9/V9 Turbo BLK & V9 Pro 2/R9 MC)
class MchoseHidProvider : public IDeviceProvider {
public:
    explicit MchoseHidProvider(std::shared_ptr<IHidTransport> transport,
                               int ioTimeoutMs = 650,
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
                                                 bool &fatalIoOut);
    std::optional<DeviceReading> queryByWired(const HidNodeInfo &node, bool &fatalIoOut);
    std::optional<DeviceReading> queryGlwKeyboard(const HidNodeInfo &node, bool &fatalIoOut);
    std::optional<DeviceReading> queryModernDevice(const HidNodeInfo &node,
                                                   bool isKeyboard,
                                                   QString *detectedModelOut,
                                                   bool &fatalIoOut);
    std::optional<DeviceReading> queryClassicMouse(const HidNodeInfo &node,
                                                   QString *detectedModelOut,
                                                   bool &fatalIoOut);
    std::optional<DeviceReading> queryGmouse(const HidNodeInfo &node, bool &fatalIoOut);
    std::optional<DeviceReading> queryA5Gen1Mouse(const HidNodeInfo &node, bool &fatalIoOut);
    std::optional<DeviceReading> queryHeadsetBlk(const HidNodeInfo &node, bool &fatalIoOut);
    std::optional<DeviceReading> queryHeadsetMc(const HidNodeInfo &node, bool &fatalIoOut);

    std::shared_ptr<IHidTransport> m_transport;
    int m_ioTimeoutMs = 650;
    int m_wiredSettleMs = 160;
    QHash<QString, CachedPoll> m_pollCache;
    std::mutex m_mutex;
};

} // namespace bw
