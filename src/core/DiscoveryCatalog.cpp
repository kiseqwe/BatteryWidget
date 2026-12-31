#include "core/DiscoveryCatalog.h"

#include <QHash>
#include <QRegularExpression>

namespace bw {

namespace {

bool isGenericDeviceToken(const QString &tok) {
    static const QSet<QString> kGeneric{
        QStringLiteral("mouse"),      QStringLiteral("keyboard"),   QStringLiteral("headset"),
        QStringLiteral("headphones"), QStringLiteral("gamepad"),    QStringLiteral("controller"),
        QStringLiteral("earbuds"),    QStringLiteral("bluetooth"),  QStringLiteral("wireless"),
        QStringLiteral("gaming"),     QStringLiteral("audio"),      QStringLiteral("usb"),
        QStringLiteral("device"),     QStringLiteral("receiver"),   QStringLiteral("dongle"),
        QStringLiteral("hid"),        QStringLiteral("ble"),
    };
    return kGeneric.contains(tok);
}

QSet<QString> extractDistinctiveTokens(const QString &name) {
    QSet<QString> tokens;
    QString current;
    auto flush = [&]() {
        if (current.size() >= 2 && !isGenericDeviceToken(current)) {
            tokens.insert(current);
        }
        current.clear();
    };
    for (QChar c : name.toLower()) {
        if (c.isLetterOrNumber()) {
            current.append(c);
        } else {
            flush();
        }
    }
    flush();
    return tokens;
}

bool isHex4(const QString &s) {
    if (s.size() != 4) {
        return false;
    }
    for (QChar c : s) {
        if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
              (c >= QLatin1Char('a') && c <= QLatin1Char('f')) ||
              (c >= QLatin1Char('A') && c <= QLatin1Char('F')))) {
            return false;
        }
    }
    return true;
}

} // namespace

QString DiscoveryCatalog::extractVidPidFromSourceId(const QString &provider, const QString &sourceId) {
    const QString clean = sourceId.trimmed().toLower();
    if (clean.isEmpty()) {
        return {};
    }

    const QStringList parts = clean.split(QLatin1Char(':'));
    // Direct "vvvv:pppp" (e.g. usb_wired)
    if (parts.size() == 2 && isHex4(parts[0]) && isHex4(parts[1])) {
        return parts[0] + QLatin1Char(':') + parts[1];
    }
    // "<prefix>:vvvv:pppp" (compx-auto, hyperx, steelseries, corsair, asusrog, gloriousegg, sony, aurora, keychron, rongyuan, mchose)
    if (parts.size() >= 3 && isHex4(parts[1]) && isHex4(parts[2])) {
        return parts[1] + QLatin1Char(':') + parts[2];
    }
    // "razer:pppp"
    if ((provider == QLatin1String("razer_hid") || parts[0] == QLatin1String("razer")) &&
        parts.size() == 2 && isHex4(parts[1])) {
        return QStringLiteral("1532:") + parts[1];
    }
    // "g435:pppp" or "hidpp:pppp:ii"
    if ((provider == QLatin1String("logitech_hidpp") ||
         parts[0] == QLatin1String("g435") ||
         parts[0] == QLatin1String("hidpp")) &&
        parts.size() >= 2 && isHex4(parts[1])) {
        return QStringLiteral("046d:") + parts[1];
    }
    return {};
}

QString DiscoveryCatalog::normalizeDeviceName(const QString &name) {
    QString out;
    out.reserve(name.size());
    for (QChar c : name.toLower()) {
        if (c.isLetterOrNumber()) {
            out.append(c);
        }
    }
    return out;
}

QList<AvailableDeviceEntry> DiscoveryCatalog::build(
    const QList<DeviceConfig> &tracked,
    const QList<DiscoveredDevice> &discovered,
    const QList<SystemHardwareDevice> &hardware,
    bool showAll,
    const QSet<QString> &extraClaimedWirelessVidPids) {
    QSet<QString> trackedIds;
    QSet<QString> trackedSources;
    QSet<QString> claimedWirelessVidPids;
    QList<QSet<QString>> wirelessTokenSets;
    QSet<QString> wirelessNormalizedNames;

    for (const QString &vp : extraClaimedWirelessVidPids) {
        const QString lower = vp.trimmed().toLower();
        if (!lower.isEmpty()) {
            claimedWirelessVidPids.insert(lower);
        }
    }

    for (const DeviceConfig &dc : tracked) {
        trackedIds.insert(dc.id);
        trackedSources.insert(dc.provider + QLatin1Char('|') + dc.sourceId.toLower());
        if (!isWiredOnlyProvider(dc.provider)) {
            const QString vp = extractVidPidFromSourceId(dc.provider, dc.sourceId);
            if (!vp.isEmpty()) {
                claimedWirelessVidPids.insert(vp);
            }
            const QSet<QString> toks = extractDistinctiveTokens(dc.displayName);
            if (!toks.isEmpty()) {
                wirelessTokenSets.append(toks);
                wirelessNormalizedNames.insert(normalizeDeviceName(dc.displayName));
            }
        }
    }

    QList<AvailableDeviceEntry> items;
    QSet<QString> emittedWirelessKeys;
    QHash<QString, DiscoveredDevice> wiredDiscoveredByVidPid;
    QStringList wiredDiscoveredOrder;

    // 1. Emit all wireless / battery-capable discovered entries first, recording claimed VID:PIDs
    for (const DiscoveredDevice &d : discovered) {
        if (d.isWiredOnly || isWiredOnlyProvider(d.provider)) {
            const QString vp = d.sourceId.trimmed().toLower();
            if (!vp.isEmpty() && !wiredDiscoveredByVidPid.contains(vp)) {
                wiredDiscoveredByVidPid.insert(vp, d);
                wiredDiscoveredOrder.append(vp);
            }
            continue;
        }

        const QString dedupKey = d.provider + QLatin1Char('|') + d.sourceId.toLower();
        if (emittedWirelessKeys.contains(dedupKey)) {
            continue;
        }
        emittedWirelessKeys.insert(dedupKey);

        for (const QString &vp : d.claimedVidPids) {
            const QString lower = vp.trimmed().toLower();
            if (!lower.isEmpty()) {
                claimedWirelessVidPids.insert(lower);
            }
        }
        const QString parsedVp = extractVidPidFromSourceId(d.provider, d.sourceId);
        if (!parsedVp.isEmpty()) {
            claimedWirelessVidPids.insert(parsedVp);
        }
        const QSet<QString> toks = extractDistinctiveTokens(d.defaultName);
        if (!toks.isEmpty()) {
            wirelessTokenSets.append(toks);
            wirelessNormalizedNames.insert(normalizeDeviceName(d.defaultName));
        }

        AvailableDeviceEntry it;
        it.key = QStringLiteral("w:") + d.provider + QLatin1Char(':') + d.sourceId;
        it.id = d.id;
        it.provider = d.provider;
        it.sourceId = d.sourceId;
        it.name = d.defaultName;
        it.icon = d.icon;
        it.defaultHubUrl = d.defaultHubUrl;
        it.isWireless = true;
        it.isUsbHid = false;
        it.permissionDenied = d.permissionDenied;
        it.permissionHint = d.permissionHint;
        it.alreadyAdded = trackedIds.contains(d.id) || trackedSources.contains(dedupKey);
        if (d.batteryPercent.has_value()) {
            it.badgeText = QStringLiteral("%1%").arg(*d.batteryPercent);
        }
        it.secondaryBadge = d.provider;
        it.subtitle = d.sourceId;
        items.append(it);
    }

    auto matchesWirelessName = [&](const QString &candidateName) -> bool {
        const QSet<QString> candTokens = extractDistinctiveTokens(candidateName);
        if (candTokens.isEmpty()) {
            return false;
        }
        const QString norm = normalizeDeviceName(candidateName);
        if (wirelessNormalizedNames.contains(norm)) {
            return true;
        }
        for (const QSet<QString> &wTokens : wirelessTokenSets) {
            if (wTokens.isEmpty()) {
                continue;
            }
            const QSet<QString> &smaller = (candTokens.size() <= wTokens.size()) ? candTokens : wTokens;
            const QSet<QString> &larger = (candTokens.size() <= wTokens.size()) ? wTokens : candTokens;
            if (larger.contains(smaller)) {
                return true;
            }
        }
        return false;
    };

    // 2. Merge SystemHardwareDevice entries with usb_wired DiscoveredDevice entries by lowercase VID:PID
    QSet<QString> emittedVidPids;
    for (const SystemHardwareDevice &hw : hardware) {
        const QString vp = hw.vidPid.trimmed().toLower();
        if (vp.isEmpty() || emittedVidPids.contains(vp)) {
            continue;
        }
        emittedVidPids.insert(vp);

        const bool hasWiredDisc = wiredDiscoveredByVidPid.contains(vp);
        const DiscoveredDevice wiredDisc = hasWiredDisc ? wiredDiscoveredByVidPid.value(vp) : DiscoveredDevice{};

        const QString displayName = (hasWiredDisc && !wiredDisc.defaultName.trimmed().isEmpty())
                                        ? wiredDisc.defaultName
                                        : hw.displayName;
        const bool isClaimedByWireless =
            claimedWirelessVidPids.contains(vp) ||
            (hw.isBluetoothHid && matchesWirelessName(displayName));

        if (isClaimedByWireless && !showAll) {
            continue;
        }

        AvailableDeviceEntry it;
        it.key = QStringLiteral("hw:") + vp;
        it.id = hasWiredDisc && !wiredDisc.id.isEmpty() ? wiredDisc.id : (QStringLiteral("usb:") + vp);
        it.provider = QStringLiteral("usb_wired");
        it.sourceId = vp;
        it.name = displayName;
        it.icon = hasWiredDisc ? wiredDisc.icon : hw.suggestedIcon;
        it.defaultHubUrl = (hasWiredDisc && !wiredDisc.defaultHubUrl.isEmpty())
                               ? wiredDisc.defaultHubUrl
                               : hw.defaultHubUrl;
        it.isWireless = hw.isBluetoothHid;
        it.isUsbHid = true;
        it.alreadyAdded = trackedIds.contains(it.id) ||
                          trackedSources.contains(QStringLiteral("usb_wired|") + vp);
        it.badgeText = hw.busLabel.isEmpty() ? QStringLiteral("USB") : hw.busLabel;
        it.secondaryBadge = vp;
        it.subtitle = hw.detailLabel.isEmpty() ? vp : hw.detailLabel;
        it.isRawDuplicate = isClaimedByWireless;
        items.append(it);
    }

    // 3. Emit any remaining usb_wired DiscoveredDevice not present in hardware snapshot
    for (const QString &vp : wiredDiscoveredOrder) {
        if (emittedVidPids.contains(vp)) {
            continue;
        }
        emittedVidPids.insert(vp);

        const DiscoveredDevice &d = wiredDiscoveredByVidPid.value(vp);
        const bool isClaimedByWireless = claimedWirelessVidPids.contains(vp);
        if (isClaimedByWireless && !showAll) {
            continue;
        }

        AvailableDeviceEntry it;
        it.key = QStringLiteral("w:") + d.provider + QLatin1Char(':') + vp;
        it.id = d.id;
        it.provider = d.provider;
        it.sourceId = vp;
        it.name = d.defaultName;
        it.icon = d.icon;
        it.defaultHubUrl = d.defaultHubUrl;
        it.isWireless = false;
        it.isUsbHid = true;
        it.alreadyAdded = trackedIds.contains(d.id) ||
                          trackedSources.contains(QStringLiteral("usb_wired|") + vp);
        it.badgeText = QStringLiteral("USB");
        it.secondaryBadge = vp;
        it.subtitle = vp;
        it.isRawDuplicate = isClaimedByWireless;
        items.append(it);
    }

    return items;
}

} // namespace bw
