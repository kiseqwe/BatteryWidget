#include "core/WebHubLauncher.h"

#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

namespace bw {

QStringList WebHubLauncher::defaultChromiumCandidates() {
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
        : [](const QString &name) { return QStandardPaths::findExecutable(name); };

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
        res.errorMessage = QStringLiteral("Некоректний URL веб-хабу.");
        return res;
    }

    const QString binary = findChromiumBinary(defaultChromiumCandidates(), finder);
    if (binary.isEmpty()) {
        res.errorMessage = QStringLiteral(
            "Не знайдено Google Chrome або інший Chromium-браузер (потрібен для WebHID).");
        return res;
    }

    const ProcessStarter effectiveStarter = starter
        ? starter
        : [](const QString &program, const QStringList &args) {
              return QProcess::startDetached(program, args);
          };

    if (!effectiveStarter(binary, {normalized})) {
        res.errorMessage = QStringLiteral("Не вдалося запустити %1.").arg(binary);
        return res;
    }

    res.ok = true;
    res.launchedBinary = binary;
    res.launchedUrl = normalized;
    return res;
}

} // namespace bw
