#pragma once

#include <QList>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace bw::compx {

constexpr uint8_t kReportId = 0x08;
constexpr uint8_t kCmdOnline = 0x03;
constexpr uint8_t kCmdBattery = 0x04;
constexpr uint8_t kCmdGetEeprom = 0x08;
constexpr size_t kPacketSize = 17;
constexpr size_t kEepromReadLen = 48;
constexpr uint8_t kEepromChunk = 10;

struct BatteryData {
    int percent = 0;
    bool charging = false;
    int voltageMv = 0;
};

struct EepromSettings {
    std::optional<int> pollingRateHz;
    std::optional<int> activeDpiX;
    std::optional<int> activeDpiY;
    QList<int> dpiStages;
};

uint8_t calcCrc(std::span<const uint8_t> bytes);
std::array<uint8_t, kPacketSize> buildRequest(uint8_t cmd, uint16_t addr = 0, uint8_t dlen = 0);
bool isValidResponse(std::span<const uint8_t> frame, uint8_t expectedCmd,
                     std::optional<uint16_t> expectedAddr = std::nullopt);
std::optional<bool> parseOnlineResponse(std::span<const uint8_t> frame);
std::optional<BatteryData> parseBatteryResponse(std::span<const uint8_t> frame);
std::optional<int> rateCodeToHz(uint8_t code);
std::pair<int, int> decodePixArtDpi(uint8_t x, uint8_t y, uint8_t ex);
EepromSettings parseEepromImage(std::span<const uint8_t> eeprom48);

} // namespace bw::compx
