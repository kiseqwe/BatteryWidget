#include "providers/HidTemplateProvider.h"

#include "providers/CompxProtocol.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <vector>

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

std::vector<uint8_t> buildTemplateRequest(const DeviceProfile &profile) {
    std::vector<uint8_t> req(profile.requestBytes.size());
    for (qsizetype i = 0; i < profile.requestBytes.size(); ++i) {
        req[static_cast<size_t>(i)] = static_cast<uint8_t>(profile.requestBytes[i]);
    }
    if (profile.checksum == ChecksumKind::Compx55) {
        if (req.size() == 16) {
            req.push_back(compx::calcCrc(req));
        } else if (!req.empty()) {
            req.back() = compx::calcCrc(std::span<const uint8_t>(req.data(), req.size() - 1));
        }
    } else if (profile.checksum == ChecksumKind::Xor) {
        uint8_t x = 0;
        for (uint8_t b : req) {
            x ^= b;
        }
        req.push_back(x);
    }
    return req;
}

bool matchesResponseBytes(const DeviceProfile &profile, std::span<const uint8_t> buf) {
    if (static_cast<int>(buf.size()) < profile.responseMinLen) {
        return false;
    }
    for (auto it = profile.responseMatchBytes.constBegin(); it != profile.responseMatchBytes.constEnd(); ++it) {
        const int off = it.key();
        if (off < 0 || static_cast<size_t>(off) >= buf.size() || buf[static_cast<size_t>(off)] != it.value()) {
            return false;
        }
    }
    return true;
}

struct MatchedTemplateNode {
    HidNodeInfo node;
    HidMatchRule rule;
};

QList<MatchedTemplateNode> findMatchingNodes(const DeviceProfile &profile, const QList<HidNodeInfo> &nodes) {
    QList<MatchedTemplateNode> out;
    for (const HidMatchRule &rule : profile.match) {
        for (const HidNodeInfo &node : nodes) {
            if (node.vendorId != rule.vendorId || !rule.productIds.contains(node.productId)) {
                continue;
            }
            if (!IHidTransport::descriptorHasReportId(node.reportDescriptor, rule.reportId)) {
                continue;
            }
            out.append({node, rule});
        }
    }
    return out;
}

QString formatUdevHint(uint16_t vid, uint16_t pid) {
    return IHidTransport::formatUdevHint(vid, pid);
}

bool isFatalIoErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

} // namespace

HidTemplateProvider::HidTemplateProvider(const ProfileRegistry &registry,
                                         std::shared_ptr<IHidTransport> transport)
    : m_registry(registry), m_transport(std::move(transport)) {}

QList<DiscoveredDevice> HidTemplateProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }
    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    const QList<DeviceProfile> profiles = m_registry.profilesByProtocol(providerType());

    for (const DeviceProfile &profile : profiles) {
        const QList<MatchedTemplateNode> matched = findMatchingNodes(profile, allNodes);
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
        for (const HidMatchRule &rule : profile.match) {
            for (uint16_t pid : rule.productIds) {
                const QString vp = formatVidPidLower(rule.vendorId, pid);
                if (!dev.claimedVidPids.contains(vp)) {
                    dev.claimedVidPids.append(vp);
                }
            }
        }

        bool anyReadable = false;
        for (const MatchedTemplateNode &mn : matched) {
            if (mn.node.readableWritable) {
                anyReadable = true;
                break;
            }
        }
        if (!anyReadable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = formatUdevHint(matched.first().node.vendorId, matched.first().node.productId);
        } else {
            dev.connected = true;
            if (auto r = pollDeviceLocked(profile.id)) {
                dev.batteryPercent = r->batteryPercent;
            }
        }
        result.append(dev);
    }
    return result;
}

std::optional<DeviceReading> HidTemplateProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return pollDeviceLocked(sourceId);
}

std::optional<DeviceReading> HidTemplateProvider::pollDeviceLocked(const QString &sourceId) {
    if (!m_transport) {
        return std::nullopt;
    }
    const auto profileOpt = m_registry.findById(sourceId);
    if (!profileOpt.has_value() || profileOpt->protocol != providerType()) {
        return std::nullopt;
    }
    const DeviceProfile &profile = *profileOpt;

    const QList<MatchedTemplateNode> matched = findMatchingNodes(profile, m_transport->enumerateNodes());
    if (matched.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    const std::vector<uint8_t> req = buildTemplateRequest(profile);
    std::optional<DeviceReading> best;
    bool sawWiredPermissionDenied = false;
    auto consider = [&](const DeviceReading &candidate) {
        if (!best.has_value() || stateRank(candidate.state) > stateRank(best->state)) {
            best = candidate;
        }
    };

    for (const MatchedTemplateNode &mn : matched) {
        const HidNodeInfo &node = mn.node;
        int err = 0;
        auto handle = m_transport->openNode(node.devPath, &err);
        if (!handle) {
            if (mn.rule.wired && (err == EACCES || err == EPERM)) {
                sawWiredPermissionDenied = true;
            }
            continue;
        }

        std::array<uint8_t, 64> rxBuf{};
        int rxLen = 0;
        bool fatalIo = false;
        bool gotResponse = false;

        if (profile.transport == HidTransportMode::Feature) {
            if (!req.empty()) {
                const int sr = handle->sendFeatureReport(req);
                if (sr < 0) {
                    fatalIo = isFatalIoErrno(-sr);
                    DeviceReading r;
                    r.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
                    consider(r);
                    continue;
                }
            }
            rxBuf[0] = req.empty() ? profile.match.first().reportId : req[0];
            rxLen = handle->getFeatureReport(rxBuf);
            if (rxLen < 0) {
                fatalIo = isFatalIoErrno(-rxLen);
                DeviceReading r;
                r.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
                consider(r);
                continue;
            }
            gotResponse = (rxLen > 0);
        } else {
            const int w = handle->writeReport(req);
            if (w < 0) {
                fatalIo = isFatalIoErrno(-w);
                DeviceReading r;
                r.state = fatalIo ? DeviceState::Disconnected : DeviceState::Sleeping;
                consider(r);
                continue;
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            int steps = 0;
            while (steps++ < 16) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) {
                    break;
                }
                const int leftMs = static_cast<int>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
                rxLen = handle->readReport(rxBuf, std::clamp(leftMs, 1, 120));
                if (rxLen < 0) {
                    fatalIo = isFatalIoErrno(-rxLen);
                    break;
                }
                if (rxLen == 0) {
                    break;
                }
                if (matchesResponseBytes(profile, std::span<const uint8_t>(rxBuf.data(), static_cast<size_t>(rxLen)))) {
                    gotResponse = true;
                    break;
                }
            }
        }

        if (fatalIo) {
            DeviceReading disc;
            disc.state = DeviceState::Disconnected;
            consider(disc);
            continue;
        }
        if (!gotResponse) {
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            consider(slp);
            continue;
        }

        const auto span = std::span<const uint8_t>(rxBuf.data(), static_cast<size_t>(std::max(0, rxLen)));
        if (!matchesResponseBytes(profile, span)) {
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            consider(slp);
            continue;
        }

        if (profile.onlineOffset.has_value() && profile.onlineValue.has_value()) {
            const size_t off = static_cast<size_t>(*profile.onlineOffset);
            if (off >= span.size() || span[off] != *profile.onlineValue) {
                DeviceReading slp;
                slp.state = DeviceState::Sleeping;
                consider(slp);
                continue;
            }
        }

        if (profile.batteryOffset < 0 || static_cast<size_t>(profile.batteryOffset) >= span.size()) {
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            consider(slp);
            continue;
        }

        const int pct = std::clamp<int>(span[static_cast<size_t>(profile.batteryOffset)], 0, 100);
        std::optional<int> mv;
        if (profile.voltageBeOffset.has_value()) {
            const size_t off = static_cast<size_t>(*profile.voltageBeOffset);
            if (off + 1 < span.size()) {
                mv = static_cast<int>((uint16_t(span[off]) << 8) | span[off + 1]);
            }
        } else if (profile.voltageLeOffset.has_value()) {
            const size_t off = static_cast<size_t>(*profile.voltageLeOffset);
            if (off + 1 < span.size()) {
                mv = static_cast<int>((uint16_t(span[off + 1]) << 8) | span[off]);
            }
        }

        if (pct == 0 && mv.has_value() && *mv == 0) {
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            consider(slp);
            continue;
        }

        bool charging = false;
        if (profile.chargingOffset.has_value()) {
            const size_t off = static_cast<size_t>(*profile.chargingOffset);
            if (off < span.size()) {
                charging = (span[off] & profile.chargingMask) != 0;
            }
        }

        DeviceReading reading;
        reading.state = (charging || mn.rule.wired) ? DeviceState::Charging : DeviceState::Active;
        reading.batteryPercent = pct;
        reading.voltageMv = mv;
        reading.chargingStateKnown = profile.chargingOffset.has_value() || mn.rule.wired;
        consider(reading);
    }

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
        return disc;
    }
    return best;
}

} // namespace bw
