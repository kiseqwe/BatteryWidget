#pragma once

#include "core/ProfileRegistry.h"
#include "providers/IDeviceProvider.h"

#include <QList>
#include <QString>
#include <cstdint>

namespace bw {

class UsbWiredProvider : public IDeviceProvider {
public:
    explicit UsbWiredProvider(const ProfileRegistry &registry,
                              QString sysfsUsbRoot = QStringLiteral("/sys/bus/usb/devices"),
                              QString sysfsHidrawRoot = QStringLiteral("/sys/class/hidraw"),
                              QString usbIdsPath = QStringLiteral("/usr/share/hwdata/usb.ids"));

    QString providerType() const override { return QStringLiteral("usb_wired"); }
    QList<DiscoveredDevice> discover() override;
    std::optional<DeviceReading> pollDevice(const QString &sourceId,
                                            bool forceSettingsRefresh = false) override;

    // Returns ALL non-hub USB devices and ALL HID (hidraw, including Bluetooth HID) devices
    // currently visible on the system so the user can pick any device without typing VID:PID.
    QList<SystemHardwareDevice> enumerateAllUsbAndHid() const;

    static bool parseVidPid(const QString &sourceId, uint16_t &vidOut, uint16_t &pidOut);
    static QString formatVidPid(uint16_t vid, uint16_t pid);
    static bool parseWindowsDeviceInstanceVidPid(const QString &instanceId,
                                                 uint16_t &vidOut,
                                                 uint16_t &pidOut,
                                                 bool *isBluetoothOut = nullptr);

private:
    bool isClaimedByProfile(uint16_t vid, uint16_t pid) const;
    bool isUsbDevicePresent(uint16_t vid, uint16_t pid) const;
    bool isHidDevicePresent(uint16_t vid, uint16_t pid) const;
    QString lookupUsbIdsName(uint16_t vid, uint16_t pid) const;

    ProfileRegistry m_registry;
    QString m_sysfsUsbRoot;
    QString m_sysfsHidrawRoot;
    QString m_usbIdsPath;
};

} // namespace bw
