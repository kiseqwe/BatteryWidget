#include "core/WebHubLauncher.h"

#include "core/I18n.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

namespace bw {

namespace {

#ifdef Q_OS_WIN
QString findWindowsChromiumBinary(const QString &exeName) {
    if (const QString inPath = QStandardPaths::findExecutable(exeName); !inPath.isEmpty()) {
        return inPath;
    }

    // 1. Windows Registry App Paths (Chrome, Edge, Brave, Vivaldi, Opera register here)
    const QStringList regRoots = {
        QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + exeName,
        QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + exeName,
        QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + exeName,
    };
    for (const QString &root : regRoots) {
        const QSettings reg(root, QSettings::NativeFormat);
        QString val = reg.value(QStringLiteral(".")).toString().trimmed();
        if (val.startsWith(QLatin1Char('"')) && val.endsWith(QLatin1Char('"')) && val.size() >= 2) {
            val = val.mid(1, val.size() - 2);
        }
        if (!val.isEmpty() && QFileInfo::exists(val)) {
            return val;
        }
    }

    // 2. Standard per-machine and per-user install directories
    QStringList roots;
    for (const char *envKey : {"PROGRAMFILES", "PROGRAMFILES(X86)", "LOCALAPPDATA"}) {
        const QString dir = qEnvironmentVariable(envKey);
        if (!dir.isEmpty() && !roots.contains(dir)) {
            roots.append(dir);
        }
    }

    QStringList relSubpaths;
    const QString lower = exeName.toLower();
    if (lower == QLatin1String("chrome.exe")) {
        relSubpaths << QStringLiteral("Google/Chrome/Application/chrome.exe");
    } else if (lower == QLatin1String("msedge.exe")) {
        relSubpaths << QStringLiteral("Microsoft/Edge/Application/msedge.exe");
    } else if (lower == QLatin1String("brave.exe")) {
        relSubpaths << QStringLiteral("BraveSoftware/Brave-Browser/Application/brave.exe");
    } else if (lower == QLatin1String("vivaldi.exe")) {
        relSubpaths << QStringLiteral("Vivaldi/Application/vivaldi.exe");
    } else if (lower == QLatin1String("opera.exe")) {
        relSubpaths << QStringLiteral("Programs/Opera/opera.exe")
                    << QStringLiteral("Opera/opera.exe");
    } else if (lower == QLatin1String("chromium.exe")) {
        relSubpaths << QStringLiteral("Chromium/Application/chrome.exe");
    } else if (lower == QLatin1String("thorium.exe")) {
        relSubpaths << QStringLiteral("Thorium/Application/thorium.exe");
    }

    for (const QString &base : roots) {
        for (const QString &rel : relSubpaths) {
            const QString candidate = QDir(base).filePath(rel);
            if (QFileInfo::exists(candidate)) {
                return candidate;
            }
        }
    }
    return {};
}
#endif

} // namespace

QStringList WebHubLauncher::defaultChromiumCandidates() {
#ifdef Q_OS_WIN
    return {
        QStringLiteral("chrome.exe"),
        QStringLiteral("msedge.exe"),
        QStringLiteral("brave.exe"),
        QStringLiteral("vivaldi.exe"),
        QStringLiteral("opera.exe"),
        QStringLiteral("chromium.exe"),
        QStringLiteral("thorium.exe"),
    };
#else
    return {
        QStringLiteral("google-chrome-stable"),
        QStringLiteral("google-chrome"),
        QStringLiteral("chromium"),
        QStringLiteral("chromium-browser"),
        QStringLiteral("brave"),
        QStringLiteral("brave-browser"),
        QStringLiteral("vivaldi-stable"),
        QStringLiteral("vivaldi"),
        QStringLiteral("microsoft-edge-stable"),
        QStringLiteral("microsoft-edge"),
        QStringLiteral("thorium-browser"),
        QStringLiteral("opera"),
    };
#endif
}

QString WebHubLauncher::normalizeHubUrl(const QString &raw) {
    QString s = raw.trimmed();
    if (s.isEmpty()) {
        return {};
    }
    for (const QChar ch : s) {
        if (ch.isSpace() || ch.unicode() < 0x20 || ch.unicode() == 0x7F) {
            return {};
        }
    }

    if (!s.contains(QLatin1String("://"))) {
        // Reject explicit non-http schemes like javascript:, file:, data:, mailto:
        const qsizetype colonPos = s.indexOf(QLatin1Char(':'));
        const qsizetype slashPos = s.indexOf(QLatin1Char('/'));
        if (colonPos > 0 && (slashPos < 0 || colonPos < slashPos)) {
            return {};
        }
        s.prepend(QStringLiteral("https://"));
    }

    const QUrl url(s, QUrl::StrictMode);
    if (!url.isValid()) {
        return {};
    }
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("https") && scheme != QLatin1String("http")) {
        return {};
    }
    const QString host = url.host();
    if (host.isEmpty() || !host.contains(QLatin1Char('.'))) {
        return {};
    }
    return url.toString();
}

QString WebHubLauncher::shortHostLabel(const QString &raw) {
    const QString normalized = normalizeHubUrl(raw);
    if (normalized.isEmpty()) {
        return {};
    }
    QString host = QUrl(normalized).host().toLower();
    if (host.startsWith(QLatin1String("www."))) {
        host = host.mid(4);
    }
    return host;
}

QString WebHubLauncher::findChromiumBinary(const QStringList &candidates,
                                           const BinaryFinder &finder) {
    const BinaryFinder effectiveFinder = finder
        ? finder
        : [](const QString &name) {
#ifdef Q_OS_WIN
              return findWindowsChromiumBinary(name);
#else
              return QStandardPaths::findExecutable(name);
#endif
          };

    for (const QString &candidate : candidates) {
        const QString found = effectiveFinder(candidate);
        if (!found.isEmpty()) {
            return found;
        }
    }
    return {};
}

HubLaunchResult WebHubLauncher::openInChromium(const QString &rawUrl,
                                               const BinaryFinder &finder,
                                               const ProcessStarter &starter) {
    HubLaunchResult res;
    const QString normalized = normalizeHubUrl(rawUrl);
    if (normalized.isEmpty()) {
        res.errorMessage = trText("Invalid web hub URL.", "Некоректний URL веб-хабу.");
        return res;
    }

    const QString binary = findChromiumBinary(defaultChromiumCandidates(), finder);
    if (binary.isEmpty()) {
        res.errorMessage = trText(
            "Google Chrome or another Chromium browser was not found (required for WebHID).",
            "Не знайдено Google Chrome або інший Chromium-браузер (потрібен для WebHID).");
        return res;
    }

    const ProcessStarter effectiveStarter = starter
        ? starter
        : [](const QString &program, const QStringList &args) {
              return QProcess::startDetached(program, args);
          };

    if (!effectiveStarter(binary, {normalized})) {
        res.errorMessage = trText("Failed to launch %1.", "Не вдалося запустити %1.").arg(binary);
        return res;
    }

    res.ok = true;
    res.launchedBinary = binary;
    res.launchedUrl = normalized;
    return res;
}

} // namespace bw
