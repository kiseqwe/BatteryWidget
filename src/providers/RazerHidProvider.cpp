#include "providers/RazerHidProvider.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <thread>
#include <utility>

namespace bw {

namespace razer {

namespace {

bool isFatalErrno(int err) {
    return err == ENODEV || err == EIO || err == EBADF;
}

bool parseSourcePid(const QString &sourceId, uint16_t &pidOut) {
    // Format: "razer:<pid_hex>"
    if (!sourceId.startsWith(QLatin1String("razer:"))) {
        return false;
    }
    bool ok = false;
    const uint p = sourceId.mid(6).toUInt(&ok, 16);
    if (!ok || p > 0xFFFF) {
        return false;
    }
    pidOut = static_cast<uint16_t>(p);
    return true;
}

} // namespace

uint8_t calculateCrc(std::span<const uint8_t, kReportSize> report) {
    uint8_t crc = 0;
    for (size_t i = 2; i < 88; ++i) {
        crc ^= report[i];
    }
    return crc;
}

std::array<uint8_t, kFeatureBufSize> buildFeatureRequest(uint8_t transactionId,
                                                         uint8_t commandClass,
                                                         uint8_t commandId,
                                                         uint8_t dataSize) {
    std::array<uint8_t, kFeatureBufSize> buf{};
    buf[0] = 0x00; // HID report ID 0
    uint8_t *r = buf.data() + 1;
    r[0] = kStatusNewCommand;
    r[1] = transactionId;
    r[2] = 0x00; // remaining_packets hi
    r[3] = 0x00; // remaining_packets lo
    r[4] = 0x00; // protocol_type
    r[5] = dataSize;
    r[6] = commandClass;
    r[7] = commandId;
    r[88] = calculateCrc(std::span<const uint8_t, kReportSize>(r, kReportSize));
    r[89] = 0x00;
    return buf;
}

std::optional<ParsedReply> parseFeatureResponse(std::span<const uint8_t> buf,
                                                uint8_t expectedClass,
                                                uint8_t expectedCmd) {
    const uint8_t *r = nullptr;
    if (buf.size() >= kFeatureBufSize && buf[0] == 0x00) {
        r = buf.data() + 1;
    } else if (buf.size() >= kReportSize) {
        r = buf.data();
    } else {
        return std::nullopt;
    }

    const uint8_t expectedCrc = calculateCrc(std::span<const uint8_t, kReportSize>(r, kReportSize));
    if (r[88] != expectedCrc) {
        return std::nullopt;
    }
    if (r[6] != expectedClass || r[7] != expectedCmd) {
        return std::nullopt;
    }

    ParsedReply out;
    out.status = r[0];
    out.arg0 = r[8];
    out.arg1 = r[9];
    return out;
}

int rawBatteryToPercent(uint8_t raw) {
    return std::clamp<int>(static_cast<int>(std::lround((static_cast<double>(raw) * 100.0) / 255.0)), 0, 100);
}

uint8_t preferredTransactionId(uint16_t pid) {
    switch (pid) {
    // 0x3F family (OpenRazer razer_attr_read_charge_level)
    case 0x0059: // Lancehead Wired
    case 0x005A: // Lancehead Wireless
    case 0x0072: // Mamba Wireless Receiver
    case 0x0073: // Mamba Wireless Wired
    case 0x007C: // DeathAdder V2 Pro Wired
    case 0x007D: // DeathAdder V2 Pro Wireless
        return 0x3F;

    // 0xFF family
    case 0x0044: // Mamba Wired
    case 0x0045: // Mamba Wireless
    case 0x007A: // Viper Ultimate Wired
    case 0x007B: // Viper Ultimate Wireless
    case 0x0083: // Basilisk X HyperSpeed
        return 0xFF;

    // 0x1F family (Viper V2/V3/V4 Pro, DeathAdder V3/V4 Pro, HyperPolling 8K, Basilisk V3 Pro, Orochi V2, Cobra Pro, Naga Pro...)
    default:
        return 0x1F;
    }
}

bool isAaBatteryModel(uint16_t pid) {
    switch (pid) {
    case 0x0062: // Atheris
    case 0x0083: // Basilisk X HyperSpeed
    case 0x0094: // Orochi V2 Receiver
    case 0x0095: // Orochi V2 Bluetooth
    case 0x009C: // DeathAdder V2 X HyperSpeed
    case 0x00B4: // Naga V2 HyperSpeed
    case 0x00B8: // Viper V3 HyperSpeed
    case 0x00B9: // Basilisk V3 X HyperSpeed
        return true;
    default:
        return false;
    }
}

bool isKnownWiredChargingPid(uint16_t pid) {
    switch (pid) {
    case 0x0059: // Lancehead Wired
    case 0x0070: // Lancehead Wireless Wired
    case 0x0073: // Mamba Wireless Wired
    case 0x007A: // Viper Ultimate Wired
    case 0x007C: // DeathAdder V2 Pro Wired
    case 0x0080: // Pro Click Wired
    case 0x0086: // Basilisk Ultimate Wired
    case 0x008F: // Naga Pro Wired
    case 0x009E: // Viper Mini SE Wired
    case 0x00A5: // Viper V2 Pro Wired
    case 0x00AA: // Basilisk V3 Pro Wired
    case 0x00AF: // Cobra Pro Wired
    case 0x00B6: // DeathAdder V3 Pro Wired
    case 0x00C0: // Viper V3 Pro Wired
        return true;
    default:
        return false;
    }
}

// Verified dual-mode (canonicalWirelessPid, wiredChargingPid) pairs for Razer mice.
// Returns {canonicalPid, wiredPid} (wiredPid == 0 if unpaired).
std::pair<uint16_t, uint16_t> pairedRazerPids(uint16_t pid) {
    switch (pid) {
    case 0x005A: case 0x0059: return {0x005A, 0x0059};
    case 0x006F: case 0x0070: return {0x006F, 0x0070};
    case 0x0072: case 0x0073: return {0x0072, 0x0073};
    case 0x007B: case 0x007A: return {0x007B, 0x007A};
    case 0x007D: case 0x007C: return {0x007D, 0x007C};
    case 0x0088: case 0x0086: return {0x0088, 0x0086};
    case 0x0090: case 0x008F: return {0x0090, 0x008F};
    case 0x009F: case 0x009E: return {0x009F, 0x009E};
    case 0x00A6: case 0x00A5: return {0x00A6, 0x00A5};
    case 0x00AB: case 0x00AA: return {0x00AB, 0x00AA};
    case 0x00B0: case 0x00AF: return {0x00B0, 0x00AF};
    case 0x00B7: case 0x00B6: return {0x00B7, 0x00B6};
    case 0x00C1: case 0x00C0: return {0x00C1, 0x00C0};
    default: return {pid, 0};
    }
}

int stateRank(DeviceState s) {
    switch (s) {
    case DeviceState::Charging:     return 3;
    case DeviceState::Active:       return 2;
    case DeviceState::Sleeping:     return 1;
    case DeviceState::Disconnected: return 0;
    }
    return 0;
}

bool isKnownWirelessPid(uint16_t pid) {
    switch (pid) {
    case 0x005A: case 0x0062: case 0x006F: case 0x0072: case 0x0077:
    case 0x007B: case 0x007D: case 0x0083: case 0x0088: case 0x0090:
    case 0x0094: case 0x0095: case 0x009A: case 0x009C: case 0x009F:
    case 0x00A6: case 0x00AB: case 0x00B0: case 0x00B3: case 0x00B4:
    case 0x00B7: case 0x00B8: case 0x00B9: case 0x00C1:
        return true;
    default:
        return isKnownWiredChargingPid(pid);
    }
}

QString knownModelName(uint16_t pid) {
    switch (pid) {
    case 0x007A: case 0x007B: return QStringLiteral("Razer Viper Ultimate");
    case 0x007C: case 0x007D: return QStringLiteral("Razer DeathAdder V2 Pro");
    case 0x0083: return QStringLiteral("Razer Basilisk X HyperSpeed");
    case 0x0086: case 0x0088: return QStringLiteral("Razer Basilisk Ultimate");
    case 0x008F: case 0x0090: return QStringLiteral("Razer Naga Pro");
    case 0x0094: case 0x0095: return QStringLiteral("Razer Orochi V2");
    case 0x009C: return QStringLiteral("Razer DeathAdder V2 X HyperSpeed");
    case 0x009E: case 0x009F: return QStringLiteral("Razer Viper Mini SE");
    case 0x00A5: case 0x00A6: return QStringLiteral("Razer Viper V2 Pro");
    case 0x00AA: case 0x00AB: return QStringLiteral("Razer Basilisk V3 Pro");
    case 0x00AF: case 0x00B0: return QStringLiteral("Razer Cobra Pro");
    case 0x00B3: return QStringLiteral("Razer HyperPolling 8K");
    case 0x00B6: case 0x00B7: return QStringLiteral("Razer DeathAdder V3 Pro");
    case 0x00B8: return QStringLiteral("Razer Viper V3 HyperSpeed");
    case 0x00B9: return QStringLiteral("Razer Basilisk V3 X HyperSpeed");
    case 0x00C0: case 0x00C1: return QStringLiteral("Razer Viper V3 Pro");
    default: return {};
    }
}

IconType guessRazerIcon(uint16_t pid, const QString &name) {
    const QString lower = name.toLower();
    if (lower.contains(QLatin1String("blackshark")) || lower.contains(QLatin1String("barracuda")) ||
        lower.contains(QLatin1String("kraken")) || lower.contains(QLatin1String("nari")) ||
        lower.contains(QLatin1String("kaira")) || lower.contains(QLatin1String("headset"))) {
        return IconType::Headphones;
    }
    if (lower.contains(QLatin1String("blackwidow")) || lower.contains(QLatin1String("huntsman")) ||
        lower.contains(QLatin1String("deathstalker")) || lower.contains(QLatin1String("keyboard"))) {
        return IconType::Keyboard;
    }
    if (isKnownWirelessPid(pid) || lower.contains(QLatin1String("viper")) ||
        lower.contains(QLatin1String("deathadder")) || lower.contains(QLatin1String("basilisk")) ||
        lower.contains(QLatin1String("orochi")) || lower.contains(QLatin1String("naga")) ||
        lower.contains(QLatin1String("cobra")) || lower.contains(QLatin1String("mamba")) ||
        lower.contains(QLatin1String("pro click")) || lower.contains(QLatin1String("mouse")) ||
        lower.contains(QLatin1String("hyperpolling"))) {
        return IconType::Mouse;
    }
    return IconType::Mouse;
}

} // namespace razer

RazerHidProvider::RazerHidProvider(std::shared_ptr<IHidTransport> transport, int replyWaitMs)
    : m_transport(std::move(transport)), m_replyWaitMs(replyWaitMs) {}

QList<DiscoveredDevice> RazerHidProvider::discover() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QList<DiscoveredDevice> result;
    if (!m_transport) {
        return result;
    }

    QHash<uint16_t, QList<HidNodeInfo>> byPid;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (node.vendorId == razer::kVendorId) {
            const auto [canonicalPid, wiredPid] = razer::pairedRazerPids(node.productId);
            Q_UNUSED(wiredPid);
            byPid[canonicalPid].append(node);
        }
    }

    for (auto it = byPid.constBegin(); it != byPid.constEnd(); ++it) {
        const uint16_t pid = it.key();
        const auto [canonicalPid, wiredPid] = razer::pairedRazerPids(pid);
        const QList<HidNodeInfo> &nodes = it.value();
        const QString pidHex = QStringLiteral("%1").arg(canonicalPid, 4, 16, QLatin1Char('0'));

        QStringList claimed;
        claimed.append(formatVidPidLower(razer::kVendorId, canonicalPid));
        if (wiredPid != 0) {
            claimed.append(formatVidPidLower(razer::kVendorId, wiredPid));
        }

        bool anyReadable = false;
        for (const HidNodeInfo &n : nodes) {
            if (n.readableWritable) {
                anyReadable = true;
                break;
            }
        }

        if (!anyReadable) {
            // Only show permission hint for known wireless Razer PIDs to avoid cluttering with wired keyboards/pads
            if (razer::isKnownWirelessPid(canonicalPid)) {
                DiscoveredDevice dev;
                dev.id = QStringLiteral("razer-") + pidHex;
                const QString known = razer::knownModelName(canonicalPid);
                dev.defaultName = known.isEmpty() ? nodes.first().hidName : known;
                if (dev.defaultName.isEmpty()) {
                    dev.defaultName = QStringLiteral("Razer (%1)").arg(pidHex);
                }
                dev.icon = razer::guessRazerIcon(canonicalPid, dev.defaultName);
                dev.provider = providerType();
                dev.sourceId = QStringLiteral("razer:") + pidHex;
                dev.connected = false;
                dev.permissionDenied = true;
                dev.permissionHint = IHidTransport::formatUdevHint(razer::kVendorId, nodes.first().productId);
                dev.claimedVidPids = claimed;
                result.append(dev);
            }
            continue;
        }

        // Probe readable nodes to check if this Razer device actually responds to battery queries
        std::optional<DeviceReading> bestReading;
        bool anySupported = false;
        for (const HidNodeInfo &n : nodes) {
            if (!n.readableWritable) {
                continue;
            }
            bool supported = false;
            bool fatalIo = false;
            auto r = queryNode(n, n.productId, supported, fatalIo);
            if (supported) {
                anySupported = true;
                if (r.has_value() &&
                    (!bestReading.has_value() || razer::stateRank(r->state) > razer::stateRank(bestReading->state))) {
                    bestReading = r;
                }
            }
        }

        if (!anySupported && !razer::isKnownWirelessPid(canonicalPid)) {
            continue; // Wired Razer mouse/keyboard without battery support
        }

        DiscoveredDevice dev;
        dev.id = QStringLiteral("razer-") + pidHex;
        const QString known = razer::knownModelName(canonicalPid);
        dev.defaultName = known.isEmpty() ? nodes.first().hidName : known;
        if (dev.defaultName.isEmpty()) {
            dev.defaultName = QStringLiteral("Razer (%1)").arg(pidHex);
        }
        dev.icon = razer::guessRazerIcon(canonicalPid, dev.defaultName);
        dev.provider = providerType();
        dev.sourceId = QStringLiteral("razer:") + pidHex;
        dev.connected = true;
        dev.claimedVidPids = claimed;
        if (bestReading.has_value()) {
            dev.batteryPercent = bestReading->batteryPercent;
        }
        result.append(dev);
    }

    return result;
}

std::optional<DeviceReading> RazerHidProvider::pollDevice(const QString &sourceId, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_transport) {
        return std::nullopt;
    }

    uint16_t pid = 0;
    if (!razer::parseSourcePid(sourceId, pid)) {
        return std::nullopt;
    }

    const auto [canonicalPid, wiredPid] = razer::pairedRazerPids(pid);
    QList<HidNodeInfo> matching;
    bool hasWiredNode = false;
    for (const HidNodeInfo &node : m_transport->enumerateNodes()) {
        if (node.vendorId == razer::kVendorId &&
            (node.productId == canonicalPid || (wiredPid != 0 && node.productId == wiredPid))) {
            matching.append(node);
            if (razer::isKnownWiredChargingPid(node.productId)) {
                hasWiredNode = true;
            }
        }
    }
    if (matching.isEmpty()) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    std::optional<DeviceReading> best;
    int readableQueried = 0;
    int fatalIoCount = 0;
    for (const HidNodeInfo &n : matching) {
        if (!n.readableWritable) {
            continue;
        }
        ++readableQueried;
        bool supported = false;
        bool fatalIo = false;
        if (auto r = queryNode(n, n.productId, supported, fatalIo)) {
            if (!best.has_value() || razer::stateRank(r->state) > razer::stateRank(best->state)) {
                best = r;
            }
            continue;
        }
        if (fatalIo) {
            ++fatalIoCount;
            continue;
        }
    }

    if (best.has_value()) {
        if (hasWiredNode && best->state == DeviceState::Sleeping) {
            best->state = DeviceState::Charging;
        }
        return best;
    }

    if (readableQueried > 0 && fatalIoCount == readableQueried) {
        DeviceReading disc;
        disc.state = DeviceState::Disconnected;
        return disc;
    }

    DeviceReading slp;
    slp.state = (hasWiredNode || razer::isKnownWiredChargingPid(pid))
                    ? DeviceState::Charging
                    : DeviceState::Sleeping;
    return slp;
}

std::optional<DeviceReading> RazerHidProvider::queryNode(const HidNodeInfo &node,
                                                         uint16_t pid,
                                                         bool &supportedOut,
                                                         bool &fatalIoOut) {
    supportedOut = false;
    fatalIoOut = false;

    auto handle = m_transport->openNode(node.devPath);
    if (!handle) {
        return std::nullopt;
    }

    auto transact = [&](uint8_t txId, uint8_t cmdClass, uint8_t cmdId) -> std::optional<razer::ParsedReply> {
        const auto req = razer::buildFeatureRequest(txId, cmdClass, cmdId, 0x02);
        const int sr = handle->sendFeatureReport(req);
        if (sr < 0) {
            fatalIoOut = razer::isFatalErrno(-sr);
            return std::nullopt;
        }
        if (m_replyWaitMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_replyWaitMs));
        }
        std::array<uint8_t, razer::kFeatureBufSize> resp{};
        resp[0] = 0x00;
        const int gr = handle->getFeatureReport(resp);
        if (gr < 0) {
            fatalIoOut = razer::isFatalErrno(-gr);
            return std::nullopt;
        }
        return razer::parseFeatureResponse(
            std::span<const uint8_t>(resp.data(), static_cast<size_t>(gr)), cmdClass, cmdId);
    };

    // Try cached transaction ID first, then preferred, then fallback candidates
    QList<uint8_t> txCandidates;
    if (m_workingTxId.contains(pid)) {
        txCandidates.append(m_workingTxId[pid]);
    } else {
        const uint8_t pref = razer::preferredTransactionId(pid);
        txCandidates.append(pref);
        for (uint8_t alt : {uint8_t{0x1F}, uint8_t{0x3F}, uint8_t{0xFF}}) {
            if (!txCandidates.contains(alt)) {
                txCandidates.append(alt);
            }
        }
    }

    for (uint8_t txId : txCandidates) {
        auto battReply = transact(txId, razer::kCmdClassPower, razer::kCmdGetBatteryLevel);
        if (fatalIoOut) {
            return std::nullopt;
        }
        if (!battReply.has_value()) {
            continue;
        }
        if (battReply->status == razer::kStatusNotSupported) {
            continue;
        }
        if (battReply->status == razer::kStatusTimeout) {
            supportedOut = true;
            m_workingTxId[pid] = txId;
            DeviceReading slp;
            slp.state = DeviceState::Sleeping;
            return slp;
        }
        if (battReply->status != razer::kStatusSuccess) {
            continue;
        }

        supportedOut = true;
        m_workingTxId[pid] = txId;

        bool charging = razer::isKnownWiredChargingPid(pid);
        if (!razer::isAaBatteryModel(pid)) {
            if (auto chgReply = transact(txId, razer::kCmdClassPower, razer::kCmdGetChargingStatus)) {
                if (chgReply->status == razer::kStatusSuccess) {
                    charging = (chgReply->arg1 != 0);
                }
            }
        }

        DeviceReading r;
        r.state = charging ? DeviceState::Charging : DeviceState::Active;
        r.batteryPercent = razer::rawBatteryToPercent(battReply->arg1);
        return r;
    }

    return std::nullopt;
}

} // namespace bw
