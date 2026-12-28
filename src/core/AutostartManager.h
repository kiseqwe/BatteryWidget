#pragma once

#include <QString>

namespace bw {

class AutostartManager {
public:
    static QString autostartFilePath();
    static bool isEnabled(const QString &filePath = autostartFilePath());
    static bool setEnabled(bool enabled,
                           const QString &execPath = QString(),
                           const QString &iconPath = QString(),
                           const QString &filePath = autostartFilePath());
};

} // namespace bw
