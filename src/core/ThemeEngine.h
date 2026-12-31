#pragma once

#include "core/DeviceTypes.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QImage>
#include <QList>
#include <QObject>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QTimer>
#include <atomic>
#include <memory>

#ifdef Q_OS_WIN
class QAbstractNativeEventFilter;
#endif

namespace bw {

struct GradientPresetInfo {
    QString id;
    QString label;
    QColor color1;
    QColor color2;
};

struct WallpaperPalette {
    bool valid = false;
    bool isLight = false;
    double averageLuma = 0.2;
    QColor surfaceTint;
    QColor accent1;
    QColor accent2;
};

struct PlasmaWallpaperInfo {
    QString imagePath;
    QString displayLabel;
    int fillMode = 2;
    bool isLive = false;
};

class ThemeEngine : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool isLight READ isLight NOTIFY themeChanged)
    Q_PROPERTY(QString glassStyle READ glassStyle NOTIFY themeChanged)
    Q_PROPERTY(bool isLiquidGlass READ isLiquidGlass NOTIFY themeChanged)
    Q_PROPERTY(double refraction READ refraction NOTIFY themeChanged)
    Q_PROPERTY(QColor surfaceColor READ surfaceColor NOTIFY themeChanged)
    Q_PROPERTY(double glassOpacity READ glassOpacity NOTIFY themeChanged)
    Q_PROPERTY(QColor fgPrimary READ fgPrimary NOTIFY themeChanged)
    Q_PROPERTY(QColor fgSecondary READ fgSecondary NOTIFY themeChanged)
    Q_PROPERTY(QColor fgMuted READ fgMuted NOTIFY themeChanged)
    Q_PROPERTY(QColor chipBg READ chipBg NOTIFY themeChanged)
    Q_PROPERTY(QColor chipBorder READ chipBorder NOTIFY themeChanged)
    Q_PROPERTY(QColor ringTrackColor READ ringTrackColor NOTIFY themeChanged)
    Q_PROPERTY(QColor ringDefaultColor READ ringDefaultColor NOTIFY themeChanged)
    Q_PROPERTY(QColor ringWiredColor READ ringWiredColor NOTIFY themeChanged)
    Q_PROPERTY(QString iconTintHex READ iconTintHex NOTIFY themeChanged)
    Q_PROPERTY(QColor chargingColor READ chargingColor NOTIFY themeChanged)
    Q_PROPERTY(QColor chargingTextColor READ chargingTextColor NOTIFY themeChanged)
    Q_PROPERTY(bool borderGradientEnabled READ borderGradientEnabled NOTIFY themeChanged)
    Q_PROPERTY(double borderWidth READ borderWidth NOTIFY themeChanged)
    Q_PROPERTY(double borderOpacity READ borderOpacity NOTIFY themeChanged)
    Q_PROPERTY(double ambientTintOpacity READ ambientTintOpacity NOTIFY themeChanged)
    Q_PROPERTY(QColor borderColor1 READ borderColor1 NOTIFY themeChanged)
    Q_PROPERTY(QColor borderColor2 READ borderColor2 NOTIFY themeChanged)
    Q_PROPERTY(QColor neutralBorderColor READ neutralBorderColor NOTIFY themeChanged)
    Q_PROPERTY(QString wallpaperFileName READ wallpaperFileName NOTIFY themeChanged)
    Q_PROPERTY(QColor wallpaperColor1 READ wallpaperColor1 NOTIFY themeChanged)
    Q_PROPERTY(QColor wallpaperColor2 READ wallpaperColor2 NOTIFY themeChanged)
    Q_PROPERTY(bool wallpaperIsLight READ wallpaperIsLight NOTIFY themeChanged)
    Q_PROPERTY(bool isLiveWallpaper READ isLiveWallpaper NOTIFY themeChanged)
    Q_PROPERTY(int liveCaptureFps READ liveCaptureFps NOTIFY liveCaptureStatusChanged)
    Q_PROPERTY(QString liveCaptureStatus READ liveCaptureStatus NOTIFY liveCaptureStatusChanged)

public:
    explicit ThemeEngine(QObject *parent = nullptr);
    ~ThemeEngine() override;

    void setAppearance(const AppearanceConfig &cfg);
    AppearanceConfig appearance() const { return m_appearance; }

    void setScreenName(const QString &screenName);
    void setPerformanceSettings(int fpsLimit, bool paused, bool pauseOnFullscreen);
    void setWidgetVisible(bool visible);
    void setCardScreenRect(const QRect &screenCardRect, const QSize &screenSize, double dpr = 1.0);
    void requestLiveSnapshot();
    Q_INVOKABLE void refreshFromEnvironment();
    void ensureWallpaperLoaded();

    bool isLight() const { return m_isLight; }
    QString glassStyle() const { return m_appearance.glassStyle; }
    bool isLiquidGlass() const { return m_appearance.glassStyle == QLatin1String("liquid"); }
    double refraction() const { return m_appearance.refraction; }
    QColor surfaceColor() const { return m_surfaceColor; }
    double glassOpacity() const { return m_appearance.glassOpacity; }
    QColor fgPrimary() const { return m_fgPrimary; }
    QColor fgSecondary() const { return m_fgSecondary; }
    QColor fgMuted() const { return m_fgMuted; }
    QColor chipBg() const { return m_chipBg; }
    QColor chipBorder() const { return m_chipBorder; }
    QColor ringTrackColor() const { return m_ringTrackColor; }
    QColor ringDefaultColor() const { return m_ringDefaultColor; }
    QColor ringWiredColor() const { return m_ringWiredColor; }
    QString iconTintHex() const { return m_iconTintHex; }
    QColor chargingColor() const { return m_chargingColor; }
    QColor chargingTextColor() const { return m_chargingTextColor; }

    bool borderGradientEnabled() const { return m_appearance.borderStyle != QLatin1String("off"); }
    double borderWidth() const { return m_borderWidth; }
    double borderOpacity() const { return m_borderOpacity; }
    double ambientTintOpacity() const { return m_ambientTintOpacity; }
    QColor borderColor1() const { return m_borderColor1; }
    QColor borderColor2() const { return m_borderColor2; }
    QColor neutralBorderColor() const { return m_neutralBorderColor; }

    QString wallpaperPath() const { return m_wallpaperPath; }
    QString wallpaperFileName() const { return m_wallpaperFileName; }
    QColor wallpaperColor1() const { return m_wallpaperPalette.accent1; }
    QColor wallpaperColor2() const { return m_wallpaperPalette.accent2; }
    bool wallpaperIsLight() const { return m_wallpaperPalette.isLight; }
    bool hasWallpaper() const { return m_wallpaperPalette.valid; }
    bool isLiveWallpaper() const { return m_isLiveWallpaper; }
    const QImage &wallpaperBackdrop() const { return m_wallpaperBackdrop; }
    QRectF backdropSourceRect() const { return m_backdropSourceRect; }
    int wallpaperFillMode() const { return m_wallpaperFillMode; }
    quint64 wallpaperRevision() const { return m_wallpaperRevision; }
    int liveCaptureFps() const { return m_liveCaptureFps; }
    QString liveCaptureStatus() const { return m_liveCaptureStatus; }
    bool liveWallpaperPaused() const { return m_liveWallpaperPaused; }
    int liveWallpaperFpsLimit() const { return m_liveWallpaperFpsLimit; }
    bool pauseLiveOnFullscreen() const { return m_pauseLiveOnFullscreen; }

    QColor systemAccent1() const { return m_systemAccent1; }
    QColor systemAccent2() const { return m_systemAccent2; }
    bool systemIsLight() const { return m_systemIsLight; }

    static QList<GradientPresetInfo> presets();
    static GradientPresetInfo findPreset(const QString &id);
    static WallpaperPalette extractWallpaperPalette(const QImage &image);
    static PlasmaWallpaperInfo parsePlasmaWallpaperInfo(const QString &appletsrcPath,
                                                        int screenIndex = -1);
    static QString parsePlasmaWallpaperFromConfig(const QString &appletsrcPath,
                                                  int screenIndex = -1,
                                                  int *outFillMode = nullptr);
    static QString parseWallpaperEngineProjectPreview(const QString &projectOrAssetPath,
                                                      QString *outTitle = nullptr);
    static QString parseWallpaperEngineConfig(const QString &configJsonPath,
                                              int monitorIndex = 0,
                                              const QString &userName = {},
                                              QString *outTitle = nullptr);
    static bool isBackdropSignificantlyDifferent(const QImage &a, const QImage &b);
    static int mapWindowsWallpaperStyle(const QString &wallpaperStyle,
                                        const QString &tileWallpaper);
    static int computeEffectiveFps(int fpsLimit, double monitorRefreshHz);
    static QRect computePaddedCropRect(const QRect &cardRect, const QRect &monitorRect, int padPx = 28);
    static QRect scaleRectForDpr(const QRect &logicalRect, double dpr);
    static QRectF unscaleRectForDpr(const QRectF &physRect, double dpr);

signals:
    void themeChanged();
    void backdropChanged();
    void liveCaptureStatusChanged();

private:
    void setupConfigWatcher();
    void readSystemTheme();
    void readWallpaper(bool keepBackdrop);
    void recomputeResolvedColors();
    void updateLiveCaptureStatusSummary();
    double resolveMonitorRefreshHz() const;
    QString detectWallpaperPath(int *outFillMode = nullptr) const;
    bool needsWallpaperBackdrop() const;
#ifdef Q_OS_WIN
    class LiveWallpaperWorker;
    void syncLiveWorkerConfig(bool requestSnapshot = false, bool invalidateDiscovery = false);
    void consumePendingLiveFrame();
    bool tryReadWindowsLiveWallpaper(bool keepBackdrop, bool allowWhenOccluded, bool fromPollTimer);
#endif

    AppearanceConfig m_appearance;
    QString m_screenName;
    int m_liveWallpaperFpsLimit = 0;
    bool m_liveWallpaperPaused = false;
    bool m_pauseLiveOnFullscreen = true;
    bool m_widgetVisible = true;
    QRect m_cardScreenRect;
    QSize m_cardScreenSize;
    double m_cardScreenDpr = 1.0;
    QRectF m_backdropSourceRect;
    int m_liveCaptureFps = 0;
    QString m_liveCaptureStatus;

    QFileSystemWatcher m_watcher;
    QTimer m_reloadDebounce;
#ifdef Q_OS_WIN
    std::unique_ptr<QAbstractNativeEventFilter> m_winThemeFilter;
    std::unique_ptr<LiveWallpaperWorker> m_liveWorker;
    QElapsedTimer m_lastPaletteRefresh;
    bool m_winLiveActive = false;
#endif

    // System probe state
    bool m_systemIsLight = false;
    QColor m_systemWindowColor = QColor(0x20, 0x23, 0x26);
    QColor m_systemTextColor = QColor(0xfc, 0xfc, 0xfc);
    QColor m_systemAccent1 = QColor(0x62, 0xb8, 0x7e);
    QColor m_systemAccent2 = QColor(0x8a, 0xd3, 0xa2);

    // Wallpaper probe state
    QString m_wallpaperPath;
    QString m_wallpaperFileName;
    WallpaperPalette m_wallpaperPalette;
    QImage m_wallpaperBackdrop;
    int m_wallpaperFillMode = 2; // KDE Plasma FillMode: 2 = KeepAspectRatioByExpanding
    quint64 m_wallpaperRevision = 0;
    bool m_isLiveWallpaper = false;

    // Resolved active theme properties
    bool m_isLight = false;
    QColor m_surfaceColor = QColor(0x20, 0x23, 0x26);
    QColor m_fgPrimary = QColor(252, 252, 252, 235);
    QColor m_fgSecondary = QColor(252, 252, 252, 145);
    QColor m_fgMuted = QColor(252, 252, 252, 198);
    QColor m_chipBg = QColor(255, 255, 255, 16);
    QColor m_chipBorder = QColor(255, 255, 255, 24);
    QColor m_ringTrackColor = QColor(255, 255, 255, 26);
    QColor m_ringDefaultColor = QColor(0xd9, 0xdd, 0xe3);
    QColor m_ringWiredColor = QColor(0xd9, 0xdd, 0xe3);
    QString m_iconTintHex = QStringLiteral("ffffff");
    QColor m_chargingColor = QColor(0x62, 0xb8, 0x7e);
    QColor m_chargingTextColor = QColor(0xd8, 0xf2, 0xe0);

    double m_borderWidth = 1.25;
    double m_borderOpacity = 0.62;
    double m_ambientTintOpacity = 0.08;
    QColor m_borderColor1 = QColor(0x62, 0xb8, 0x7e);
    QColor m_borderColor2 = QColor(0x8a, 0xd3, 0xa2);
    QColor m_neutralBorderColor = QColor(255, 255, 255, 28);
};

} // namespace bw
