#include "core/AppUpdater.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

class TestAppUpdater : public QObject {
    Q_OBJECT

private slots:
    void resolveInstallPrefixDetectsUserBin() {
        const QString homeBin = QDir::homePath() + QStringLiteral("/.local/bin");
        QCOMPARE(bw::AppUpdater::resolveInstallPrefix(homeBin),
                 QDir::homePath() + QStringLiteral("/.local"));
    }

    void resolveInstallPrefixFallsBackForBuildDir() {
        QCOMPARE(bw::AppUpdater::resolveInstallPrefix(QStringLiteral("/tmp/BatteryWidget/build")),
                 QDir::homePath() + QStringLiteral("/.local"));
    }

    void resolveRepoDirPrefersValidSourceRepo() {
        QTemporaryDir srcTmp;
        QVERIFY(srcTmp.isValid());
        QVERIFY(QDir(srcTmp.path()).mkdir(QStringLiteral(".git")));
        QFile cm(srcTmp.path() + QStringLiteral("/CMakeLists.txt"));
        QVERIFY(cm.open(QIODevice::WriteOnly));
        cm.close();

        const QString fallback = QStringLiteral("/tmp/bw-cache-src");
        QCOMPARE(bw::AppUpdater::resolveRepoDir(srcTmp.path(), fallback),
                 QDir(srcTmp.path()).absolutePath());
    }

    void resolveRepoDirFallsBackWhenSourceMissing() {
        const QString fallback = QStringLiteral("/tmp/bw-cache-src");
        QCOMPARE(bw::AppUpdater::resolveRepoDir(QStringLiteral("/nonexistent/path/bw"), fallback),
                 fallback);
    }

    void currentCommitAndRepoUrlNonEmpty() {
        QVERIFY(!bw::AppUpdater::currentCommit().isEmpty());
        QVERIFY(bw::AppUpdater::repositoryUrl().contains(QStringLiteral("BatteryWidget")));
    }
};

QTEST_MAIN(TestAppUpdater)
#include "test_app_updater.moc"
