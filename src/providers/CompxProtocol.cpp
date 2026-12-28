#include "providers/CompxProtocol.h"

#include <algorithm>

namespace bw::compx {

uint8_t calcCrc(std::span<const uint8_t> bytes) {
    uint8_t acc = 0x55;
    for (uint8_t b : bytes) {
        acc = static_cast<uint8_t>(acc - b);
    }
    return acc;
}

std::array<uint8_t, kPacketSize> buildRequest(uint8_t cmd, uint16_t addr, uint8_t dlen) {
    std::array<uint8_t, kPacketSize> pkt{};
    pkt[0] = kReportId;
    pkt[1] = cmd;
    pkt[2] = 0x00;
    pkt[3] = static_cast<uint8_t>((addr >> 8) & 0xFF);
    pkt[4] = static_cast<uint8_t>(addr & 0xFF);
    pkt[5] = dlen;
    pkt[16] = calcCrc(std::span<const uint8_t>(pkt).first(16));
    return pkt;
}

bool isValidResponse(std::span<const uint8_t> frame, uint8_t expectedCmd,
                     std::optional<uint16_t> expectedAddr) {
    if (frame.size() < kPacketSize) {
        return false;
    }
    if (frame[0] != kReportId || frame[1] != expectedCmd) {
        return false;
    }
    if (frame[2] != 0x00) {
        return false;
    }
    if (expectedAddr.has_value()) {
        const uint16_t gotAddr = static_cast<uint16_t>((uint16_t(frame[3]) << 8) | frame[4]);
        if (gotAddr != *expectedAddr) {
            return false;
        }
    }
    uint8_t sum = 0;
    for (size_t i = 0; i < kPacketSize; ++i) {
        sum = static_cast<uint8_t>(sum + frame[i]);
    }
    return sum == 0x55;
}

std::optional<bool> parseOnlineResponse(std::span<const uint8_t> frame) {
    if (!isValidResponse(frame, kCmdOnline)) {
        return std::nullopt;
    }
    return frame[6] == 0x01;
}

std::optional<BatteryData> parseBatteryResponse(std::span<const uint8_t> frame) {
    if (!isValidResponse(frame, kCmdBattery)) {
        return std::nullopt;
    }
    const int percent = std::clamp<int>(frame[6], 0, 100);
    const bool charging = (frame[7] != 0);
    const int voltageMv = static_cast<int>((uint16_t(frame[8]) << 8) | frame[9]);
    if (percent == 0 && voltageMv == 0) {
        return std::nullopt;
    }
    return BatteryData{percent, charging, voltageMv};
}

std::optional<int> rateCodeToHz(uint8_t code) {
    switch (code) {
    case 8:  return 125;
    case 4:  return 250;
    case 2:  return 500;
    case 1:  return 1000;
    case 16: return 2000;
    case 32: return 4000;
    case 64: return 8000;
    default: return std::nullopt;
    }
}

std::pair<int, int> decodePixArtDpi(uint8_t x, uint8_t y, uint8_t ex) {
    uint32_t xv = ((uint32_t(x) | (((uint32_t(ex) & 0x0C) >> 2) << 8)) + 1) * 50;
    if (ex & 0x01) {
        xv *= 2;
    }
    uint32_t yv = ((uint32_t(y) | (((uint32_t(ex) & 0xC0) >> 6) << 8)) + 1) * 50;
    if (ex & 0x10) {
        yv *= 2;
    }
    return {static_cast<int>(xv), static_cast<int>(yv)};
}

EepromSettings parseEepromImage(std::span<const uint8_t> eeprom48) {
    EepromSettings out;
    if (eeprom48.size() < kEepromReadLen) {
        return out;
    }

    auto readPair = [&](size_t at) -> std::optional<uint8_t> {
        const uint8_t v = eeprom48[at];
        if (eeprom48[at + 1] == calcCrc(std::span<const uint8_t>(&v, 1))) {
            return v;
        }
        return std::nullopt;
    };

    if (auto rateCode = readPair(0)) {
        out.pollingRateHz = rateCodeToHz(*rateCode);
    }

    const auto stagesOpt = readPair(2);
    const auto activeOpt = readPair(4);
    const bool validStages = stagesOpt.has_value() && *stagesOpt >= 1 && *stagesOpt <= 8;
    const int stages = validStages ? static_cast<int>(*stagesOpt) : 0;
    const int active = (validStages && activeOpt.has_value() && *activeOpt < stages)
                           ? static_cast<int>(*activeOpt)
                           : -1;

    for (int i = 0; i < stages; ++i) {
        const size_t at = 12 + static_cast<size_t>(i) * 4;
        if (at + 4 > eeprom48.size()) {
            break;
        }
        const std::array<uint8_t, 3> trio = {eeprom48[at], eeprom48[at + 1], eeprom48[at + 2]};
        if (eeprom48[at + 3] != calcCrc(trio)) {
            continue;
        }
        auto [dx, dy] = decodePixArtDpi(trio[0], trio[1], trio[2]);
        out.dpiStages.append(dx);
        if (i == active) {
            out.activeDpiX = dx;
            out.activeDpiY = dy;
        }
    }

    return out;
}

} // namespace bw::compx
