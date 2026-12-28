#pragma once

#include "core/DeviceTypes.h"

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <optional>

namespace bw {

class ProfileRegistry {
public:
    bool loadFromDirectories(const QStringList &dirs);

    static std::optional<DeviceProfile> parseProfileJson(const QByteArray &jsonBytes,
                                                         QString *errorOut = nullptr);

    QList<DeviceProfile> allProfiles() const;
    QList<DeviceProfile> profilesByProtocol(const QString &protocol) const;
    std::optional<DeviceProfile> findById(const QString &id) const;

    static QString userProfilesDir();

private:
    QMap<QString, DeviceProfile> m_profiles;
};

} // namespace bw
