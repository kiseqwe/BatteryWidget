#include "core/ThemeEngine.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QPalette>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTextStream>
#include <QUrl>
#include <algorithm>
#include <array>
#include <cmath>
#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <functional>
#include <windows.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace bw {

namespace {

double relativeLuma(const QColor &c) {
    return (0.2126 * c.redF()) + (0.7152 * c.greenF()) + (0.0722 * c.blueF());
}

#ifndef Q_OS_WIN
QColor parseRgbCsv(const QString &value) {
    const QStringList parts = value.split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (parts.size() < 3) {
        return {};
    }
    bool okR = false, okG = false, okB = false;
    const int r = parts[0].trimmed().toInt(&okR);
    const int g = parts[1].trimmed().toInt(&okG);
    const int b = parts[2].trimmed().toInt(&okB);
    if (!okR || !okG || !okB) {
        return {};
    }
    return QColor(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
}
#endif

QColor makeHarmoniousPartner(const QColor &base, bool lightSurface) {
    float h = 0.0f, s = 0.0f, l = 0.0f, a = 1.0f;
    base.getHslF(&h, &s, &l, &a);
    if (h < 0.0f || s < 0.08f) {
        // Monochrome accent: shift luminance nicely for a crisp metallic gradient
        const float targetL = lightSurface ? std::clamp(l + 0.18f, 0.35f, 0.68f)
                                           : std::clamp(l + 0.22f, 0.52f, 0.88f);
        return QColor::fromHslF(0.60f, 0.06f, targetL);
    }
    const float shiftedHue = std::fmod(h + 0.085f, 1.0f); // ~30 deg analogous shift
    const float partnerL = lightSurface ? std::clamp(l - 0.05f, 0.34f, 0.56f)
                                        : std::clamp(l + 0.10f, 0.54f, 0.78f);
    return QColor::fromHslF(shiftedHue, std::clamp(s * 0.95f, 0.32f, 0.82f), partnerL);
}

QColor normalizeAccentForSurface(const QColor &c, bool lightSurface) {
    float h = 0.0f, s = 0.0f, l = 0.0f, a = 1.0f;
    c.getHslF(&h, &s, &l, &a);
    if (h < 0.0f || s < 0.08f) {
        // Keep monochrome crisp instead of muddying it
        return lightSurface ? QColor(0x4b, 0x55, 0x63) : QColor(0x9a, 0xa3, 0xae);
    }
    const float clampedS = std::clamp(s, 0.35f, 0.80f);
    const float clampedL = lightSurface ? std::clamp(l, 0.36f, 0.54f)
                                        : std::clamp(l, 0.52f, 0.72f);
    return QColor::fromHslF(h, clampedS, clampedL);
}

QString resolveWallpaperFile(const QString &rawValue) {
    QString path = rawValue.trimmed();
    if (path.isEmpty()) {
        return {};
    }
    if (path.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        path = QUrl(path).toLocalFile();
    }
    QFileInfo fi(path);
    if (fi.isFile()) {
        return fi.absoluteFilePath();
    }
    if (fi.isDir()) {
        // KDE wallpaper package directory: look for contents/images/*
        QDir imgDir(fi.absoluteFilePath() + QStringLiteral("/contents/images"));
        if (!imgDir.exists()) {
            imgDir = QDir(fi.absoluteFilePath());
        }
        const QFileInfoList files = imgDir.entryInfoList(
            {QStringLiteral("*.png"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.webp")},
            QDir::Files, QDir::Size);
        if (!files.isEmpty()) {
            return files.first().absoluteFilePath(); // largest resolution first
        }
    }
    return {};
}

#ifdef Q_OS_WIN
class WinThemeChangeFilter : public QAbstractNativeEventFilter {
public:
    explicit WinThemeChangeFilter(std::function<void()> onChanged)
        : m_onChanged(std::move(onChanged)) {}

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *) override {
        if (eventType != QByteArrayLiteral("windows_generic_MSG") || !message) {
            return false;
        }
        const auto *msg = static_cast<const MSG *>(message);
        if (msg->message == WM_DWMCOLORIZATIONCOLORCHANGED) {
            if (m_onChanged) {
                m_onChanged();
            }
            return false;
        }
        if (msg->message == WM_SETTINGCHANGE) {
            bool relevant = (msg->wParam == SPI_SETDESKWALLPAPER);
            if (!relevant && msg->lParam) {
                const QString area = QString::fromWCharArray(reinterpret_cast<const wchar_t *>(msg->lParam));
                if (area.compare(QLatin1String("ImmersiveColorSet"), Qt::CaseInsensitive) == 0 ||
                    area.compare(QLatin1String("WindowsThemeElement"), Qt::CaseInsensitive) == 0) {
                    relevant = true;
                }
            }
            if (relevant && m_onChanged) {
                m_onChanged();
            }
        }
        return false;
    }

private:
    std::function<void()> m_onChanged;
};
#endif

} // namespace

ThemeEngine::ThemeEngine(QObject *parent) : QObject(parent) {
    m_reloadDebounce.setSingleShot(true);
    m_reloadDebounce.setInterval(250);
    connect(&m_reloadDebounce, &QTimer::timeout, this, &ThemeEngine::refreshFromEnvironment);

    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        // KDE writes configs via atomic rename; re-watch the path after save
        if (QFileInfo::exists(path) && !m_watcher.files().contains(path)) {
            m_watcher.addPath(path);
        }
        m_reloadDebounce.start();
    });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this]() {
        m_reloadDebounce.start();
    });

    if (auto *hints = QGuiApplication::styleHints()) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, &ThemeEngine::refreshFromEnvironment);
    }

#ifdef Q_OS_WIN
    if (auto *app = QCoreApplication::instance()) {
        m_winThemeFilter = std::make_unique<WinThemeChangeFilter>([this]() {
            m_reloadDebounce.start();
        });
        app->installNativeEventFilter(m_winThemeFilter.get());
    }
#endif

    setupConfigWatcher();
    refreshFromEnvironment();
}

ThemeEngine::~ThemeEngine() {
#ifdef Q_OS_WIN
    if (m_winThemeFilter) {
        if (auto *app = QCoreApplication::instance()) {
            app->removeNativeEventFilter(m_winThemeFilter.get());
        }
        m_winThemeFilter.reset();
    }
#endif
}

QList<GradientPresetInfo> ThemeEngine::presets() {
    return {
        {QStringLiteral("emerald"),  QStringLiteral("Смарагд"),  QColor(0x62, 0xb8, 0x7e), QColor(0x8a, 0xd3, 0xa2)},
        {QStringLiteral("graphite"), QStringLiteral("Монохром"), QColor(0x8c, 0x96, 0xa3), QColor(0xe2, 0xe7, 0xee)},
        {QStringLiteral("cyan"),     QStringLiteral("Крига"),    QColor(0x38, 0xbd, 0xf8), QColor(0x81, 0x8c, 0xf8)},
        {QStringLiteral("indigo"),   QStringLiteral("Індіго"),   QColor(0x81, 0x8c, 0xf8), QColor(0xc0, 0x84, 0xfc)},
        {QStringLiteral("amber"),    QStringLiteral("Бурштин"),  QColor(0xf5, 0x9e, 0x0b), QColor(0xfb, 0x71, 0x85)},
        {QStringLiteral("rose"),     QStringLiteral("Рубін"),    QColor(0xf4, 0x3f, 0x5e), QColor(0xfb, 0x92, 0x3c)},
        {QStringLiteral("aurora"),   QStringLiteral("Аврора"),   QColor(0x34, 0xd3, 0x99), QColor(0x38, 0xbd, 0xf8)},
    };
}

GradientPresetInfo ThemeEngine::findPreset(const QString &id) {
    const QList<GradientPresetInfo> list = presets();
    for (const auto &p : list) {
        if (p.id == id) {
            return p;
        }
    }
    return list.first();
}

bool ThemeEngine::needsWallpaperBackdrop() const {
    return isLiquidGlass() && m_appearance.refraction > 0.01;
}

void ThemeEngine::setAppearance(const AppearanceConfig &cfg) {
    if (m_appearance == cfg) {
        return;
    }
    const bool wantPalette =
        cfg.themeMode == QLatin1String("wallpaper") || cfg.gradientSource == QLatin1String("wallpaper");
    const bool wantBackdrop =
        cfg.glassStyle == QLatin1String("liquid") && cfg.refraction > 0.01;

    m_appearance = cfg;

    if (wantBackdrop && m_wallpaperBackdrop.isNull()) {
        readWallpaper(true);
    } else if (!wantBackdrop && !m_wallpaperBackdrop.isNull()) {
        m_wallpaperBackdrop = QImage();
        ++m_wallpaperRevision;
#ifdef __GLIBC__
        ::malloc_trim(0);
#endif
        if (wantPalette && !m_wallpaperPalette.valid) {
            readWallpaper(false);
        }
    } else if (wantPalette && !m_wallpaperPalette.valid) {
        readWallpaper(wantBackdrop);
    }

    recomputeResolvedColors();
    emit themeChanged();
}

void ThemeEngine::setScreenName(const QString &screenName) {
    if (m_screenName == screenName) {
        return;
    }
    m_screenName = screenName;
    refreshFromEnvironment();
}

void ThemeEngine::setupConfigWatcher() {
#ifdef Q_OS_WIN
    const QString appData = qEnvironmentVariable("APPDATA");
    if (!appData.isEmpty()) {
        const QString themesDir = appData + QStringLiteral("\\Microsoft\\Windows\\Themes");
        if (QDir(themesDir).exists() && !m_watcher.directories().contains(themesDir)) {
            m_watcher.addPath(themesDir);
        }
    }
#else
    const QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (cfgDir.isEmpty()) {
        return;
    }
    const QString kdeGlobals = cfgDir + QStringLiteral("/kdeglobals");
    const QString plasmaApplets = cfgDir + QStringLiteral("/plasma-org.kde.plasma.desktop-appletsrc");
    if (QFileInfo::exists(kdeGlobals)) {
        m_watcher.addPath(kdeGlobals);
    }
    if (QFileInfo::exists(plasmaApplets)) {
        m_watcher.addPath(plasmaApplets);
    }
#endif
}

void ThemeEngine::refreshFromEnvironment() {
    setupConfigWatcher();
    readSystemTheme();
    const bool wantPalette =
        m_appearance.themeMode == QLatin1String("wallpaper") ||
        m_appearance.gradientSource == QLatin1String("wallpaper");
    const bool wantBackdrop = needsWallpaperBackdrop();
    if (wantPalette || wantBackdrop) {
        readWallpaper(wantBackdrop);
    } else {
        // Invalidate stale wallpaper cache when switching/updating environment without decoding an image
        m_wallpaperPalette = WallpaperPalette{};
        if (!m_wallpaperBackdrop.isNull()) {
            m_wallpaperBackdrop = QImage();
            ++m_wallpaperRevision;
#ifdef __GLIBC__
            ::malloc_trim(0);
#endif
        }
    }
    recomputeResolvedColors();
    emit themeChanged();
}

void ThemeEngine::ensureWallpaperLoaded() {
    const bool wantBackdrop = needsWallpaperBackdrop();
    if (!m_wallpaperPalette.valid || (wantBackdrop && m_wallpaperBackdrop.isNull())) {
        readWallpaper(wantBackdrop);
        recomputeResolvedColors();
        emit themeChanged();
    }
}

void ThemeEngine::readSystemTheme() {
    const QPalette pal = QGuiApplication::palette();
    m_systemWindowColor = pal.color(QPalette::Window);
    m_systemTextColor = pal.color(QPalette::WindowText);
    m_systemIsLight = relativeLuma(m_systemWindowColor) >= 0.50;

    if (auto *hints = QGuiApplication::styleHints()) {
        const Qt::ColorScheme scheme = hints->colorScheme();
        if (scheme == Qt::ColorScheme::Light) {
            m_systemIsLight = true;
        } else if (scheme == Qt::ColorScheme::Dark) {
            m_systemIsLight = false;
        }
    }

    QColor accent = pal.color(QPalette::Highlight);
    QColor customAccent;

#ifdef Q_OS_WIN
    {
        const QSettings personalize(
            QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
            QSettings::NativeFormat);
        if (personalize.contains(QStringLiteral("AppsUseLightTheme"))) {
            m_systemIsLight = personalize.value(QStringLiteral("AppsUseLightTheme")).toInt() != 0;
        } else if (personalize.contains(QStringLiteral("SystemUsesLightTheme"))) {
            m_systemIsLight = personalize.value(QStringLiteral("SystemUsesLightTheme")).toInt() != 0;
        }
        m_systemWindowColor = m_systemIsLight ? QColor(0xf3, 0xf5, 0xf8) : QColor(0x1f, 0x22, 0x26);
        m_systemTextColor = m_systemIsLight ? QColor(0x1b, 0x20, 0x27) : QColor(0xfc, 0xfc, 0xfc);

        const QSettings dwm(
            QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\DWM"),
            QSettings::NativeFormat);
        if (dwm.contains(QStringLiteral("AccentColor"))) {
            // Windows DWM AccentColor is stored as ABGR DWORD
            const quint32 abgr = dwm.value(QStringLiteral("AccentColor")).toUInt();
            customAccent = QColor(static_cast<int>(abgr & 0xFFu),
                                  static_cast<int>((abgr >> 8) & 0xFFu),
                                  static_cast<int>((abgr >> 16) & 0xFFu));
        } else if (dwm.contains(QStringLiteral("ColorizationColor"))) {
            const quint32 argb = dwm.value(QStringLiteral("ColorizationColor")).toUInt();
            customAccent = QColor(static_cast<int>((argb >> 16) & 0xFFu),
                                  static_cast<int>((argb >> 8) & 0xFFu),
                                  static_cast<int>(argb & 0xFFu));
        }
    }
#else
    // Parse KDE kdeglobals for authoritative Window/Foreground/AccentColor values
    const QString kdeGlobals =
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/kdeglobals");
    QFile f(kdeGlobals);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream ts(&f);
        QString section;
        while (!ts.atEnd()) {
            const QString line = ts.readLine().trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
                continue;
            }
            if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
                section = line.mid(1, line.size() - 2);
                continue;
            }
            const int eq = line.indexOf(QLatin1Char('='));
            if (eq <= 0) {
                continue;
            }
            const QString key = line.left(eq).trimmed();
            const QString val = line.mid(eq + 1).trimmed();

            if (section == QLatin1String("Colors:Window")) {
                if (key == QLatin1String("BackgroundNormal")) {
                    const QColor c = parseRgbCsv(val);
                    if (c.isValid()) {
                        m_systemWindowColor = c;
                        m_systemIsLight = relativeLuma(c) >= 0.50;
                    }
                } else if (key == QLatin1String("ForegroundNormal")) {
                    const QColor c = parseRgbCsv(val);
                    if (c.isValid()) {
                        m_systemTextColor = c;
                    }
                }
            } else if (section == QLatin1String("Colors:Selection") &&
                       key == QLatin1String("BackgroundNormal")) {
                const QColor c = parseRgbCsv(val);
                if (c.isValid()) {
                    accent = c;
                }
            } else if (section == QLatin1String("General") &&
                       key == QLatin1String("AccentColor")) {
                const QColor c = parseRgbCsv(val);
                if (c.isValid()) {
                    customAccent = c;
                }
            }
        }
    }
#endif

    const QColor chosenAccent = customAccent.isValid() ? customAccent : accent;
    m_systemAccent1 = normalizeAccentForSurface(chosenAccent, m_systemIsLight);
    m_systemAccent2 = makeHarmoniousPartner(m_systemAccent1, m_systemIsLight);
}

QString ThemeEngine::parsePlasmaWallpaperFromConfig(const QString &appletsrcPath,
                                                    int screenIndex,
                                                    int *outFillMode) {
    if (outFillMode) {
        *outFillMode = 2; // KDE Plasma default: KeepAspectRatioByExpanding (Scaled and Cropped)
    }
    QFile f(appletsrcPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }

    struct ContainmentInfo {
        int lastScreen = -1;
        int fillMode = 2;
        QString plugin;
        QString imageRaw;
    };
    QMap<int, ContainmentInfo> containments;

    static const QRegularExpression reContainment(QStringLiteral(R"(^\[Containments\]\[(\d+)\]$)"));
    static const QRegularExpression reWallpaper(
        QStringLiteral(R"(^\[Containments\]\[(\d+)\]\[Wallpaper\]\[[^\]]+\]\[General\]$)"));

    QTextStream ts(&f);
    int curId = -1;
    bool inWallpaperSection = false;

    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('['))) {
            curId = -1;
            inWallpaperSection = false;
            if (auto m = reContainment.match(line); m.hasMatch()) {
                curId = m.captured(1).toInt();
            } else if (auto mw = reWallpaper.match(line); mw.hasMatch()) {
                curId = mw.captured(1).toInt();
                inWallpaperSection = true;
            }
            continue;
        }
        if (curId < 0) {
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            continue;
        }
        const QString key = line.left(eq).trimmed();
        const QString val = line.mid(eq + 1).trimmed();

        if (!inWallpaperSection) {
            if (key == QLatin1String("lastScreen")) {
                containments[curId].lastScreen = val.toInt();
            } else if (key == QLatin1String("plugin")) {
                containments[curId].plugin = val;
            }
        } else {
            if (key == QLatin1String("Image")) {
                containments[curId].imageRaw = val;
            } else if (key == QLatin1String("FillMode")) {
                bool ok = false;
                const int fm = val.toInt(&ok);
                if (ok) {
                    containments[curId].fillMode = fm;
                }
            }
        }
    }

    auto isDesktopContainment = [](const ContainmentInfo &c) {
        return !c.imageRaw.isEmpty() &&
               (c.plugin.isEmpty() || c.plugin.contains(QLatin1String("desktop"), Qt::CaseInsensitive) ||
                c.plugin.contains(QLatin1String("folder"), Qt::CaseInsensitive));
    };

    // 1. Exact screen match (prefer highest containment id if multiple exist)
    QString bestMatch;
    int bestFill = 2;
    if (screenIndex >= 0) {
        for (auto it = containments.constBegin(); it != containments.constEnd(); ++it) {
            if (it->lastScreen == screenIndex && isDesktopContainment(*it)) {
                const QString resolved = resolveWallpaperFile(it->imageRaw);
                if (!resolved.isEmpty()) {
                    bestMatch = resolved;
                    bestFill = it->fillMode;
                }
            }
        }
        if (!bestMatch.isEmpty()) {
            if (outFillMode) {
                *outFillMode = bestFill;
            }
            return bestMatch;
        }
    }

    // 2. Fallback: active desktop containment with screen >= 0, preferring user images over /usr/share/wallpapers
    QString anyDesktop;
    int anyFill = 2;
    QString userCustom;
    int userFill = 2;
    for (auto it = containments.constBegin(); it != containments.constEnd(); ++it) {
        if (!isDesktopContainment(*it)) {
            continue;
        }
        const QString resolved = resolveWallpaperFile(it->imageRaw);
        if (resolved.isEmpty()) {
            continue;
        }
        if (it->lastScreen >= 0) {
            anyDesktop = resolved;
            anyFill = it->fillMode;
            if (!resolved.startsWith(QLatin1String("/usr/share/"))) {
                userCustom = resolved;
                userFill = it->fillMode;
            }
        } else if (anyDesktop.isEmpty()) {
            anyDesktop = resolved;
            anyFill = it->fillMode;
        }
    }
    if (!userCustom.isEmpty()) {
        if (outFillMode) {
            *outFillMode = userFill;
        }
        return userCustom;
    }
    if (outFillMode) {
        *outFillMode = anyFill;
    }
    return anyDesktop;
}

int ThemeEngine::mapWindowsWallpaperStyle(const QString &wallpaperStyle,
                                          const QString &tileWallpaper) {
    const QString style = wallpaperStyle.trimmed();
    const bool tiled = (tileWallpaper.trimmed() == QLatin1String("1"));
    if (style == QLatin1String("10") || style == QLatin1String("22")) {
        return 2; // Fill / Span -> KeepAspectRatioByExpanding
    }
    if (style == QLatin1String("6")) {
        return 1; // Fit -> KeepAspectRatio
    }
    if (style == QLatin1String("2")) {
        return 0; // Stretch -> IgnoreAspectRatio
    }
    if (style == QLatin1String("0")) {
        return tiled ? 3 : 6; // Tile (3) vs Center (6)
    }
    return 2;
}

QString ThemeEngine::detectWallpaperPath(int *outFillMode) const {
    if (outFillMode) {
        *outFillMode = 2;
    }
#ifdef Q_OS_WIN
    {
        const QSettings desktopCfg(
            QStringLiteral("HKEY_CURRENT_USER\\Control Panel\\Desktop"),
            QSettings::NativeFormat);
        if (outFillMode) {
            *outFillMode = mapWindowsWallpaperStyle(
                desktopCfg.value(QStringLiteral("WallpaperStyle"), QStringLiteral("10")).toString(),
                desktopCfg.value(QStringLiteral("TileWallpaper"), QStringLiteral("0")).toString());
        }

        wchar_t wpBuf[MAX_PATH * 2]{};
        if (SystemParametersInfoW(SPI_GETDESKWALLPAPER, static_cast<UINT>(std::size(wpBuf)), wpBuf, 0)) {
            const QString wpPath = QString::fromWCharArray(wpBuf).trimmed();
            if (!wpPath.isEmpty() && QFileInfo::exists(wpPath)) {
                return wpPath;
            }
        }

        // Fallback: Windows cached TranscodedWallpaper (covers Spotlight, Slideshow, deleted source)
        const QString appData = qEnvironmentVariable("APPDATA");
        if (!appData.isEmpty()) {
            const QString transcoded = appData + QStringLiteral("\\Microsoft\\Windows\\Themes\\TranscodedWallpaper");
            if (QFileInfo::exists(transcoded)) {
                return transcoded;
            }
        }
        return {};
    }
#else
    const QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (cfgDir.isEmpty()) {
        return {};
    }

    // Determine target screen index for KDE Plasma lastScreen matching
    int screenIdx = 0;
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (!m_screenName.isEmpty()) {
        for (int i = 0; i < screens.size(); ++i) {
            if (screens[i]->name() == m_screenName) {
                screenIdx = i;
                break;
            }
        }
    }

    const QString plasmaRc = cfgDir + QStringLiteral("/plasma-org.kde.plasma.desktop-appletsrc");
    if (QFileInfo::exists(plasmaRc)) {
        const QString p = parsePlasmaWallpaperFromConfig(plasmaRc, screenIdx, outFillMode);
        if (!p.isEmpty()) {
            return p;
        }
    }

    // Fallback: nitrogen (~/.config/nitrogen/bg-saved.cfg)
    const QString nitrogenCfg = cfgDir + QStringLiteral("/nitrogen/bg-saved.cfg");
    QFile nf(nitrogenCfg);
    if (nf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream ts(&nf);
        while (!ts.atEnd()) {
            const QString line = ts.readLine().trimmed();
            if (line.startsWith(QLatin1String("file="))) {
                const QString resolved = resolveWallpaperFile(line.mid(5));
                if (!resolved.isEmpty()) {
                    return resolved;
                }
            }
        }
    }

    return {};
#endif
}

WallpaperPalette ThemeEngine::extractWallpaperPalette(const QImage &image) {
    WallpaperPalette pal;
    if (image.isNull()) {
        return pal;
    }

    const QImage small = image.scaled(96, 96, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGB32);
    if (small.isNull()) {
        return pal;
    }

    constexpr int kBins = 24; // 15 deg per hue bucket
    struct Bin {
        double weight = 0.0;
        double sumR = 0.0;
        double sumG = 0.0;
        double sumB = 0.0;
    };
    std::array<Bin, kBins> bins{};

    double totalR = 0.0, totalG = 0.0, totalB = 0.0;
    double totalLuma = 0.0;
    double totalChromaWeight = 0.0;
    const int pixelCount = small.width() * small.height();

    for (int y = 0; y < small.height(); ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(small.constScanLine(y));
        for (int x = 0; x < small.width(); ++x) {
            const QColor c(row[x]);
            const double r = c.redF();
            const double g = c.greenF();
            const double b = c.blueF();
            totalR += r;
            totalG += g;
            totalB += b;
            totalLuma += relativeLuma(c);

            float h = 0.0f, s = 0.0f, l = 0.0f, a = 1.0f;
            c.getHslF(&h, &s, &l, &a);
            if (h >= 0.0f && s > 0.12f && l > 0.08f && l < 0.92f) {
                // Favor saturated, mid-lightness colors for tasteful accents
                const double midWeight = 1.0 - std::abs(double(l) - 0.52) * 1.4;
                const double w = double(s) * double(s) * std::max(0.15, midWeight);
                const int idx = std::clamp(static_cast<int>(h * kBins), 0, kBins - 1);
                bins[idx].weight += w;
                bins[idx].sumR += r * w;
                bins[idx].sumG += g * w;
                bins[idx].sumB += b * w;
                totalChromaWeight += w;
            }
        }
    }

    if (pixelCount <= 0) {
        return pal;
    }

    pal.valid = true;
    pal.averageLuma = totalLuma / pixelCount;
    pal.isLight = pal.averageLuma >= 0.56;

    const double avgR = totalR / pixelCount;
    const double avgG = totalG / pixelCount;
    const double avgB = totalB / pixelCount;

    // Subtle glass surface tinted gently toward the wallpaper average
    const QColor avgColor = QColor::fromRgbF(avgR, avgG, avgB);
    float ah = 0.0f, as = 0.0f, al = 0.0f, aa = 1.0f;
    avgColor.getHslF(&ah, &as, &al, &aa);
    if (ah < 0.0f || as < 0.08f) {
        pal.surfaceTint = pal.isLight ? QColor(0xf2, 0xf4, 0xf7) : QColor(0x1e, 0x21, 0x24);
    } else {
        pal.surfaceTint = pal.isLight
            ? QColor::fromHslF(ah, std::min(as * 0.25f, 0.18f), 0.95f)
            : QColor::fromHslF(ah, std::min(as * 0.35f, 0.24f), 0.13f);
    }

    // Check if the wallpaper is essentially monochrome / grayscale
    const double chromaDensity = totalChromaWeight / pixelCount;
    if (chromaDensity < 0.012) {
        if (pal.isLight) {
            pal.accent1 = QColor(0x4b, 0x55, 0x63);
            pal.accent2 = QColor(0x8a, 0x94, 0xa3);
        } else {
            pal.accent1 = QColor(0x8e, 0x97, 0xa4);
            pal.accent2 = QColor(0xe2, 0xe7, 0xee);
        }
        return pal;
    }

    // Find primary hue bucket
    int best1 = 0;
    for (int i = 1; i < kBins; ++i) {
        if (bins[i].weight > bins[best1].weight) {
            best1 = i;
        }
    }

    auto binColor = [&](int idx) -> QColor {
        if (bins[idx].weight <= 1e-6) {
            return QColor(0x62, 0xb8, 0x7e);
        }
        return QColor::fromRgbF(
            std::clamp(bins[idx].sumR / bins[idx].weight, 0.0, 1.0),
            std::clamp(bins[idx].sumG / bins[idx].weight, 0.0, 1.0),
            std::clamp(bins[idx].sumB / bins[idx].weight, 0.0, 1.0));
    };

    const QColor raw1 = binColor(best1);
    pal.accent1 = normalizeAccentForSurface(raw1, pal.isLight);

    // Find a secondary hue bucket at least 3 buckets (~45 deg) away with meaningful weight
    int best2 = -1;
    double best2Weight = bins[best1].weight * 0.14;
    for (int i = 0; i < kBins; ++i) {
        const int dist = std::min(std::abs(i - best1), kBins - std::abs(i - best1));
        if (dist >= 3 && bins[i].weight > best2Weight) {
            best2 = i;
            best2Weight = bins[i].weight;
        }
    }

    if (best2 >= 0) {
        pal.accent2 = normalizeAccentForSurface(binColor(best2), pal.isLight);
    } else {
        pal.accent2 = makeHarmoniousPartner(pal.accent1, pal.isLight);
    }

    return pal;
}

void ThemeEngine::readWallpaper(bool keepBackdrop) {
    int fillMode = 2;
    const QString path = detectWallpaperPath(&fillMode);
    if (path.isEmpty()) {
        m_wallpaperPath.clear();
        m_wallpaperFileName.clear();
        m_wallpaperPalette = WallpaperPalette{};
        m_wallpaperBackdrop = QImage();
        m_wallpaperFillMode = 2;
        ++m_wallpaperRevision;
        return;
    }

    m_wallpaperPath = path;
    m_wallpaperFileName = QFileInfo(path).fileName();
    m_wallpaperFillMode = fillMode;

    // Pass explicit format from extension when common, avoiding probing dozens of kimageformats plugins
    // (FFmpeg/HEIF/OpenEXR/PDF) and decode directly at compact size to prevent multi-megabyte heap spikes.
    const QString ext = QFileInfo(path).suffix().toLower();
    QByteArray fmt;
    if (ext == QLatin1String("png")) {
        fmt = QByteArrayLiteral("png");
    } else if (ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")) {
        fmt = QByteArrayLiteral("jpeg");
    } else if (ext == QLatin1String("webp")) {
        fmt = QByteArrayLiteral("webp");
    } else if (ext == QLatin1String("bmp")) {
        fmt = QByteArrayLiteral("bmp");
    }

    auto computeDecodeSize = [&](const QSize &orig) -> QSize {
        if (!keepBackdrop) {
            return QSize(96, 96);
        }
        if (!orig.isValid() || orig.width() <= 0 || orig.height() <= 0) {
            return QSize(768, 432);
        }
        // Keep aspect ratio within <= 768px long edge (~1.3 MB max in RGB32)
        constexpr int kMaxDim = 768;
        if (orig.width() <= kMaxDim && orig.height() <= kMaxDim) {
            return orig;
        }
        return orig.scaled(kMaxDim, kMaxDim, Qt::KeepAspectRatio);
    };

    QImage img;
    {
        QImageReader reader(path, fmt);
        reader.setAutoTransform(true);
        reader.setDecideFormatFromContent(fmt.isEmpty());
        reader.setScaledSize(computeDecodeSize(reader.size()));
        img = reader.read();
    }
    if (img.isNull() && !fmt.isEmpty()) {
        QImageReader fallback(path);
        fallback.setAutoTransform(true);
        fallback.setDecideFormatFromContent(true);
        fallback.setScaledSize(computeDecodeSize(fallback.size()));
        img = fallback.read();
    }

    m_wallpaperPalette = extractWallpaperPalette(img);
    if (keepBackdrop && !img.isNull()) {
        m_wallpaperBackdrop = img.convertToFormat(QImage::Format_RGB32);
    } else {
        m_wallpaperBackdrop = QImage();
    }
    ++m_wallpaperRevision;
    img = QImage();
#ifdef __GLIBC__
    ::malloc_trim(0);
#endif
}

void ThemeEngine::recomputeResolvedColors() {
    // 1. Resolve Light vs Dark and Surface base color
    if (m_appearance.themeMode == QLatin1String("light")) {
        m_isLight = true;
        m_surfaceColor = QColor(0xf3, 0xf5, 0xf8);
    } else if (m_appearance.themeMode == QLatin1String("dark")) {
        m_isLight = false;
        m_surfaceColor = QColor(0x1f, 0x22, 0x26);
    } else if (m_appearance.themeMode == QLatin1String("wallpaper") && m_wallpaperPalette.valid) {
        m_isLight = m_wallpaperPalette.isLight;
        m_surfaceColor = m_wallpaperPalette.surfaceTint;
    } else {
        // "system" (or wallpaper fallback)
        m_isLight = m_systemIsLight;
        m_surfaceColor = m_systemWindowColor.isValid()
            ? m_systemWindowColor
            : (m_isLight ? QColor(0xf3, 0xf5, 0xf8) : QColor(0x20, 0x23, 0x26));
    }

    // 2. Foreground, chip, ring, and icon contrast tokens for Light vs Dark glass
    if (m_isLight) {
        const QColor ink = (m_appearance.themeMode == QLatin1String("system") && m_systemIsLight && m_systemTextColor.isValid())
                               ? m_systemTextColor
                               : QColor(0x1b, 0x20, 0x27);
        m_fgPrimary = QColor(ink.red(), ink.green(), ink.blue(), 238);
        m_fgMuted = QColor(ink.red(), ink.green(), ink.blue(), 196);
        m_fgSecondary = QColor(ink.red(), ink.green(), ink.blue(), 148);
        m_chipBg = QColor(20, 26, 34, 18);
        m_chipBorder = QColor(20, 26, 34, 34);
        m_ringTrackColor = QColor(20, 26, 34, 34);
        m_ringDefaultColor = QColor(0x3a, 0x42, 0x4d);
        m_ringWiredColor = QColor(0x4a, 0x54, 0x61);
        m_iconTintHex = QStringLiteral("1d232b");
        m_chargingColor = QColor(0x26, 0x8f, 0x52);
        m_chargingTextColor = QColor(0x1a, 0x73, 0x40);
        m_neutralBorderColor = QColor(20, 26, 34, 42);
    } else {
        const QColor ink = (m_appearance.themeMode == QLatin1String("system") && !m_systemIsLight && m_systemTextColor.isValid())
                               ? m_systemTextColor
                               : QColor(0xfc, 0xfc, 0xfc);
        m_fgPrimary = QColor(ink.red(), ink.green(), ink.blue(), 236);
        m_fgMuted = QColor(ink.red(), ink.green(), ink.blue(), 200);
        m_fgSecondary = QColor(ink.red(), ink.green(), ink.blue(), 146);
        m_chipBg = QColor(255, 255, 255, 16);
        m_chipBorder = QColor(255, 255, 255, 24);
        m_ringTrackColor = QColor(255, 255, 255, 26);
        m_ringDefaultColor = QColor(0xd9, 0xdd, 0xe3);
        m_ringWiredColor = QColor(0xd9, 0xdd, 0xe3);
        m_iconTintHex = QStringLiteral("ffffff");
        m_chargingColor = QColor(0x62, 0xb8, 0x7e);
        m_chargingTextColor = QColor(0xd8, 0xf2, 0xe0);
        m_neutralBorderColor = QColor(255, 255, 255, 30);
    }

    // 3. Resolve gradient border colors from chosen source
    if (m_appearance.gradientSource == QLatin1String("wallpaper") && m_wallpaperPalette.valid) {
        m_borderColor1 = normalizeAccentForSurface(m_wallpaperPalette.accent1, m_isLight);
        m_borderColor2 = normalizeAccentForSurface(m_wallpaperPalette.accent2, m_isLight);
    } else if (m_appearance.gradientSource == QLatin1String("system")) {
        m_borderColor1 = normalizeAccentForSurface(m_systemAccent1, m_isLight);
        m_borderColor2 = makeHarmoniousPartner(m_borderColor1, m_isLight);
    } else if (m_appearance.gradientSource == QLatin1String("custom")) {
        const QColor c1(m_appearance.customColor1);
        const QColor c2(m_appearance.customColor2);
        m_borderColor1 = c1.isValid() ? c1 : QColor(0x62, 0xb8, 0x7e);
        m_borderColor2 = c2.isValid() ? c2 : QColor(0x38, 0xbd, 0xf8);
    } else {
        const GradientPresetInfo preset = findPreset(m_appearance.gradientPreset);
        m_borderColor1 = preset.color1;
        m_borderColor2 = preset.color2;
        if (m_isLight && preset.id == QLatin1String("graphite")) {
            m_borderColor1 = QColor(0x4b, 0x55, 0x63);
            m_borderColor2 = QColor(0x94, 0xa3, 0xb8);
        }
    }

    // 4. Resolve border style intensity
    if (m_appearance.borderStyle == QLatin1String("off")) {
        m_borderWidth = 1.0;
        m_borderOpacity = 0.0;
        m_ambientTintOpacity = 0.0;
    } else if (m_appearance.borderStyle == QLatin1String("vivid")) {
        m_borderWidth = 1.6;
        m_borderOpacity = m_isLight ? 0.85 : 0.82;
        m_ambientTintOpacity = m_isLight ? 0.11 : 0.14;
    } else {
        // "subtle"
        m_borderWidth = 1.25;
        m_borderOpacity = m_isLight ? 0.56 : 0.48;
        m_ambientTintOpacity = m_isLight ? 0.05 : 0.07;
    }
}

} // namespace bw
