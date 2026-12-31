#pragma once

#include "core/DeviceTypes.h"

#include <QList>
#include <QSet>
#include <QString>

namespace bw {

struct AvailableDeviceEntry {
    QString key;
    QString id;
    QString provider;
    QString sourceId;
    QString name;
    IconType icon = IconType::Generic;
    QString defaultHubUrl;
    QString badgeText;
    QString secondaryBadge;
    QString subtitle;
    bool isWireless = false;
    bool isUsbHid = false;
    bool alreadyAdded = false;
    bool permissionDenied = false;
    QString permissionHint;
    bool isRawDuplicate = false;
};

class DiscoveryCatalog {
public:
    static QString extractVidPidFromSourceId(const QString &provider, const QString &sourceId);
    static QString normalizeDeviceName(const QString &name);

    static QList<AvailableDeviceEntry> build(
        const QList<DeviceConfig> &tracked,
        const QList<DiscoveredDevice> &discovered,
        const QList<SystemHardwareDevice> &hardware,
        bool showAll,
        const QSet<QString> &extraClaimedWirelessVidPids = {});
};

} // namespace bw
