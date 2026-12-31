#include "core/AppUpdater.h"

#include "core/AutostartManager.h"
#include "core/I18n.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <algorithm>

namespace bw {

#ifndef BW_SOURCE_DIR
#define BW_SOURCE_DIR ""
#endif

#ifndef BW_GIT_COMMIT
#define BW_GIT_COMMIT "dev"
#endif

#ifndef BW_APP_VERSION
#define BW_APP_VERSION "1.7.0"
#endif

#ifndef BW_REPO_URL
#define BW_REPO_URL "https://github.com/kiseqwe/BatteryWidget.git"
#endif

AppUpdater::AppUpdater(QObject *parent) : QObject(parent) {}

AppUpdater::~AppUpdater() {
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->kill();
        m_proc->waitForFinished(1000);
    }
}

bool AppUpdater::isRunning() const {
    return m_state == State::Checking ||
           m_state == State::Downloading ||
           m_state == State::Building ||
           m_state == State::Installing ||
           m_state == State::Restarting;
}

QString AppUpdater::currentCommit() {
    return QString::fromUtf8(BW_GIT_COMMIT).trimmed();
}

QString AppUpdater::currentVersion() {
    return QString::fromUtf8(BW_APP_VERSION).trimmed();
}

int AppUpdater::compareSemVer(const QString &a, const QString &b) {
    auto parseParts = [](QString s) -> QList<int> {
        s = s.trimmed();
        if (s.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
            s = s.mid(1);
        }
        const int dash = s.indexOf(QLatin1Char('-'));
        if (dash >= 0) {
            s = s.left(dash);
        }
        QList<int> parts;
        for (const QString &seg : s.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
            bool ok = false;
            const int n = seg.toInt(&ok);
            parts.append(ok ? n : 0);
        }
        while (parts.size() < 3) {
            parts.append(0);
        }
        return parts;
    };
    const QList<int> pa = parseParts(a);
    const QList<int> pb = parseParts(b);
    const qsizetype count = std::max(pa.size(), pb.size());
    for (qsizetype i = 0; i < count; ++i) {
        const int va = (i < pa.size()) ? pa[i] : 0;
        const int vb = (i < pb.size()) ? pb[i] : 0;
        if (va != vb) {
            return (va < vb) ? -1 : 1;
        }
    }
    return 0;
}

QString AppUpdater::repositoryUrl() {
    return QString::fromUtf8(BW_REPO_URL);
}

QString AppUpdater::defaultCacheRepoDir() {
    QString dataDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (dataDir.isEmpty()) {
        dataDir = QDir::homePath() + QStringLiteral("/.local/share");
    }
    return dataDir + QStringLiteral("/battery-widget/src");
}

QString AppUpdater::resolveInstallPrefix(const QString &appDirPath) {
    const QDir dir(appDirPath);
    if (!appDirPath.isEmpty() && dir.dirName() == QLatin1String("bin")) {
        QDir parent = dir;
        if (parent.cdUp()) {
            const QString candidate = parent.absolutePath();
            // Avoid attempting to install into read-only system prefixes like /usr without sudo
            if (candidate.startsWith(QDir::homePath()) || QFileInfo(candidate).isWritable()) {
                return candidate;
            }
        }
    }
    return QDir::homePath() + QStringLiteral("/.local");
}

QString AppUpdater::resolveRepoDir(const QString &compiledSourceDir,
                                   const QString &fallbackCacheDir) {
    if (!compiledSourceDir.isEmpty()) {
        const QDir srcDir(compiledSourceDir);
        if (srcDir.exists(QStringLiteral(".git")) &&
            srcDir.exists(QStringLiteral("CMakeLists.txt"))) {
            return srcDir.absolutePath();
        }
    }
    return QDir::cleanPath(fallbackCacheDir);
}

void AppUpdater::startUpdate() {
    if (isRunning()) {
        return;
    }

#ifdef Q_OS_WIN
    const QString ps = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
    if (ps.isEmpty()) {
        fail(trText("powershell.exe not found to check for updates",
                    "Не знайдено powershell.exe для перевірки оновлень"));
        return;
    }
    m_winTargetTag.clear();
    m_winStagingDir.clear();
    setState(State::Checking, trText("Checking GitHub releases...", "Перевірка релізів GitHub…"));

    const QString script = QStringLiteral(
        "$ErrorActionPreference='Stop';"
        "[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
        "$r=Invoke-RestMethod -Uri 'https://api.github.com/repos/kiseqwe/BatteryWidget/releases/latest' "
        "-Headers @{'User-Agent'='BatteryWidget'};"
        "$a=$r.assets | Where-Object { $_.name -match '(?i)win.*\\.zip$' } | Select-Object -First 1;"
        "$url=if($a){$a.browser_download_url}else{''};"
        "Write-Output ($r.tag_name + \"`t\" + $url + \"`t\" + $r.html_url)");
    runCommand(Step::WinCheckRelease,
               ps,
               {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                QStringLiteral("-Command"), script},
               QCoreApplication::applicationDirPath());
    return;
#endif

    for (const QString &tool : {QStringLiteral("git"), QStringLiteral("cmake"), QStringLiteral("ninja")}) {
        if (QStandardPaths::findExecutable(tool).isEmpty()) {
            fail(trText("\"%1\" not found in PATH", "Не знайдено «%1» у PATH").arg(tool));
            return;
        }
    }

    m_installPrefix = resolveInstallPrefix(QCoreApplication::applicationDirPath());
    const QString cacheDir = defaultCacheRepoDir();
    m_repoDir = resolveRepoDir(QString::fromUtf8(BW_SOURCE_DIR), cacheDir);
    m_usingCacheRepo = (QDir::cleanPath(m_repoDir) == QDir::cleanPath(cacheDir));
    m_targetCommit.clear();

    setState(State::Checking, trText("Checking for updates...", "Перевірка оновлень…"));

    const QDir repo(m_repoDir);
    if (!repo.exists(QStringLiteral(".git"))) {
        m_repoDir = cacheDir;
        m_usingCacheRepo = true;
        QDir().mkpath(QFileInfo(m_repoDir).absolutePath());
        setState(State::Downloading, trText("Downloading from GitHub...", "Завантаження з GitHub…"));
        runCommand(Step::CloneCache,
                   QStringLiteral("git"),
                   {QStringLiteral("clone"), QStringLiteral("--depth=1"),
                    QStringLiteral("--branch"), QStringLiteral("main"),
                    repositoryUrl(), m_repoDir},
                   QFileInfo(m_repoDir).absolutePath());
        return;
    }

    runCommand(Step::CheckDirty,
               QStringLiteral("git"),
               {QStringLiteral("status"), QStringLiteral("--porcelain")},
               m_repoDir);
}

void AppUpdater::setState(State state, const QString &message) {
    m_state = state;
    emit stateChanged(state, message);
}

void AppUpdater::fail(const QString &reason) {
    m_step = Step::None;
    setState(State::Failed, reason);
    emit finished(false, reason);
}

void AppUpdater::runCommand(Step step,
                            const QString &program,
                            const QStringList &args,
                            const QString &workDir) {
    m_step = step;
    m_proc = std::make_unique<QProcess>(this);
    m_proc->setWorkingDirectory(workDir);
    m_proc->setProgram(program);
    m_proc->setArguments(args);

    connect(m_proc.get(), &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (m_step == Step::None) {
            return;
        }
        const QString err = m_proc ? m_proc->errorString()
                                   : trText("Failed to start process", "Помилка запуску процесу");
        fail(err);
    });
    connect(m_proc.get(),
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this,
            &AppUpdater::onStepFinished);

    m_proc->start();
}

QString AppUpdater::extractLastErrorLine(const QByteArray &stdErr, const QByteArray &stdOut) {
    const QString combined = QString::fromUtf8(stdErr.isEmpty() ? stdOut : stdErr).trimmed();
    const QStringList lines = combined.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (lines.isEmpty()) {
        return trText("Command failed", "Команда завершилась із помилкою");
    }
    QString last = lines.last().trimmed();
    if (last.size() > 140) {
        last = last.left(137) + QStringLiteral("…");
    }
    return last;
}

void AppUpdater::onStepFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    if (!m_proc) {
        return;
    }
    const Step finishedStep = m_step;
    const QByteArray out = m_proc->readAllStandardOutput();
    const QByteArray err = m_proc->readAllStandardError();

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        fail(extractLastErrorLine(err, out));
        return;
    }

    switch (finishedStep) {
    case Step::CheckDirty: {
        const bool isDirty = !out.trimmed().isEmpty();
        if (isDirty && !m_usingCacheRepo) {
            // Preserve local uncommitted edits in the developer's workspace; use clean cache repo instead
            m_repoDir = defaultCacheRepoDir();
            m_usingCacheRepo = true;
            const QDir cacheRepo(m_repoDir);
            if (!cacheRepo.exists(QStringLiteral(".git"))) {
                QDir().mkpath(QFileInfo(m_repoDir).absolutePath());
                setState(State::Downloading, trText("Downloading from GitHub...", "Завантаження з GitHub…"));
                runCommand(Step::CloneCache,
                           QStringLiteral("git"),
                           {QStringLiteral("clone"), QStringLiteral("--depth=1"),
                            QStringLiteral("--branch"), QStringLiteral("main"),
                            repositoryUrl(), m_repoDir},
                           QFileInfo(m_repoDir).absolutePath());
                return;
            }
        }
        runCommand(Step::FetchOrigin,
                   QStringLiteral("git"),
                   {QStringLiteral("fetch"), QStringLiteral("origin"), QStringLiteral("main")},
                   m_repoDir);
        break;
    }

    case Step::CloneCache: {
        setState(State::Building, trText("Configuring build...", "Конфігурація збірки…"));
        launchConfigure();
        break;
    }

    case Step::FetchOrigin: {
        runCommand(Step::CompareCommits,
                   QStringLiteral("git"),
                   {QStringLiteral("rev-parse"), QStringLiteral("HEAD"), QStringLiteral("FETCH_HEAD")},
                   m_repoDir);
        break;
    }

    case Step::CompareCommits: {
        const QStringList shas = QString::fromUtf8(out).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const QString localFull = shas.value(0).trimmed();
        const QString remoteFull = shas.value(1).trimmed();
        const QString localShort = localFull.left(7);
        const QString remoteShort = remoteFull.left(7);
        m_targetCommit = remoteShort.isEmpty() ? localShort : remoteShort;

        const QString runningSha = currentCommit();
        if (!remoteFull.isEmpty() && localFull == remoteFull &&
            !runningSha.isEmpty() && runningSha != QLatin1String("dev") &&
            (remoteFull.startsWith(runningSha) || runningSha.startsWith(remoteShort))) {
            m_step = Step::None;
            const QString msg = trText("You are up to date (%1)", "У вас актуальна версія (%1)").arg(remoteShort);
            setState(State::UpToDate, msg);
            emit finished(true, msg);
            return;
        }

        if (localFull != remoteFull) {
            setState(State::Downloading,
                     trText("Updating to %1...", "Оновлення до %1…").arg(m_targetCommit));
            if (m_usingCacheRepo) {
                runCommand(Step::PullFastForward,
                           QStringLiteral("git"),
                           {QStringLiteral("checkout"), QStringLiteral("-B"),
                            QStringLiteral("main"), QStringLiteral("FETCH_HEAD")},
                           m_repoDir);
            } else {
                runCommand(Step::PullFastForward,
                           QStringLiteral("git"),
                           {QStringLiteral("pull"), QStringLiteral("--ff-only"),
                            QStringLiteral("origin"), QStringLiteral("main")},
                           m_repoDir);
            }
        } else {
            // Local repo is already ahead of running binary — rebuild & reinstall
            setState(State::Building, trText("Building %1...", "Збірка %1…").arg(m_targetCommit));
            launchConfigure();
        }
        break;
    }

    case Step::PullFastForward: {
        setState(State::Building,
                 m_targetCommit.isEmpty()
                     ? trText("Configuring build...", "Конфігурація збірки…")
                     : trText("Building %1...", "Збірка %1…").arg(m_targetCommit));
        launchConfigure();
        break;
    }

    case Step::ConfigureCmake: {
        setState(State::Building, trText("Compiling...", "Компіляція…"));
        const int jobs = std::max(1, QThread::idealThreadCount());
        runCommand(Step::BuildNinja,
                   QStringLiteral("cmake"),
                   {QStringLiteral("--build"), QStringLiteral("build"),
                    QStringLiteral("-j%1").arg(jobs)},
                   m_repoDir);
        break;
    }

    case Step::BuildNinja: {
        setState(State::Installing, trText("Installing...", "Встановлення…"));
        runCommand(Step::InstallCmake,
                   QStringLiteral("cmake"),
                   {QStringLiteral("--install"), QStringLiteral("build")},
                   m_repoDir);
        break;
    }

    case Step::InstallCmake: {
        finalizeAndRestart();
        break;
    }

    case Step::WinCheckRelease: {
#ifdef Q_OS_WIN
        const QString line = QString::fromUtf8(out).trimmed();
        const QStringList parts = line.split(QLatin1Char('\t'));
        const QString latestTag = parts.value(0).trimmed();
        const QString assetUrl = parts.value(1).trimmed();
        const QString htmlUrl = parts.value(2).trimmed();
        if (latestTag.isEmpty()) {
            fail(trText("Failed to retrieve release information", "Не вдалося отримати інформацію про реліз"));
            return;
        }
        if (compareSemVer(latestTag, currentVersion()) <= 0) {
            m_step = Step::None;
            const QString msg = trText("You are up to date (%1)", "У вас актуальна версія (%1)").arg(latestTag);
            setState(State::UpToDate, msg);
            emit finished(true, msg);
            return;
        }
        if (assetUrl.isEmpty()) {
            m_step = Step::None;
            if (!htmlUrl.isEmpty()) {
                QDesktopServices::openUrl(QUrl(htmlUrl));
            }
            const QString msg = trText("%1 is available — opened GitHub Releases",
                                       "Доступна %1 — відкрито GitHub Releases").arg(latestTag);
            setState(State::UpToDate, msg);
            emit finished(true, msg);
            return;
        }

        m_winTargetTag = latestTag;
        m_winStagingDir = QDir::tempPath() + QStringLiteral("/BatteryWidget-update");
        QDir().mkpath(m_winStagingDir);
        const QString zipPath = QDir::toNativeSeparators(m_winStagingDir + QStringLiteral("/update.zip"));
        const QString extDir = QDir::toNativeSeparators(m_winStagingDir + QStringLiteral("/extracted"));

        setState(State::Downloading, trText("Downloading %1...", "Завантаження %1…").arg(latestTag));
        const QString ps = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
        const QString dlScript = QStringLiteral(
            "$ErrorActionPreference='Stop';"
            "[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
            "$zip='%1'; $ext='%2';"
            "if(Test-Path $ext){Remove-Item -Recurse -Force $ext};"
            "Invoke-WebRequest -Uri '%3' -OutFile $zip -Headers @{'User-Agent'='BatteryWidget'};"
            "Expand-Archive -Path $zip -DestinationPath $ext -Force")
            .arg(QString(zipPath).replace(QLatin1Char('\''), QLatin1String("''")),
                 QString(extDir).replace(QLatin1Char('\''), QLatin1String("''")),
                 QString(assetUrl).replace(QLatin1Char('\''), QLatin1String("''")));
        runCommand(Step::WinDownloadExtract,
                   ps,
                   {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                    QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                    QStringLiteral("-Command"), dlScript},
                   m_winStagingDir);
#endif
        break;
    }

    case Step::WinDownloadExtract: {
#ifdef Q_OS_WIN
        const QString extRoot = m_winStagingDir + QStringLiteral("/extracted");
        QString payloadDir = extRoot;
        if (!QFileInfo::exists(payloadDir + QStringLiteral("/battery-widget.exe"))) {
            const QStringList subDirs = QDir(extRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QString &sub : subDirs) {
                const QString cand = extRoot + QLatin1Char('/') + sub;
                if (QFileInfo::exists(cand + QStringLiteral("/battery-widget.exe"))) {
                    payloadDir = cand;
                    break;
                }
            }
        }
        if (!QFileInfo::exists(payloadDir + QStringLiteral("/battery-widget.exe"))) {
            fail(trText("Update archive does not contain battery-widget.exe",
                        "Архів оновлення не містить battery-widget.exe"));
            return;
        }

        const QString appDir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
        const QString srcDir = QDir::toNativeSeparators(payloadDir);
        const QString exePath = QDir::toNativeSeparators(
            QCoreApplication::applicationDirPath() + QStringLiteral("/battery-widget.exe"));
        const QString batPath = m_winStagingDir + QStringLiteral("/apply_update.cmd");
        const qint64 pid = QCoreApplication::applicationPid();

        QSaveFile bat(batPath);
        if (!bat.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            fail(trText("Failed to create update script", "Не вдалося створити скрипт оновлення"));
            return;
        }
        const QString scriptText = QStringLiteral(
            "@echo off\r\n"
            "setlocal\r\n"
            "for /L %%i in (1,1,30) do (\r\n"
            "  tasklist /FI \"PID eq %1\" 2>nul | find \"%1\" >nul\r\n"
            "  if errorlevel 1 goto copy_files\r\n"
            "  timeout /t 1 /nobreak >nul\r\n"
            ")\r\n"
            ":copy_files\r\n"
            "xcopy \"%2\\*\" \"%3\\\" /E /Y /I /Q >nul\r\n"
            "start \"\" \"%4\"\r\n")
            .arg(pid)
            .arg(srcDir, appDir, exePath);
        bat.write(scriptText.toUtf8());
        if (!bat.commit()) {
            fail(trText("Failed to write update script", "Не вдалося записати скрипт оновлення"));
            return;
        }

        const QString msg = trText("Updated to %1! Restarting...", "Оновлено до %1! Перезапуск…").arg(m_winTargetTag);
        m_step = Step::None;
        setState(State::Restarting, msg);
        emit finished(true, msg);

        QProcess::startDetached(QStringLiteral("cmd.exe"),
                                {QStringLiteral("/C"), QDir::toNativeSeparators(batPath)});
        QTimer::singleShot(150, qApp, &QCoreApplication::quit);
#endif
        break;
    }

    case Step::None:
        break;
    }
}

void AppUpdater::launchConfigure() {
    runCommand(Step::ConfigureCmake,
               QStringLiteral("cmake"),
               {QStringLiteral("-B"), QStringLiteral("build"),
                QStringLiteral("-G"), QStringLiteral("Ninja"),
                QStringLiteral("-DCMAKE_BUILD_TYPE=Release"),
                QStringLiteral("-DCMAKE_INSTALL_PREFIX=") + m_installPrefix},
               m_repoDir);
}

void AppUpdater::finalizeAndRestart() {
    // Refresh autostart desktop entry atomically only if autostart is currently enabled
    const QString desktopSrc = m_installPrefix + QStringLiteral("/share/applications/battery-widget.desktop");
    const QString autostartDst = AutostartManager::autostartFilePath();
    if (QFile::exists(desktopSrc) && AutostartManager::isEnabled(autostartDst)) {
        QFile in(desktopSrc);
        if (in.open(QIODevice::ReadOnly)) {
            QSaveFile out(autostartDst);
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(in.readAll());
                out.commit();
            }
        }
    }

    const QString installedBin = m_installPrefix + QStringLiteral("/bin/battery-widget");
    const QString msg = m_targetCommit.isEmpty()
                            ? trText("Updated! Restarting...", "Оновлено! Перезапуск…")
                            : trText("Updated to %1! Restarting...", "Оновлено до %1! Перезапуск…").arg(m_targetCommit);
    m_step = Step::None;
    setState(State::Restarting, msg);
    emit finished(true, msg);

    QProcess::startDetached(
        QStringLiteral("/bin/sh"),
        {QStringLiteral("-c"), QStringLiteral("sleep 0.5 && exec \"$1\""),
         QStringLiteral("--"), installedBin});

    QTimer::singleShot(150, qApp, &QCoreApplication::quit);
}

} // namespace bw
