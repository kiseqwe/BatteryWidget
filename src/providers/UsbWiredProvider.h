#pragma once

#include "core/ProfileRegistry.h"
#include "providers/IDeviceProvider.h"

#include <QString>
#include <cstdint>

namespace bw {

class UsbWiredProvider : public IDeviceProvider {
public:
    explicit UsbWiredProvider(const ProfileRegistry &registry,
                              QString sysfsUsbRoot = QStringLiteral("/sys/bus/usb/devices"));

    QString providerType() const override { return QStringLiteral("usb_wired"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

    static bool parseVidPid(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut);
    static QString formatVidPid(uint16_t vid, uint16_t pid);

private:
    bool isClaimedByProfile(uint16_t vid, uint16_t pid) const;
    bool isUsbDevicePresent(uint16_t vid, uint16_t pid) const;

    ProfileRegistry m_registry;
    QString m_sysfsUsbRoot;
};

} // namespace bw
