#pragma once

#include <QObject>
#include <QProcess>
#include <QString>

#include <memory>

namespace bw {

class AppUpdater : public QObject {
    Q_OBJECT
public:
    enum class State {
        Idle,
        Checking,
        Downloading,
        Building,
        Installing,
        UpToDate,
        Restarting,
        Failed,
    };
    Q_ENUM(State)

    explicit AppUpdater(QObject *parent = nullptr);
    ~AppUpdater() override;

    State state() const { return m_state; }
    bool isRunning() const;

    static QString currentCommit();
    static QString currentVersion();
    static int compareSemVer(const QString &a, const QString &b);
    static QString repositoryUrl();
    static QString defaultCacheRepoDir();
    static QString resolveInstallPrefix(const QString &appDirPath);
    static QString resolveRepoDir(const QString &compiledSourceDir,
                                  const QString &fallbackCacheDir);

    void startUpdate();

signals:
    void stateChanged(bw::AppUpdater::State state, const QString &message);
    void finished(bool ok, const QString &message);

private:
    enum class Step {
        None,
        CheckDirty,
        CloneCache,
        FetchOrigin,
        CompareCommits,
        PullFastForward,
        ConfigureCmake,
        BuildNinja,
        InstallCmake,
        WinCheckRelease,
        WinDownloadExtract,
    };

    void setState(State state, const QString &message);
    void fail(const QString &reason);
    void runCommand(Step step, const QString &program, const QStringList &args, const QString &workDir);
    void onStepFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void launchConfigure();
    void finalizeAndRestart();
    static QString extractLastErrorLine(const QByteArray &stdErr, const QByteArray &stdOut);

    State m_state = State::Idle;
    Step m_step = Step::None;
    std::unique_ptr<QProcess> m_proc;

    QString m_repoDir;
    bool m_usingCacheRepo = false;
    QString m_installPrefix;
    QString m_targetCommit;
    QString m_winStagingDir;
    QString m_winTargetTag;
};

} // namespace bw
