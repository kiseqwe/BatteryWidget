#pragma once

#include "core/ConfigStore.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <optional>

namespace bw {

struct ProfileAutoSwitchRule {
    bool enabled = false;
    bool isDefaultFallback = false;
    QString matchMode = QStringLiteral("any"); // "any" | "all"
    QStringList usbVidPids;                    // lowercase "vvvv:pppp"
    QStringList monitors;                      // screen names e.g. "DP-1"

    bool hasTriggers() const {
        return !usbVidPids.isEmpty() || !monitors.isEmpty();
    }

    bool operator==(const ProfileAutoSwitchRule &o) const {
        return enabled == o.enabled &&
               isDefaultFallback == o.isDefaultFallback &&
               matchMode == o.matchMode &&
               usbVidPids == o.usbVidPids &&
               monitors == o.monitors;
    }
};

struct UserConfigProfile {
    QString id;
    QString name;
    QString updatedAtIso;
    bool minimalMode = false;
    AppearanceConfig appearance;
    QList<DeviceConfig> devices;
    ProfileAutoSwitchRule autoSwitch;
};

class UserProfileStore {
public:
    explicit UserProfileStore(QString dirPath = defaultDir());

    QString dirPath() const { return m_dirPath; }
    QList<UserConfigProfile> listProfiles() const;
    std::optional<UserConfigProfile> loadProfile(const QString &id) const;
    std::optional<UserConfigProfile> saveProfile(
        const QString &name,
        const AppConfig &config,
        const QString &existingId = QString(),
        const std::optional<ProfileAutoSwitchRule> &ruleOverride = std::nullopt) const;
    bool updateAutoSwitchRule(const QString &id, const ProfileAutoSwitchRule &rule) const;
    bool deleteProfile(const QString &id) const;
    QString profileFilePath(const QString &id) const;

    static QString defaultDir();
    static ProfileAutoSwitchRule sanitizeRule(const ProfileAutoSwitchRule &raw);

private:
    static bool isSafeId(const QString &id);
    static QString makeSlug(const QString &name);
    static std::optional<UserConfigProfile> parseFile(const QString &filePath, const QString &fallbackId);
    bool writeProfileFile(const UserConfigProfile &profile) const;

    QString m_dirPath;
};

} // namespace bw
