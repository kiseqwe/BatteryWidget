#include "core/UserProfileStore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>

namespace bw {

UserProfileStore::UserProfileStore(QString dirPath)
    : m_dirPath(dirPath.isEmpty() ? defaultDir() : std::move(dirPath)) {}

QString UserProfileStore::defaultDir() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/battery-widget/user-profiles");
}

bool UserProfileStore::isSafeId(const QString &id) {
    if (id.isEmpty() || id.size() > 80) {
        return false;
    }
    for (const QChar ch : id) {
        const bool ok = (ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) ||
                        (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) ||
                        ch == QLatin1Char('-') || ch == QLatin1Char('_');
        if (!ok) {
            return false;
        }
    }
    return true;
}

QString UserProfileStore::makeSlug(const QString &name) {
    QString slug;
    slug.reserve(40);
    bool lastDash = false;
    for (const QChar ch : name.trimmed().toLower()) {
        if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) ||
            (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))) {
            slug.append(ch);
            lastDash = false;
        } else if (!lastDash && !slug.isEmpty()) {
            slug.append(QLatin1Char('-'));
            lastDash = true;
        }
        if (slug.size() >= 32) {
            break;
        }
    }
    while (slug.endsWith(QLatin1Char('-'))) {
        slug.chop(1);
    }
    if (slug.isEmpty()) {
        const QByteArray hash = QCryptographicHash::hash(name.trimmed().toUtf8(), QCryptographicHash::Sha1).toHex();
        slug = QStringLiteral("profile-") + QString::fromLatin1(hash.left(8));
    }
    return slug;
}

QString UserProfileStore::profileFilePath(const QString &id) const {
    if (!isSafeId(id)) {
        return {};
    }
    return QDir(m_dirPath).filePath(id + QStringLiteral(".json"));
}

ProfileAutoSwitchRule UserProfileStore::sanitizeRule(const ProfileAutoSwitchRule &raw) {
    ProfileAutoSwitchRule out;
    out.enabled = raw.enabled;
    out.isDefaultFallback = raw.isDefaultFallback;
    const QString mm = raw.matchMode.trimmed().toLower();
    out.matchMode = (mm == QLatin1String("all")) ? QStringLiteral("all") : QStringLiteral("any");

    static const QRegularExpression vidPidRe(QStringLiteral("^[0-9a-f]{4}:[0-9a-f]{4}$"));
    QSet<QString> seenUsb;
    for (const QString &s : raw.usbVidPids) {
        const QString clean = s.trimmed().toLower();
        if (vidPidRe.match(clean).hasMatch() && !seenUsb.contains(clean)) {
            seenUsb.insert(clean);
            out.usbVidPids.append(clean);
        }
    }
    std::sort(out.usbVidPids.begin(), out.usbVidPids.end());

    QSet<QString> seenMon;
    for (const QString &m : raw.monitors) {
        const QString clean = m.trimmed();
        if (!clean.isEmpty() && !seenMon.contains(clean)) {
            seenMon.insert(clean);
            out.monitors.append(clean);
        }
    }
    std::sort(out.monitors.begin(), out.monitors.end());
    return out;
}

std::optional<UserConfigProfile> UserProfileStore::parseFile(const QString &filePath, const QString &fallbackId) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }

    const QJsonObject root = doc.object();
    UserConfigProfile p;
    p.id = root.value(QStringLiteral("id")).toString().trimmed();
    if (!isSafeId(p.id)) {
        p.id = fallbackId;
    }
    if (!isSafeId(p.id)) {
        return std::nullopt;
    }
    p.name = root.value(QStringLiteral("name")).toString().trimmed();
    if (p.name.isEmpty()) {
        p.name = p.id;
    }
    p.updatedAtIso = root.value(QStringLiteral("updated_at")).toString().trimmed();
    p.minimalMode = (root.value(QStringLiteral("display_mode")).toString().trimmed().toLower()
                     == QLatin1String("minimal"));
    if (root.contains(QStringLiteral("appearance")) && root.value(QStringLiteral("appearance")).isObject()) {
        p.appearance = ConfigStore::parseAppearance(root.value(QStringLiteral("appearance")).toObject());
    }
    p.devices = ConfigStore::parseDevices(root.value(QStringLiteral("devices")).toArray());
    if (root.contains(QStringLiteral("auto_switch")) && root.value(QStringLiteral("auto_switch")).isObject()) {
        const QJsonObject as = root.value(QStringLiteral("auto_switch")).toObject();
        ProfileAutoSwitchRule r;
        r.enabled = as.value(QStringLiteral("enabled")).toBool(false);
        r.isDefaultFallback = as.value(QStringLiteral("default_fallback")).toBool(false);
        r.matchMode = as.value(QStringLiteral("match_mode")).toString(QStringLiteral("any"));
        for (const QJsonValue &v : as.value(QStringLiteral("usb_vid_pids")).toArray()) {
            r.usbVidPids.append(v.toString());
        }
        for (const QJsonValue &v : as.value(QStringLiteral("monitors")).toArray()) {
            r.monitors.append(v.toString());
        }
        p.autoSwitch = sanitizeRule(r);
    }
    return p;
}

QList<UserConfigProfile> UserProfileStore::listProfiles() const {
    QList<UserConfigProfile> out;
    QDir dir(m_dirPath);
    if (!dir.exists()) {
        return out;
    }
    const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString &fileName : files) {
        const QString fallbackId = QFileInfo(fileName).completeBaseName();
        auto parsed = parseFile(dir.filePath(fileName), fallbackId);
        if (parsed.has_value()) {
            out.append(*parsed);
        }
    }
    std::sort(out.begin(), out.end(), [](const UserConfigProfile &a, const UserConfigProfile &b) {
        if (a.updatedAtIso != b.updatedAtIso) {
            return a.updatedAtIso > b.updatedAtIso; // newest first
        }
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return out;
}

std::optional<UserConfigProfile> UserProfileStore::loadProfile(const QString &id) const {
    const QString path = profileFilePath(id);
    if (path.isEmpty()) {
        return std::nullopt;
    }
    return parseFile(path, id);
}

bool UserProfileStore::writeProfileFile(const UserConfigProfile &profile) const {
    if (!QDir().mkpath(m_dirPath)) {
        return false;
    }
    const ProfileAutoSwitchRule cleanRule = sanitizeRule(profile.autoSwitch);

    QJsonObject asObj;
    asObj.insert(QStringLiteral("enabled"), cleanRule.enabled);
    asObj.insert(QStringLiteral("default_fallback"), cleanRule.isDefaultFallback);
    asObj.insert(QStringLiteral("match_mode"), cleanRule.matchMode);
    QJsonArray usbArr;
    for (const QString &vp : cleanRule.usbVidPids) {
        usbArr.append(vp);
    }
    asObj.insert(QStringLiteral("usb_vid_pids"), usbArr);
    QJsonArray monArr;
    for (const QString &mon : cleanRule.monitors) {
        monArr.append(mon);
    }
    asObj.insert(QStringLiteral("monitors"), monArr);

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("id"), profile.id);
    root.insert(QStringLiteral("name"), profile.name);
    root.insert(QStringLiteral("updated_at"), profile.updatedAtIso);
    root.insert(QStringLiteral("display_mode"),
                profile.minimalMode ? QStringLiteral("minimal") : QStringLiteral("detailed"));
    root.insert(QStringLiteral("appearance"), ConfigStore::serializeAppearance(profile.appearance));
    root.insert(QStringLiteral("devices"), ConfigStore::serializeDevices(profile.devices));
    root.insert(QStringLiteral("auto_switch"), asObj);

    const QString path = profileFilePath(profile.id);
    if (path.isEmpty()) {
        return false;
    }
    QSaveFile sf(path);
    if (!sf.open(QIODevice::WriteOnly)) {
        return false;
    }
    sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return sf.commit();
}

std::optional<UserConfigProfile> UserProfileStore::saveProfile(
    const QString &name,
    const AppConfig &config,
    const QString &existingId,
    const std::optional<ProfileAutoSwitchRule> &ruleOverride) const {
    const QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        return std::nullopt;
    }
    if (!QDir().mkpath(m_dirPath)) {
        return std::nullopt;
    }

    QString targetId = existingId.trimmed();
    if (!targetId.isEmpty() && !isSafeId(targetId)) {
        targetId.clear();
    }

    const QList<UserConfigProfile> existing = listProfiles();
    if (targetId.isEmpty()) {
        // Reuse existing profile if exact name already exists (case-insensitive)
        for (const UserConfigProfile &p : existing) {
            if (p.name.compare(cleanName, Qt::CaseInsensitive) == 0) {
                targetId = p.id;
                break;
            }
        }
    }
    if (targetId.isEmpty()) {
        QSet<QString> usedIds;
        for (const UserConfigProfile &p : existing) {
            usedIds.insert(p.id);
        }
        const QString base = makeSlug(cleanName);
        targetId = base;
        int suffix = 2;
        while (usedIds.contains(targetId)) {
            targetId = QStringLiteral("%1-%2").arg(base).arg(suffix++);
        }
    }

    // Preserve existing auto-switch rules unless caller explicitly overrides them
    ProfileAutoSwitchRule preservedRule;
    for (const UserConfigProfile &p : existing) {
        if (p.id == targetId) {
            preservedRule = p.autoSwitch;
            break;
        }
    }

    UserConfigProfile saved;
    saved.id = targetId;
    saved.name = cleanName;
    saved.updatedAtIso = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    saved.minimalMode = config.minimalMode;
    saved.appearance = config.appearance;
    saved.devices = config.devices;
    saved.autoSwitch = sanitizeRule(ruleOverride.value_or(preservedRule));

    if (saved.autoSwitch.isDefaultFallback) {
        for (UserConfigProfile other : existing) {
            if (other.id != saved.id && other.autoSwitch.isDefaultFallback) {
                other.autoSwitch.isDefaultFallback = false;
                writeProfileFile(other);
            }
        }
    }

    if (!writeProfileFile(saved)) {
        return std::nullopt;
    }
    return saved;
}

bool UserProfileStore::updateAutoSwitchRule(const QString &id, const ProfileAutoSwitchRule &rule) const {
    auto loaded = loadProfile(id);
    if (!loaded.has_value()) {
        return false;
    }
    const ProfileAutoSwitchRule clean = sanitizeRule(rule);
    loaded->autoSwitch = clean;

    if (clean.isDefaultFallback) {
        for (UserConfigProfile other : listProfiles()) {
            if (other.id != loaded->id && other.autoSwitch.isDefaultFallback) {
                other.autoSwitch.isDefaultFallback = false;
                writeProfileFile(other);
            }
        }
    }
    return writeProfileFile(*loaded);
}

bool UserProfileStore::deleteProfile(const QString &id) const {
    const QString path = profileFilePath(id);
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        return false;
    }
    return QFile::remove(path);
}

} // namespace bw
