#include "core/ConfigStore.h"
#include "core/ThemeEngine.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

class ThemeEngineTest : public QObject {
    Q_OBJECT

private slots:
    void testConfigStoreAppearanceRoundTrip() {
        QTemporaryDir dir;
        bw::ConfigStore store(dir.filePath(QStringLiteral("config.json")));

        bw::AppConfig cfg;
        cfg.minimalMode = true;
        cfg.appearance.themeMode = QStringLiteral("wallpaper");
        cfg.appearance.borderStyle = QStringLiteral("vivid");
        cfg.appearance.gradientSource = QStringLiteral("custom");
        cfg.appearance.gradientPreset = QStringLiteral("cyan");
        cfg.appearance.customColor1 = QStringLiteral("#ff5500");
        cfg.appearance.customColor2 = QStringLiteral("#00aaff");
        cfg.appearance.glassOpacity = 0.72;

        QVERIFY(store.saveAtomic(cfg));
        const bw::AppConfig loaded = store.load();
        QCOMPARE(loaded.appearance.themeMode, QStringLiteral("wallpaper"));
        QCOMPARE(loaded.appearance.borderStyle, QStringLiteral("vivid"));
        QCOMPARE(loaded.appearance.gradientSource, QStringLiteral("custom"));
        QCOMPARE(loaded.appearance.gradientPreset, QStringLiteral("cyan"));
        QCOMPARE(loaded.appearance.customColor1, QStringLiteral("#ff5500"));
        QCOMPARE(loaded.appearance.customColor2, QStringLiteral("#00aaff"));
        QVERIFY(qAbs(loaded.appearance.glassOpacity - 0.72) < 0.001);
    }

    void testWallpaperExtractionMonochromeDark() {
        // Simulate dark monochrome ASCII wallpaper
        QImage img(128, 128, QImage::Format_RGB32);
        img.fill(QColor(12, 14, 16));
        QPainter p(&img);
        p.fillRect(40, 20, 60, 80, QColor(120, 124, 130));
        p.end();

        const bw::WallpaperPalette pal = bw::ThemeEngine::extractWallpaperPalette(img);
        QVERIFY(pal.valid);
        QVERIFY(!pal.isLight);
        QVERIFY(pal.accent1.isValid());
        QVERIFY(pal.accent2.isValid());
        // Monochrome wallpaper should yield crisp low-saturation silver/graphite tones
        QVERIFY(pal.accent1.saturation() < 35);
    }

    void testWallpaperExtractionColorfulLight() {
        // Bright sky + warm sunset accents
        QImage img(128, 128, QImage::Format_RGB32);
        img.fill(QColor(232, 240, 248));
        QPainter p(&img);
        p.fillRect(0, 0, 128, 64, QColor(120, 190, 245));
        p.fillRect(0, 80, 128, 48, QColor(245, 160, 105));
        p.end();

        const bw::WallpaperPalette pal = bw::ThemeEngine::extractWallpaperPalette(img);
        QVERIFY(pal.valid);
        QVERIFY(pal.isLight);
        QVERIFY(pal.accent1.saturation() > 60);
        QVERIFY(pal.accent2.saturation() > 60);
    }

    void testParsePlasmaAppletsrcWallpaper() {
        QTemporaryDir dir;
        const QString imgPath = dir.filePath(QStringLiteral("my-wall.png"));
        QImage img(16, 16, QImage::Format_RGB32);
        img.fill(Qt::black);
        QVERIFY(img.save(imgPath));

        const QString rcPath = dir.filePath(QStringLiteral("plasma-org.kde.plasma.desktop-appletsrc"));
        QFile f(rcPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(QStringLiteral(
            "[Containments][67]\n"
            "lastScreen=0\n"
            "plugin=org.kde.plasma.folder\n"
            "[Containments][67][Wallpaper][org.kde.image][General]\n"
            "Image=file://%1\n").arg(imgPath).toUtf8());
        f.close();

        const QString parsed = bw::ThemeEngine::parsePlasmaWallpaperFromConfig(rcPath, 0);
        QCOMPARE(parsed, imgPath);
    }

    void testThemeEngineLightDarkAndCustomGradient() {
        bw::ThemeEngine engine;

        bw::AppearanceConfig lightCfg;
        lightCfg.themeMode = QStringLiteral("light");
        lightCfg.borderStyle = QStringLiteral("vivid");
        lightCfg.gradientSource = QStringLiteral("custom");
        lightCfg.customColor1 = QStringLiteral("#ff4488");
        lightCfg.customColor2 = QStringLiteral("#4488ff");
        lightCfg.glassOpacity = 0.78;
        engine.setAppearance(lightCfg);

        QVERIFY(engine.isLight());
        QCOMPARE(engine.iconTintHex(), QStringLiteral("1d232b"));
        QVERIFY(engine.borderGradientEnabled());
        QCOMPARE(engine.borderColor1(), QColor(0xff, 0x44, 0x88));
        QCOMPARE(engine.borderColor2(), QColor(0x44, 0x88, 0xff));
        QVERIFY(qAbs(engine.glassOpacity() - 0.78) < 0.001);

        bw::AppearanceConfig darkOff = lightCfg;
        darkOff.themeMode = QStringLiteral("dark");
        darkOff.borderStyle = QStringLiteral("off");
        engine.setAppearance(darkOff);

        QVERIFY(!engine.isLight());
        QCOMPARE(engine.iconTintHex(), QStringLiteral("ffffff"));
        QVERIFY(!engine.borderGradientEnabled());
    }
};

QTEST_MAIN(ThemeEngineTest)
#include "test_theme_engine.moc"
