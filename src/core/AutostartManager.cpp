#include "core/AutostartManager.h"

#include "core/AppUpdater.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

namespace bw {

namespace {

QString resolveDefaultExecPath() {
    const QString appBin = QCoreApplication::applicationFilePath();
    if (!appBin.isEmpty() && QFileInfo::exists(appBin)) {
        return appBin;
    }
    const QString prefix = AppUpdater::resolveInstallPrefix(QCoreApplication::applicationDirPath());
    return prefix + QStringLiteral("/bin/battery-widget");
}

QString resolveDefaultIconPath() {
    const QString prefix = AppUpdater::resolveInstallPrefix(QCoreApplication::applicationDirPath());
    const QString installedIcon = prefix + QStringLiteral("/share/icons/hicolor/256x256/apps/battery-widget.png");
    if (QFileInfo::exists(installedIcon)) {
        return installedIcon;
    }
    return QStringLiteral("battery-widget");
}

} // namespace

QString AutostartManager::autostartFilePath() {
    QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (cfgDir.isEmpty()) {
        cfgDir = QDir::homePath() + QStringLiteral("/.config");
    }
    return cfgDir + QStringLiteral("/autostart/battery-widget.desktop");
}

bool AutostartManager::isEnabled(const QString &filePath) {
    QFile f(filePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    const QString content = QString::fromUtf8(f.readAll());
    const QStringList lines = content.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            continue;
        }
        const QString key = line.left(eq).trimmed();
        const QString val = line.mid(eq + 1).trimmed().toLower();
        if (key == QLatin1String("Hidden") && val == QLatin1String("true")) {
            return false;
        }
        if (key == QLatin1String("X-GNOME-Autostart-enabled") && val == QLatin1String("false")) {
            return false;
        }
    }
    return true;
}

bool AutostartManager::setEnabled(bool enabled,
                                  const QString &execPath,
                                  const QString &iconPath,
                                  const QString &filePath) {
    const QFileInfo fi(filePath);
    if (!QDir().mkpath(fi.absolutePath())) {
        return false;
    }

    const QString resolvedExec = execPath.isEmpty() ? resolveDefaultExecPath() : execPath;
    const QString resolvedIcon = iconPath.isEmpty() ? resolveDefaultIconPath() : iconPath;

    QString content = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=BatteryWidget\n"
        "Comment=Настільний віджет заряду та периферійних девайсів\n"
        "Exec=%1\n"
        "Icon=%2\n"
        "Terminal=false\n"
        "StartupNotify=false\n"
        "Categories=Utility;System;\n"
        "X-GNOME-Autostart-enabled=%3\n"
        "X-KDE-autostart-after=panel\n")
        .arg(resolvedExec, resolvedIcon, enabled ? QStringLiteral("true") : QStringLiteral("false"));

    if (!enabled) {
        content += QStringLiteral("Hidden=true\n");
    }

    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        return false;
    }
    out.write(content.toUtf8());
    return out.commit();
}

} // namespace bw
