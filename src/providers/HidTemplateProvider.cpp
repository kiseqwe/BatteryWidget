#include "providers/HidTemplateProvider.h"

#include "providers/CompxProtocol.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <vector>

namespace bw {

namespace {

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

QList<HidNodeInfo> findMatchingNodes(const DeviceProfile &profile, const QList<HidNodeInfo> &nodes) {
    QList<HidNodeInfo> out;
    for (const HidMatchRule &rule : profile.match) {
        for (const HidNodeInfo &node : nodes) {
            if (node.vendorId != rule.vendorId || !rule.productIds.contains(node.productId)) {
                continue;
            }
            if (!IHidTransport::descriptorHasReportId(node.reportDescriptor, rule.reportId)) {
                continue;
            }
            out.append(node);
        }
    }
    return out;
}

QString formatUdevHint(uint16_t vid, uint16_t pid) {
    return QStringLiteral("SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"%1\", ATTRS{idProduct}==\"%2\", MODE=\"0666\"")
        .arg(vid, 4, 16, QLatin1Char('0'))
        .arg(pid, 4, 16, QLatin1Char('0'));
}

} // namespace

HidTemplateProvider::HidTemplateProvider(const ProfileRegistry &registry,
                                         std::shared_ptr<IHidTransport> transport)
    : m_registry(registry), m_transport(std::move(transport)) {}

QList<DiscoveredDevice> HidTemplateProvider::discover() {
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }
    const QList<HidNodeInfo> allNodes = m_transport->enumerateNodes();
    const QList<DeviceProfile> profiles = m_registry.profilesByProtocol(providerType());

    for (const DeviceProfile &profile : profiles) {
        const QList<HidNodeInfo> matched = findMatchingNodes(profile, allNodes);
        if (matched.isEmpty()) {
            continue;
        }
        DiscoveredDevice dev;
        dev.id = profile.id;
        dev.defaultName = profile.name;
        dev.icon = profile.icon;
        dev.provider = providerType();
        dev.sourceId = profile.id;

        bool anyReadable = false;
        for (const HidNodeInfo &n : matched) {
            if (n.readableWritable) {
                anyReadable = true;
                break;
            }
        }
        if (!anyReadable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = formatUdevHint(matched.first().vendorId, matched.first().productId);
        } else {
            dev.connected = true;
            if (auto r = pollDevice(profile.id, false)) {
                dev.batteryPercent = r->batteryPercent;
            }
        }
        result.append(dev);
    }
    return result;
}

std::optional<DeviceReading> HidTemplateProvider::pollDevice(const QString &sourceId, bool) {
    if (!m_transport) {
        return std::nullopt;
    }
    const auto profileOpt = m_registry.findById(sourceId);
    if (!profileOpt.has_value() || profileOpt->protocol != providerType()) {
        return std::nullopt;
    }
    const DeviceProfile &profile = *profileOpt;

    const QList<HidNodeInfo> matched = findMatchingNodes(profile, m_transport->enumerateNodes());
    if (matched.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    const std::vector<uint8_t> req = buildTemplateRequest(profile);

    for (const HidNodeInfo &node : matched) {
        int err = 0;
        auto handle = m_transport->openNode(node.devPath, &err);
        if (!handle) {
            continue;
        }

        std::array<uint8_t, 64> rxBuf{};
        int rxLen = 0;

        if (profile.transport == HidTransportMode::Feature) {
            if (!req.empty()) {
                const int sr = handle->sendFeatureReport(req);
                if (sr < 0) {
                    if (-sr == ENODEV || -sr == EIO) {
                        DeviceReading disc;
                        disc.state = DeviceState::Disconnected;
                        return disc;
                    }
                    continue;
                }
            }
            rxBuf[0] = req.empty() ? profile.match.first().reportId : req[0];
            rxLen = handle->getFeatureReport(rxBuf);
            if (rxLen < 0) {
                if (-rxLen == ENODEV || -rxLen == EIO) {
                    DeviceReading disc;
                    disc.state = DeviceState::Disconnected;
                    return disc;
                }
                DeviceReading slp;
                slp.state = DeviceState::Sleeping;
                return slp;
            }
        } else {
            const int w = handle->writeReport(req);
            if (w < 0) {
                if (-w == ENODEV || -w == EIO) {
                    DeviceReading disc;
                    disc.state = DeviceState::Disconnected;
                    return disc;
                }
                continue;
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            bool gotMatch = false;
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
                    if (-rxLen == ENODEV || -rxLen == EIO) {
                        DeviceReading disc;
                        disc.state = DeviceState::Disconnected;
                        return disc;
                    }
                    break;
                }
                if (rxLen == 0) {
                    break; // timeout -> Sleeping
                }
                if (matchesResponseBytes(profile, std::span<const uint8_t>(rxBuf.data(), static_cast<size_t>(rxLen)))) {
                    gotMatch = true;
                    break;
                }
            }
            if (!gotMatch) {
                DeviceReading slp;
                slp.state = DeviceState::Sleeping;
                return slp;
            }
        }

        const auto span = std::span<const uint8_t>(rxBuf.data(), static_cast<size_t>(std::max(0, rxLen)));
        if (!matchesResponseBytes(profile, span)) {
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            return slp;
        }

        if (profile.onlineOffset.has_value() && profile.onlineValue.has_value()) {
            const size_t off = static_cast<size_t>(*profile.onlineOffset);
            if (off >= span.size() || span[off] != *profile.onlineValue) {
                DeviceReading slp;
                slp.state = DeviceState::Sleeping;
                return slp;
            }
        }

        if (profile.batteryOffset < 0 || static_cast<size_t>(profile.batteryOffset) >= span.size()) {
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            return slp;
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

        // Guard against bogus 0% / 0 mV packet
        if (pct == 0 && mv.has_value() && *mv == 0) {
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            return slp;
        }

        bool charging = false;
        if (profile.chargingOffset.has_value()) {
            const size_t off = static_cast<size_t>(*profile.chargingOffset);
            if (off < span.size()) {
                charging = (span[off] & profile.chargingMask) != 0;
            }
        }

        DeviceReading reading;
        reading.state = charging ? DeviceState::Charging : DeviceState::Active;
        reading.batteryPercent = pct;
        reading.voltageMv = mv;
        return reading;
    }

    DeviceReading disc;
    disc.state = DeviceState::Disconnected;
    return disc;
}

} // namespace bw
