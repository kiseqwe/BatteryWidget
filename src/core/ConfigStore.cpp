#include "core/ConfigStore.h"

#include "core/WebHubLauncher.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

namespace bw {

namespace {

QString sanitizeEnum(const QString &val, const QStringList &allowed, const QString &fallback) {
    const QString lower = val.trimmed().toLower();
    return allowed.contains(lower) ? lower : fallback;
}

QString sanitizeHexColor(const QString &val, const QString &fallback) {
    const QColor c(val.trimmed());
    return c.isValid() ? c.name(QColor::HexRgb).toLower() : fallback;
}

} // namespace

ConfigStore::ConfigStore(QString configFilePath)
    : m_configFilePath(std::move(configFilePath)) {}

bool ConfigStore::exists() const {
    return QFileInfo::exists(m_configFilePath);
}

AppConfig ConfigStore::load() const {
    AppConfig cfg;
    QFile f(m_configFilePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return cfg;
    }

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning("ConfigStore: corrupt config JSON in %s (%s)",
                 qPrintable(m_configFilePath), qPrintable(err.errorString()));
        return cfg;
    }

    const QJsonObject root = doc.object();
    const QJsonObject win = root.value(QStringLiteral("window")).toObject();
    if (win.contains(QStringLiteral("x")) && win.value(QStringLiteral("x")).isDouble()) {
        cfg.windowX = win.value(QStringLiteral("x")).toInt(-1);
    }
    if (win.contains(QStringLiteral("y")) && win.value(QStringLiteral("y")).isDouble()) {
        cfg.windowY = win.value(QStringLiteral("y")).toInt(-1);
    }
    cfg.screenName = win.value(QStringLiteral("screen")).toString();
    cfg.minimalMode = (root.value(QStringLiteral("display_mode")).toString().trimmed().toLower()
                       == QLatin1String("minimal"));

    if (root.contains(QStringLiteral("appearance")) && root.value(QStringLiteral("appearance")).isObject()) {
        cfg.appearance = parseAppearance(root.value(QStringLiteral("appearance")).toObject());
    }

    cfg.devices = parseDevices(root.value(QStringLiteral("devices")).toArray());

    return cfg;
}

AppearanceConfig ConfigStore::parseAppearance(const QJsonObject &ap) {
    AppearanceConfig out;
    out.themeMode = sanitizeEnum(
        ap.value(QStringLiteral("theme_mode")).toString(),
        {QStringLiteral("system"), QStringLiteral("wallpaper"), QStringLiteral("dark"), QStringLiteral("light")},
        QStringLiteral("system"));
    out.glassStyle = sanitizeEnum(
        ap.value(QStringLiteral("glass_style")).toString(),
        {QStringLiteral("liquid"), QStringLiteral("classic")},
        QStringLiteral("liquid"));
    if (ap.contains(QStringLiteral("refraction")) && ap.value(QStringLiteral("refraction")).isDouble()) {
        out.refraction = std::clamp(ap.value(QStringLiteral("refraction")).toDouble(0.65), 0.0, 1.0);
    }
    out.borderStyle = sanitizeEnum(
        ap.value(QStringLiteral("border_style")).toString(),
        {QStringLiteral("off"), QStringLiteral("subtle"), QStringLiteral("vivid")},
        QStringLiteral("subtle"));
    out.gradientSource = sanitizeEnum(
        ap.value(QStringLiteral("gradient_source")).toString(),
        {QStringLiteral("system"), QStringLiteral("wallpaper"), QStringLiteral("preset"), QStringLiteral("custom")},
        QStringLiteral("preset"));
    out.gradientPreset = sanitizeEnum(
        ap.value(QStringLiteral("gradient_preset")).toString(),
        {QStringLiteral("emerald"), QStringLiteral("graphite"), QStringLiteral("cyan"),
         QStringLiteral("indigo"), QStringLiteral("amber"), QStringLiteral("rose"), QStringLiteral("aurora")},
        QStringLiteral("emerald"));
    out.customColor1 = sanitizeHexColor(
        ap.value(QStringLiteral("custom_color_1")).toString(), QStringLiteral("#62b87e"));
    out.customColor2 = sanitizeHexColor(
        ap.value(QStringLiteral("custom_color_2")).toString(), QStringLiteral("#38bdf8"));
    if (ap.contains(QStringLiteral("glass_opacity")) && ap.value(QStringLiteral("glass_opacity")).isDouble()) {
        out.glassOpacity = std::clamp(ap.value(QStringLiteral("glass_opacity")).toDouble(0.60), 0.15, 0.90);
    }
    return out;
}

QJsonObject ConfigStore::serializeAppearance(const AppearanceConfig &appearance) {
    QJsonObject ap;
    ap.insert(QStringLiteral("theme_mode"), appearance.themeMode);
    ap.insert(QStringLiteral("glass_style"), appearance.glassStyle);
    ap.insert(QStringLiteral("refraction"), std::clamp(appearance.refraction, 0.0, 1.0));
    ap.insert(QStringLiteral("border_style"), appearance.borderStyle);
    ap.insert(QStringLiteral("gradient_source"), appearance.gradientSource);
    ap.insert(QStringLiteral("gradient_preset"), appearance.gradientPreset);
    ap.insert(QStringLiteral("custom_color_1"), sanitizeHexColor(appearance.customColor1, QStringLiteral("#62b87e")));
    ap.insert(QStringLiteral("custom_color_2"), sanitizeHexColor(appearance.customColor2, QStringLiteral("#38bdf8")));
    ap.insert(QStringLiteral("glass_opacity"), std::clamp(appearance.glassOpacity, 0.15, 0.90));
    return ap;
}

QList<DeviceConfig> ConfigStore::parseDevices(const QJsonArray &devArr) {
    QList<DeviceConfig> out;
    for (const QJsonValue &dv : devArr) {
        if (!dv.isObject()) {
            continue;
        }
        const QJsonObject o = dv.toObject();
        DeviceConfig dc;
        dc.id = o.value(QStringLiteral("id")).toString().trimmed();
        dc.provider = o.value(QStringLiteral("provider")).toString().trimmed();
        dc.sourceId = o.value(QStringLiteral("source_id")).toString().trimmed();
        dc.displayName = o.value(QStringLiteral("display_name")).toString().trimmed();
        dc.icon = iconTypeFromString(o.value(QStringLiteral("icon")).toString());
        dc.hubUrl = WebHubLauncher::normalizeHubUrl(o.value(QStringLiteral("hub_url")).toString());
        if (!dc.id.isEmpty() && !dc.provider.isEmpty() && !dc.sourceId.isEmpty()) {
            if (dc.displayName.isEmpty()) {
                dc.displayName = dc.id;
            }
            out.append(dc);
        }
    }
    return out;
}

QJsonArray ConfigStore::serializeDevices(const QList<DeviceConfig> &devices) {
    QJsonArray devArr;
    for (const DeviceConfig &dc : devices) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), dc.id);
        o.insert(QStringLiteral("provider"), dc.provider);
        o.insert(QStringLiteral("source_id"), dc.sourceId);
        o.insert(QStringLiteral("display_name"), dc.displayName);
        o.insert(QStringLiteral("icon"), iconTypeToString(dc.icon));
        const QString normalizedHub = WebHubLauncher::normalizeHubUrl(dc.hubUrl);
        if (!normalizedHub.isEmpty()) {
            o.insert(QStringLiteral("hub_url"), normalizedHub);
        }
        devArr.append(o);
    }
    return devArr;
}

bool ConfigStore::saveAtomic(const AppConfig &config) const {
    const QFileInfo fi(m_configFilePath);
    if (!QDir().mkpath(fi.absolutePath())) {
        return false;
    }

    QJsonObject win;
    win.insert(QStringLiteral("x"), config.windowX);
    win.insert(QStringLiteral("y"), config.windowY);
    win.insert(QStringLiteral("screen"), config.screenName);

    const QJsonArray devArr = serializeDevices(config.devices);
    const QJsonObject ap = serializeAppearance(config.appearance);

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("display_mode"),
                config.minimalMode ? QStringLiteral("minimal") : QStringLiteral("detailed"));
    root.insert(QStringLiteral("appearance"), ap);
    root.insert(QStringLiteral("window"), win);
    root.insert(QStringLiteral("devices"), devArr);

    QSaveFile sf(m_configFilePath);
    if (!sf.open(QIODevice::WriteOnly)) {
        return false;
    }
    sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return sf.commit();
}

QString ConfigStore::defaultConfigPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/battery-widget/config.json");
}

QString ConfigStore::defaultStatePath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
           + QStringLiteral("/battery-widget/state.json");
}

} // namespace bw
