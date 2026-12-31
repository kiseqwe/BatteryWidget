#include "providers/HyperXHidProvider.h"

#include <QHash>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <thread>

namespace bw {

namespace hyperx {

namespace {

bool isFatalErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

bool parseSourceId(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut) {
    // Format: "hyperx:03f0:0696"
    const QStringList parts = sourceId.split(QLatin1Char(':'));
    if (parts.size() != 3 || parts[0] != QLatin1String("hyperx")) {
        return false;
    }
    bool okV = false;
    bool okP = false;
    const uint v = parts[1].toUInt(&okV, 16);
    const uint p = parts[2].toUInt(&okP, 16);
    if (!okV || !okP || v > 0xFFFF || p > 0xFFFF) {
        return false;
    }
    vidOut = static_cast<uint16_t>(v);
    pidOut = static_cast<uint16_t>(p);
    return true;
}

int scoreNode(const HidNodeInfo &node, const ModelSpec &spec) {
    int score = 0;
    if (node.readableWritable) score += 100;
    if (spec.usagePage != 0 && IHidTransport::descriptorHasUsagePage(node.reportDescriptor, spec.usagePage)) {
        score += 50;
    }
    if (spec.reportId != 0 && IHidTransport::descriptorHasReportId(node.reportDescriptor, spec.reportId)) {
        score += 30;
    }
    return score;
}

} // namespace

ModelSpec identifyModel(uint16_t vid, uint16_t pid) {
    if (vid == kVendorHp) {
        switch (pid) {
        case 0x0696:
        case 0x018B:
            return {HeadsetModel::Cloud2WirelessHp, "HyperX Cloud II Wireless", 0xFF90, 0x06};
        case 0x02CC:
            return {HeadsetModel::Cloud3SWireless, "HyperX Cloud III S Wireless", 0x01C0, 0x0C};
        case 0x098D:
            return {HeadsetModel::CloudAlphaWireless, "HyperX Cloud Alpha Wireless", 0xFF90, 0x21};
        case 0x08BE:
            return {HeadsetModel::CloudAlpha2Wireless, "HyperX Cloud Alpha 2 Wireless", 0xFF13, 0x00};
        default:
            break;
        }
    } else if (vid == kVendorKingston) {
        switch (pid) {
        case 0x1718:
            return {HeadsetModel::Cloud2WirelessKingston, "HyperX Cloud II Wireless", 0x0000, 0x06};
        case 0x16C4:
        case 0x1723:
            return {HeadsetModel::CloudFlightWireless, "HyperX Cloud Flight Wireless", 0x0000, 0x21};
        default:
            break;
        }
    }
    return {};
}

int cloudFlightVoltageToPercent(uint16_t mv) {
    if (mv <= 3648) {
        return std::clamp<int>(static_cast<int>(std::lround(0.00125 * mv)), 0, 100);
    }
    if (mv > 3975) {
        return 100;
    }
    const double v = static_cast<double>(mv);
    const double pct = 0.00000002547505 * std::pow(v, 4.0) -
                       0.0003900299 * std::pow(v, 3.0) +
                       2.238321 * std::pow(v, 2.0) -
                       5706.256 * v + 5452299.0;
    return std::clamp<int>(static_cast<int>(std::lround(pct)), 0, 100);
}

std::optional<DeviceReading> parseCloud2HpBattery(std::span<const uint8_t> levelResp,
                                                  std::span<const uint8_t> chargeResp) {
    if (levelResp.size() < 8 ||
        levelResp[0] != 0x06 || levelResp[1] != 0xFF || levelResp[2] != 0xBB || levelResp[3] != 0x02) {
        return std::nullopt;
    }
    const int pct = levelResp[7];
    if (pct > 100) {
        return std::nullopt;
    }
    const int mv = (static_cast<int>(levelResp[5]) << 8) | static_cast<int>(levelResp[6]);
    bool charging = false;
    if (chargeResp.size() >= 5 &&
        chargeResp[0] == 0x06 && chargeResp[1] == 0xFF && chargeResp[2] == 0xBB && chargeResp[3] == 0x03) {
        charging = (chargeResp[4] == 0x01);
    }
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    if (mv >= 2000 && mv <= 5000) {
        r.voltageMv = mv;
    }
    return r;
}

std::optional<DeviceReading> parseCloud2KingstonBattery(std::span<const uint8_t> levelResp,
                                                        std::span<const uint8_t> chargeResp) {
    if (levelResp.size() < 8) {
        return std::nullopt;
    }
    const int pct = levelResp[7];
    if (pct > 100) {
        return std::nullopt;
    }
    bool charging = (chargeResp.size() >= 5 && chargeResp[4] == 0x01);
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    return r;
}

std::optional<DeviceReading> parseCloud3SBattery(std::span<const uint8_t> battResp,
                                                 std::span<const uint8_t> chargeResp) {
    if (battResp.size() < 9 ||
        battResp[0] != 0x0C || battResp[1] != 0x02 || battResp[2] != 0x03 || battResp[5] != 0x06) {
        return std::nullopt;
    }
    const int pct = battResp[6];
    if (pct > 100) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }
    const int mv = (static_cast<int>(battResp[7]) << 8) | static_cast<int>(battResp[8]);
    bool charging = (chargeResp.size() >= 7 &&
                     chargeResp[0] == 0x0C && chargeResp[5] == 0x48 && chargeResp[6] == 0x01);
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    if (mv >= 2000 && mv <= 5000) {
        r.voltageMv = mv;
    }
    return r;
}

std::optional<DeviceReading> parseCloudAlpha2Battery(std::span<const uint8_t> battResp) {
    if (battResp.size() < 8 || battResp[0] != 0x51 || battResp[1] != 0x02) {
        return std::nullopt;
    }
    const int pct = battResp[2];
    if (pct > 100) {
        return std::nullopt;
    }
    const bool charging = (battResp[3] == 0x01);
    const int mv = static_cast<int>(battResp[6]) | (static_cast<int>(battResp[7]) << 8);
    DeviceReading r;
    r.state = charging ? DeviceState::Charging : DeviceState::Active;
    r.batteryPercent = pct;
    if (mv >= 2000 && mv <= 5000) {
        r.voltageMv = mv;
    }
    return r;
}

std::optional<DeviceReading> parseCloudFlightBattery(std::span<const uint8_t> resp) {
    if (resp.size() != 15 && resp.size() != 20) {
        return std::nullopt;
    }
    const uint16_t mv = static_cast<uint16_t>((static_cast<uint16_t>(resp[3]) << 8) | resp[4]);
    if (mv == 0) {
        DeviceReading slp;
        slp.state = DeviceState::Sleeping;
        return slp;
    }
    DeviceReading r;
    if (mv > 0x100B) { // 4107 mV charging threshold from HeadsetControl
        r.state = DeviceState::Charging;
        return r;
    }
    r.state = DeviceState::Active;
    r.voltageMv = static_cast<int>(mv);
    r.batteryPercent = cloudFlightVoltageToPercent(mv);
    return r;
}

} // namespace hyperx

HyperXHidProvider::HyperXHidProvider(std::shared_ptr<IHidTransport> transport, int writeDelayMs)
    : m_transport(std::move(transport)), m_writeDelayMs(writeDelayMs) {}

QList<DiscoveredDevice> HyperXHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    QHash<uint32_t, QList<HidNodeInfo>> byVidPid;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        const auto spec = hyperx::identifyModel(node.vendorId, node.productId);
        if (spec.model != hyperx::HeadsetModel::Unknown) {
            const uint32_t key = (static_cast<uint32_t>(node.vendorId) << 16) | node.productId;
            byVidPid[key].append(node);
        }
    }

    for (auto it = byVidPid.constBegin(); it != byVidPid.constEnd(); ++it) {
        const uint16_t vid = static_cast<uint16_t>(it.key() >> 16);
        const uint16_t pid = static_cast<uint16_t>(it.key() & 0xFFFF);
        const auto spec = hyperx::identifyModel(vid, pid);
        QList<HidNodeInfo> nodes = it.value();
        std::sort(nodes.begin(), nodes.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
            return hyperx::scoreNode(a, spec) > hyperx::scoreNode(b, spec);
        });

        const QString vidHex = QStringLiteral("%1").arg(vid, 4, 16, QLatin1Char('0'));
        const QString pidHex = QStringLiteral("%1").arg(pid, 4, 16, QLatin1Char('0'));

        DiscoveredDevice dev;
        dev.id = QStringLiteral("hyperx-%1-%2").arg(vidHex, pidHex);
        dev.defaultName = QString::fromUtf8(spec.name);
        dev.icon = IconType::Headphones;
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("hyperx:%1:%2").arg(vidHex, pidHex);
        dev.claimedVidPids = {formatVidPidLower(vid, pid)};

        if (!nodes.first().readableWritable) {
            dev.connected = false;
            dev.permissionDenied = true;
            dev.permissionHint = IHidTransport::formatUdevHint(vid, pid);
        } else {
            dev.connected = true;
            if (auto r = pollModel(spec, nodes.first())) {
                dev.batteryPercent = r->batteryPercent;
            }
        }
        result.append(dev);
    }

    return result;
}

std::optional<DeviceReading> HyperXHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t vid = 0;
    uint16_t pid = 0;
    if (!hyperx::parseSourceId(sourceId, vid, pid)) {
        return std::nullopt;
    }
    const auto spec = hyperx::identifyModel(vid, pid);
    if (spec.model == hyperx::HeadsetModel::Unknown) {
        return std::nullopt;
    }

    QList<HidNodeInfo> nodes;
    for (const HidNodeInfo &n : m_transport->enumerateNodes()) {
        if (n.vendorId == vid && n.productId == pid) {
            nodes.append(n);
        }
    }
    if (nodes.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    std::sort(nodes.begin(), nodes.end(), [&](const HidNodeInfo &a, const HidNodeInfo &b) {
        return hyperx::scoreNode(a, spec) > hyperx::scoreNode(b, spec);
    });
    for (const HidNodeInfo &n : nodes) {
        if (!n.readableWritable) {
            continue;
        }
        if (auto r = pollModel(spec, n)) {
            return r;
        }
    }

    DeviceReading slp;
    slp.state = DeviceState::Sleeping;
    return slp;
}

std::optional<DeviceReading> HyperXHidProvider::pollModel(const hyperx::ModelSpec &spec,
                                                          const HidNodeInfo &node) {
    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    auto writeAndRead = [&](std::span<const uint8_t> req, std::span<uint8_t> resp,
                            int timeoutMs, bool &fatalIo) -> int {
        fatalIo = false;
        const int w = handle->writeReport(req);
        if (w < 0) {
            fatalIo = hyperx::isFatalErrno(-w);
            return -1;
        }
        if (m_writeDelayMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_writeDelayMs));
        }
        const int r = handle->readReport(resp, timeoutMs);
        if (r < 0) {
            fatalIo = hyperx::isFatalErrno(-r);
            return -1;
        }
        return r;
    };

    bool fatalIo = false;

    switch (spec.model) {
    case hyperx::HeadsetModel::Cloud2WirelessHp: {
        std::array<uint8_t, 52> reqLvl{};
        reqLvl[0] = 0x06; reqLvl[1] = 0xFF; reqLvl[2] = 0xBB; reqLvl[3] = 0x02;
        std::array<uint8_t, 20> respLvl{};
        const int n1 = writeAndRead(reqLvl, respLvl, 700, fatalIo);
        if (fatalIo) { DeviceReading d; d.state = DeviceState::Disconnected; return d; }
        if (n1 < 8) { DeviceReading s; s.state = DeviceState::Sleeping; return s; }

        std::array<uint8_t, 52> reqChg{};
        reqChg[0] = 0x06; reqChg[1] = 0xFF; reqChg[2] = 0xBB; reqChg[3] = 0x03;
        std::array<uint8_t, 20> respChg{};
        const int n2 = writeAndRead(reqChg, respChg, 700, fatalIo);
        return hyperx::parseCloud2HpBattery(
            std::span<const uint8_t>(respLvl.data(), static_cast<size_t>(n1)),
            n2 > 0 ? std::span<const uint8_t>(respChg.data(), static_cast<size_t>(n2)) : std::span<const uint8_t>{});
    }

    case hyperx::HeadsetModel::Cloud2WirelessKingston: {
        auto makeReq = [](uint8_t cmd) {
            std::array<uint8_t, 62> req{};
            req[0] = 0x06; req[2] = 0x02; req[4] = 0x9A;
            req[7] = 0x68; req[8] = 0x4A; req[9] = 0x8E; req[10] = 0x0A;
            req[14] = 0xBB; req[15] = cmd;
            return req;
        };
        std::array<uint8_t, 64> respLvl{};
        const int n1 = writeAndRead(makeReq(0x02), respLvl, 700, fatalIo);
        if (fatalIo) { DeviceReading d; d.state = DeviceState::Disconnected; return d; }
        if (n1 < 8) { DeviceReading s; s.state = DeviceState::Sleeping; return s; }

        std::array<uint8_t, 64> respChg{};
        const int n2 = writeAndRead(makeReq(0x03), respChg, 700, fatalIo);
        return hyperx::parseCloud2KingstonBattery(
            std::span<const uint8_t>(respLvl.data(), static_cast<size_t>(n1)),
            n2 > 0 ? std::span<const uint8_t>(respChg.data(), static_cast<size_t>(n2)) : std::span<const uint8_t>{});
    }

    case hyperx::HeadsetModel::Cloud3SWireless: {
        auto queryOp = [&](uint8_t opcode, std::array<uint8_t, 64> &out) -> int {
            std::array<uint8_t, 64> req{};
            req[0] = 0x0C; req[1] = 0x02; req[2] = 0x03; req[3] = 0x01; req[5] = opcode;
            return writeAndRead(req, out, 700, fatalIo);
        };
        std::array<uint8_t, 64> linkResp{};
        const int nLink = queryOp(0x02, linkResp);
        if (fatalIo) { DeviceReading d; d.state = DeviceState::Disconnected; return d; }
        if (nLink < 7 || linkResp[6] != 0x02) { DeviceReading s; s.state = DeviceState::Sleeping; return s; }

        std::array<uint8_t, 64> battResp{};
        const int nBatt = queryOp(0x06, battResp);
        if (nBatt < 9) { DeviceReading s; s.state = DeviceState::Sleeping; return s; }

        std::array<uint8_t, 64> chgResp{};
        const int nChg = queryOp(0x48, chgResp);
        return hyperx::parseCloud3SBattery(
            std::span<const uint8_t>(battResp.data(), static_cast<size_t>(nBatt)),
            nChg > 0 ? std::span<const uint8_t>(chgResp.data(), static_cast<size_t>(nChg)) : std::span<const uint8_t>{});
    }

    case hyperx::HeadsetModel::CloudAlphaWireless: {
        auto querySub = [&](uint8_t sub, std::array<uint8_t, 31> &out) -> int {
            std::array<uint8_t, 31> req{};
            req[0] = 0x21; req[1] = 0xBB; req[2] = sub;
            return writeAndRead(req, out, 900, fatalIo);
        };
        std::array<uint8_t, 31> connResp{};
        const int nConn = querySub(0x03, connResp);
        if (fatalIo) { DeviceReading d; d.state = DeviceState::Disconnected; return d; }
        if (nConn < 4 || connResp[3] == 0x01) { DeviceReading s; s.state = DeviceState::Sleeping; return s; }

        std::array<uint8_t, 31> chgResp{};
        const int nChg = querySub(0x0C, chgResp);
        if (nChg >= 4 && chgResp[3] == 0x01) {
            DeviceReading r;
            r.state = DeviceState::Charging;
            return r;
        }

        std::array<uint8_t, 31> battResp{};
        const int nBatt = querySub(0x0B, battResp);
        if (nBatt >= 4 && battResp[3] <= 100) {
            DeviceReading r;
            r.state = DeviceState::Active;
            r.batteryPercent = battResp[3];
            return r;
        }
        DeviceReading s;
        s.state = DeviceState::Sleeping;
        return s;
    }

    case hyperx::HeadsetModel::CloudAlpha2Wireless: {
        auto queryCmd = [&](uint8_t cmd, uint8_t sub, uint8_t expectedReply, std::array<uint8_t, 64> &out) -> int {
            std::array<uint8_t, 64> req{};
            req[0] = cmd; req[1] = sub;
            const int w = handle->writeReport(req);
            if (w < 0) {
                fatalIo = hyperx::isFatalErrno(-w);
                return -1;
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
            for (int step = 0; step < 16; ++step) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) break;
                const int left = static_cast<int>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
                const int n = handle->readReport(out, std::clamp(left, 1, 150));
                if (n < 0) {
                    fatalIo = hyperx::isFatalErrno(-n);
                    return -1;
                }
                if (n == 0) break;
                if (n >= 3 && out[0] == expectedReply && out[1] == sub) {
                    return n;
                }
            }
            return 0;
        };
        std::array<uint8_t, 64> connResp{};
        const int nConn = queryCmd(0x52, 0x01, 0x53, connResp);
        if (fatalIo) { DeviceReading d; d.state = DeviceState::Disconnected; return d; }
        if (nConn < 3 || connResp[2] == 0x00) { DeviceReading s; s.state = DeviceState::Sleeping; return s; }

        std::array<uint8_t, 64> battResp{};
        const int nBatt = queryCmd(0x50, 0x02, 0x51, battResp);
        if (nBatt >= 8) {
            return hyperx::parseCloudAlpha2Battery(std::span<const uint8_t>(battResp.data(), static_cast<size_t>(nBatt)));
        }
        DeviceReading s;
        s.state = DeviceState::Sleeping;
        return s;
    }

    case hyperx::HeadsetModel::CloudFlightWireless: {
        std::array<uint8_t, 20> req{};
        req[0] = 0x21; req[1] = 0xFF; req[2] = 0x05;
        std::array<uint8_t, 20> resp{};
        const int n = writeAndRead(req, resp, 900, fatalIo);
        if (fatalIo) { DeviceReading d; d.state = DeviceState::Disconnected; return d; }
        if (n > 0) {
            return hyperx::parseCloudFlightBattery(std::span<const uint8_t>(resp.data(), static_cast<size_t>(n)));
        }
        DeviceReading s;
        s.state = DeviceState::Sleeping;
        return s;
    }

    case hyperx::HeadsetModel::Unknown:
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace bw
