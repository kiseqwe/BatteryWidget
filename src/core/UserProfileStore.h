#pragma once

#include "core/ConfigStore.h"

#include <QList>
#include <QString>
#include <optional>

namespace bw {

struct UserConfigProfile {
    QString id;
    QString name;
    QString updatedAtIso;
    bool minimalMode = false;
    AppearanceConfig appearance;
    QList<DeviceConfig> devices;
};

class UserProfileStore {
public:
    explicit UserProfileStore(QString dirPath = defaultDir());

    QString dirPath() const { return m_dirPath; }
    QList<UserConfigProfile> listProfiles() const;
    std::optional<UserConfigProfile> loadProfile(const QString &id) const;
    std::optional<UserConfigProfile> saveProfile(const QString &name,
                                                 const AppConfig &config,
                                                 const QString &existingId = QString()) const;
    bool deleteProfile(const QString &id) const;
    QString profileFilePath(const QString &id) const;

    static QString defaultDir();

private:
    static bool isSafeId(const QString &id);
    static QString makeSlug(const QString &name);
    static std::optional<UserConfigProfile> parseFile(const QString &filePath, const QString &fallbackId);

    QString m_dirPath;
};

} // namespace bw
