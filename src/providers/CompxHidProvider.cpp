#include "providers/CompxHidProvider.h"

#include "providers/CompxProtocol.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>

namespace bw {

namespace {

int stateRank(DeviceState s) {
    switch (s) {
    case DeviceState::Charging:     return 3;
    case DeviceState::Active:       return 2;
    case DeviceState::Sleeping:     return 1;
    case DeviceState::Disconnected: return 0;
    }
    return 0;
}

struct MatchedNode {
    HidNodeInfo node;
    HidMatchRule rule;
};

QList<MatchedNode> findMatchingNodes(const DeviceProfile &profile, const QList<HidNodeInfo> &nodes) {
    QList<MatchedNode> matched;
    for (const HidMatchRule &rule : profile.match) {
        for (const HidNodeInfo &node : nodes) {
            if (node.vendorId != rule.vendorId) {
                continue;
            }
            if (!rule.productIds.contains(node.productId)) {
                continue;
            }
            if (!IHidTransport::descriptorHasReportId(node.reportDescriptor, rule.reportId)) {
                continue;
            }
            matched.append({node, rule});
        }
    }
    return matched;
}

bool xferCompx(IHidHandle &handle, uint8_t cmd, uint16_t addr, uint8_t dlen,
               std::array<uint8_t, compx::kPacketSize> &respOut, bool &fatalIoError) {
    fatalIoError = false;
    const auto req = compx::buildRequest(cmd, addr, dlen);
    const std::optional<uint16_t> expectedAddr =
        (cmd == compx::kCmdGetEeprom) ? std::optional<uint16_t>{addr} : std::nullopt;

    constexpr int kMaxAttempts = 2;
    constexpr int kTimeoutMs = 500;
    std::array<uint8_t, 64> rxBuf{};

    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        const int w = handle.writeReport(req);
        if (w < 0) {
            if (-w == ENODEV || -w == EIO || -w == EBADF) {
                fatalIoError = true;
            }
            return false;
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kTimeoutMs);
        int readSteps = 0;
        while (readSteps++ < 16) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                break;
            }
            const int leftMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            const int r = handle.readReport(rxBuf, std::clamp(leftMs, 1, 120));
            if (r < 0) {
                if (-r == ENODEV || -r == EIO || -r == EBADF) {
                    fatalIoError = true;
                }
                return false;
            }
            if (r == 0) {
                break; // timeout on this attempt
            }
            const auto span = std::span<const uint8_t>(rxBuf.data(), static_cast<size_t>(r));
            if (compx::isValidResponse(span, cmd, expectedAddr)) {
                std::memcpy(respOut.data(), rxBuf.data(), compx::kPacketSize);
                return true;
            }
            // Otherwise unrelated HID report (e.g. 0x10/0x02/0x05) — continue reading
        }
    }
    return false;
}

bool readEepromImage(IHidHandle &handle, std::array<uint8_t, compx::kEepromReadLen> &imgOut,
                     bool &fatalIoError) {
    std::array<uint8_t, compx::kPacketSize> resp{};
    for (uint16_t addr = 0; addr < compx::kEepromReadLen; addr += compx::kEepromChunk) {
        const uint8_t chunk = static_cast<uint8_t>(
            std::min<size_t>(compx::kEepromChunk, compx::kEepromReadLen - addr));
        if (!xferCompx(handle, compx::kCmdGetEeprom, addr, chunk, resp, fatalIoError)) {
            return false;
        }
        std::memcpy(imgOut.data() + addr, resp.data() + 6, chunk);
    }
    return true;
}

QString formatUdevHint(uint16_t vid, uint16_t pid) {
    return QStringLiteral("SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"%1\", ATTRS{idProduct}==\"%2\", MODE=\"0666\"")
        .arg(vid, 4, 16, QLatin1Char('0'))
        .arg(pid, 4, 16, QLatin1Char('0'));
}

} // namespace

CompxHidProvider::CompxHidProvider(const ProfileRegistry &registry,
                                   std::shared_ptr<IHidTransport> transport)
    : m_registry(registry), m_transport(std::move(transport)) {}

QList<DiscoveredDevice> CompxHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    const QList<DeviceProfile> profiles = m_registry.profilesByProtocol(providerType());

    for (const DeviceProfile &profile : profiles) {
        const QList<MatchedNode> matched = findMatchingNodes(profile, allNodes);
        if (matched.isEmpty()) {
            continue;
        }

        DiscoveredDevice dev;
        dev.id = profile.id;
        dev.defaultName = profile.name;
        dev.icon = profile.icon;
        dev.provider = providerType();
        dev.sourceId = profile.id;
        dev.defaultHubUrl = profile.hubUrl;

        bool anyReadable = false;
        for (const MatchedNode &mn : matched) {
            if (mn.node.readableWritable) {
                anyReadable = true;
                break;
            }
        }

        if (!anyReadable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = formatUdevHint(matched.first().node.vendorId,
                                                matched.first().node.productId);
        } else {
            dev.connected = true;
            if (auto reading = pollDeviceLocked(profile.id, false)) {
                dev.batteryPercent = reading->batteryPercent;
            }
        }
        result.append(dev);
    }
    return result;
}

std::optional<DeviceReading> CompxHidProvider::pollDevice(const QString &sourceId,
                                                          bool forceSettingsRefresh) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return pollDeviceLocked(sourceId, forceSettingsRefresh);
}

std::optional<DeviceReading> CompxHidProvider::pollDeviceLocked(const QString &sourceId,
                                                                bool forceSettingsRefresh) {
    if (!m_transport) {
        return std::nullopt;
    }

    const auto profileOpt = m_registry.findById(sourceId);
    if (!profileOpt.has_value() || profileOpt->protocol != providerType()) {
        return std::nullopt;
    }
    const DeviceProfile &profile = *profileOpt;

    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    const QList<MatchedNode> matched = findMatchingNodes(profile, allNodes);
    if (matched.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        m_meta[sourceId].lastState = DeviceState::Disconnected;
        return disc;
    }

    PollMeta &meta = m_meta[sourceId];
    const auto now = std::chrono::steady_clock::now();
    const bool intervalElapsed = !meta.hasSettingsOnce ||
        std::chrono::duration_cast<std::chrono::seconds>(now - meta.lastSettingsPoll).count() >=
            profile.pollSettingsSec;

    std::optional<DeviceReading> best;
    bool sawWiredPermissionDenied = false;

    for (const MatchedNode &mn : matched) {
        int err = 0;
        auto handle = m_transport->openNode(mn.node.devPath, &err);
        if (!handle) {
            if (mn.rule.wired && (err == EACCES || err == EPERM)) {
                sawWiredPermissionDenied = true;
            }
            continue; // Silently skip EACCES/ENOENT on secondary node
        }

        DeviceReading candidate;
        bool fatalIo = false;
        std::array<uint8_t, compx::kPacketSize> resp{};

        bool online = true;
        if (!mn.rule.skipOnlineCheck) {
            if (!xferCompx(*handle, compx::kCmdOnline, 0, 0, resp, fatalIo)) {
                candidate.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
                if (!best.has_value() || stateRank(candidate.state) > stateRank(best->state)) {
                    best = candidate;
                }
                continue;
            }
            const auto onlineOpt = compx::parseOnlineResponse(resp);
            online = onlineOpt.value_or(false);
        }

        if (!online) {
            candidate.state = DeviceState::Sleeping;
            if (!best.has_value() || stateRank(candidate.state) > stateRank(best->state)) {
                best = candidate;
            }
            continue;
        }

        // Awake -> query 0x04 battery
        if (xferCompx(*handle, compx::kCmdBattery, 0, 0, resp, fatalIo)) {
            if (auto batt = compx::parseBatteryResponse(resp)) {
                candidate.state = (batt->charging || mn.rule.wired)
                                      ? DeviceState::Charging
                                      : DeviceState::Active;
                candidate.batteryPercent = batt->percent;
                candidate.voltageMv = batt->voltageMv;
            } else {
                // Invalid / sleep-race frame -> treat as Sleeping without overwriting cached %
                candidate.state = DeviceState::Sleeping;
            }
        } else {
            candidate.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
        }

        // Read EEPROM only when Active/Charging and due (startup, wake transition, interval, or forced)
        const bool wokeUp = (meta.lastState == DeviceState::Sleeping ||
                             meta.lastState == DeviceState::Disconnected);
        const bool wantSettings = (candidate.state == DeviceState::Active ||
                                   candidate.state == DeviceState::Charging) &&
                                  (forceSettingsRefresh || wokeUp || intervalElapsed);
        if (wantSettings) {
            std::array<uint8_t, compx::kEepromReadLen> img{};
            if (readEepromImage(*handle, img, fatalIo)) {
                const auto settings = compx::parseEepromImage(img);
                candidate.pollingRateHz = settings.pollingRateHz;
                candidate.activeDpiX = settings.activeDpiX;
                candidate.activeDpiY = settings.activeDpiY;
                candidate.dpiStages = settings.dpiStages;
                meta.lastSettingsPoll = now;
                meta.hasSettingsOnce = true;
            }
        }

        if (!best.has_value() || stateRank(candidate.state) > stateRank(best->state)) {
            best = candidate;
        }
    }

    // If the wired USB node is physically connected in sysfs (VID:PID + report descriptor matched)
    // but hidraw permissions (udev) aren't granted yet, reflect Charging while preserving cached %
    // whenever no readable node is actively reporting Active/Charging.
    if (sawWiredPermissionDenied &&
        (!best.has_value() ||
         best->state == DeviceState::Sleeping ||
         best->state == DeviceState::Disconnected)) {
        DeviceReading wiredFallback;
        wiredFallback.state = DeviceState::Charging;
        best = wiredFallback;
    }

    if (!best.has_value()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        meta.lastState = DeviceState::Disconnected;
        return disc;
    }

    meta.lastState = best->state;
    return best;
}

} // namespace bw
