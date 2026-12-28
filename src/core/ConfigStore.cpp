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
        const QJsonObject ap = root.value(QStringLiteral("appearance")).toObject();
        cfg.appearance.themeMode = sanitizeEnum(
            ap.value(QStringLiteral("theme_mode")).toString(),
            {QStringLiteral("system"), QStringLiteral("wallpaper"), QStringLiteral("dark"), QStringLiteral("light")},
            QStringLiteral("system"));
        cfg.appearance.borderStyle = sanitizeEnum(
            ap.value(QStringLiteral("border_style")).toString(),
            {QStringLiteral("off"), QStringLiteral("subtle"), QStringLiteral("vivid")},
            QStringLiteral("subtle"));
        cfg.appearance.gradientSource = sanitizeEnum(
            ap.value(QStringLiteral("gradient_source")).toString(),
            {QStringLiteral("system"), QStringLiteral("wallpaper"), QStringLiteral("preset"), QStringLiteral("custom")},
            QStringLiteral("preset"));
        cfg.appearance.gradientPreset = sanitizeEnum(
            ap.value(QStringLiteral("gradient_preset")).toString(),
            {QStringLiteral("emerald"), QStringLiteral("graphite"), QStringLiteral("cyan"),
             QStringLiteral("indigo"), QStringLiteral("amber"), QStringLiteral("rose"), QStringLiteral("aurora")},
            QStringLiteral("emerald"));
        cfg.appearance.customColor1 = sanitizeHexColor(
            ap.value(QStringLiteral("custom_color_1")).toString(), QStringLiteral("#62b87e"));
        cfg.appearance.customColor2 = sanitizeHexColor(
            ap.value(QStringLiteral("custom_color_2")).toString(), QStringLiteral("#38bdf8"));
        if (ap.contains(QStringLiteral("glass_opacity")) && ap.value(QStringLiteral("glass_opacity")).isDouble()) {
            cfg.appearance.glassOpacity = std::clamp(ap.value(QStringLiteral("glass_opacity")).toDouble(0.60), 0.30, 0.90);
        }
    }

    const QJsonArray devArr = root.value(QStringLiteral("devices")).toArray();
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
            cfg.devices.append(dc);
        }
    }

    return cfg;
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

    QJsonArray devArr;
    for (const DeviceConfig &dc : config.devices) {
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

    QJsonObject ap;
    ap.insert(QStringLiteral("theme_mode"), config.appearance.themeMode);
    ap.insert(QStringLiteral("border_style"), config.appearance.borderStyle);
    ap.insert(QStringLiteral("gradient_source"), config.appearance.gradientSource);
    ap.insert(QStringLiteral("gradient_preset"), config.appearance.gradientPreset);
    ap.insert(QStringLiteral("custom_color_1"), sanitizeHexColor(config.appearance.customColor1, QStringLiteral("#62b87e")));
    ap.insert(QStringLiteral("custom_color_2"), sanitizeHexColor(config.appearance.customColor2, QStringLiteral("#38bdf8")));
    ap.insert(QStringLiteral("glass_opacity"), std::clamp(config.appearance.glassOpacity, 0.30, 0.90));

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
