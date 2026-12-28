#pragma once

#include <QString>
#include <QStringList>
#include <functional>

namespace bw {

struct HubLaunchResult {
    bool ok = false;
    QString errorMessage;
    QString launchedBinary;
    QString launchedUrl;
};

class WebHubLauncher {
public:
    using BinaryFinder = std::function<QString(const QString &)>;
    using ProcessStarter = std::function<bool(const QString &, const QStringList &)>;

    static QStringList defaultChromiumCandidates();
    static QString normalizeHubUrl(const QString &raw);
    static QString shortHostLabel(const QString &raw);

    static QString findChromiumBinary(const QStringList &candidates = defaultChromiumCandidates(),
                                      const BinaryFinder &finder = {});

    static HubLaunchResult openInChromium(const QString &rawUrl,
                                          const BinaryFinder &finder = {},
                                          const ProcessStarter &starter = {});
};

} // namespace bw
