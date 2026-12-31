#include "core/ThemeEngine.h"

#include "core/I18n.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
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
#include <cstdint>
#include <vector>
#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <windows.h>
#ifndef PW_CLIENTONLY
#define PW_CLIENTONLY 0x00000001
#endif
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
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
struct WinMonitorInfo {
    RECT rect{};
    QString deviceName;
    bool isPrimary = false;
};

struct WinLiveTarget {
    HWND hwnd = nullptr;
    RECT rect{};
    QString exeLower;
    QString exePath;
    int priority = 0; // 0 = direct live child, 1 = descendant canvas, 2 = container WorkerW
};

bool resolveWindowsTargetMonitor(const QString &screenName, RECT &outRect, int &outIndex) {
    std::vector<WinMonitorInfo> monitors;
    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR hMon, HDC, LPRECT, LPARAM lParam) -> BOOL {
            auto *list = reinterpret_cast<std::vector<WinMonitorInfo> *>(lParam);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMon, &mi)) {
                WinMonitorInfo info;
                info.rect = mi.rcMonitor;
                info.deviceName = QString::fromWCharArray(mi.szDevice);
                info.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
                list->push_back(std::move(info));
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&monitors));

    if (monitors.empty()) {
        outRect = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        outIndex = 0;
        return (outRect.right > outRect.left && outRect.bottom > outRect.top);
    }

    if (!screenName.isEmpty()) {
        for (size_t i = 0; i < monitors.size(); ++i) {
            if (monitors[i].deviceName.compare(screenName, Qt::CaseInsensitive) == 0) {
                outRect = monitors[i].rect;
                outIndex = static_cast<int>(i);
                return true;
            }
        }
    }

    for (size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].isPrimary) {
            outRect = monitors[i].rect;
            outIndex = static_cast<int>(i);
            return true;
        }
    }

    outRect = monitors.front().rect;
    outIndex = 0;
    return true;
}

QString getWindowClassNameStr(HWND hwnd) {
    wchar_t buf[128]{};
    const int len = GetClassNameW(hwnd, buf, static_cast<int>(std::size(buf)));
    return (len > 0) ? QString::fromWCharArray(buf, len) : QString();
}

QString queryProcessPathForHwnd(HWND hwnd, DWORD *outPid = nullptr) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (outPid) {
        *outPid = pid;
    }
    if (pid == 0) {
        return {};
    }
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) {
        return {};
    }
    wchar_t pathBuf[MAX_PATH * 2]{};
    DWORD size = static_cast<DWORD>(std::size(pathBuf));
    QString result;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &size) && size > 0) {
        result = QString::fromWCharArray(pathBuf, static_cast<int>(size));
    }
    CloseHandle(hProc);
    return result;
}

bool isShellControlClass(const QString &cls) {
    return cls.compare(QLatin1String("SHELLDLL_DefView"), Qt::CaseInsensitive) == 0 ||
           cls.compare(QLatin1String("SysListView32"), Qt::CaseInsensitive) == 0 ||
           cls.compare(QLatin1String("FolderView"), Qt::CaseInsensitive) == 0 ||
           cls.compare(QLatin1String("IME"), Qt::CaseInsensitive) == 0 ||
           cls.compare(QLatin1String("MSCTFIME UI"), Qt::CaseInsensitive) == 0 ||
           cls.compare(QLatin1String("tooltips_class32"), Qt::CaseInsensitive) == 0;
}

bool isKnownLiveWallpaperExe(const QString &exeLower) {
    return exeLower.contains(QLatin1String("wallpaper32")) ||
           exeLower.contains(QLatin1String("wallpaper64")) ||
           exeLower.contains(QLatin1String("webwallpaper")) ||
           exeLower.contains(QLatin1String("lively")) ||
           exeLower.contains(QLatin1String("sucrose")) ||
           exeLower.contains(QLatin1String("desktophut")) ||
           exeLower.contains(QLatin1String("plastuer")) ||
           exeLower.contains(QLatin1String("autowall")) ||
           exeLower.contains(QLatin1String("weebp"));
}

QString friendlyLiveWallpaperName(const QString &exeLower) {
    if (exeLower.contains(QLatin1String("wallpaper32")) ||
        exeLower.contains(QLatin1String("wallpaper64")) ||
        exeLower.contains(QLatin1String("webwallpaper"))) {
        return QStringLiteral("Wallpaper Engine");
    }
    if (exeLower.contains(QLatin1String("lively"))) {
        return QStringLiteral("Lively Wallpaper");
    }
    if (exeLower.contains(QLatin1String("sucrose"))) {
        return QStringLiteral("Sucrose Wallpaper");
    }
    if (exeLower.contains(QLatin1String("desktophut"))) {
        return QStringLiteral("DesktopHut");
    }
    if (exeLower.contains(QLatin1String("plastuer"))) {
        return QStringLiteral("Plastuer");
    }
    if (exeLower.contains(QLatin1String("rainmeter"))) {
        return QStringLiteral("Rainmeter");
    }
    return trText("Live wallpaper", "Живі шпалери");
}

bool rectCoversFraction(const RECT &winRect, const RECT &monRect, double minFraction) {
    const LONG monW = monRect.right - monRect.left;
    const LONG monH = monRect.bottom - monRect.top;
    if (monW <= 0 || monH <= 0) {
        return false;
    }
    const LONG ix0 = std::max(winRect.left, monRect.left);
    const LONG iy0 = std::max(winRect.top, monRect.top);
    const LONG ix1 = std::min(winRect.right, monRect.right);
    const LONG iy1 = std::min(winRect.bottom, monRect.bottom);
    if (ix1 <= ix0 || iy1 <= iy0) {
        return false;
    }
    return static_cast<double>(ix1 - ix0) >= static_cast<double>(monW) * minFraction &&
           static_cast<double>(iy1 - iy0) >= static_cast<double>(monH) * minFraction;
}

bool isWindowsMonitorOccludedByApp(const RECT &monRect) {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) {
        return false;
    }
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid == GetCurrentProcessId()) {
        return false;
    }
    const QString cls = getWindowClassNameStr(fg);
    if (cls.compare(QLatin1String("Progman"), Qt::CaseInsensitive) == 0 ||
        cls.compare(QLatin1String("WorkerW"), Qt::CaseInsensitive) == 0 ||
        cls.compare(QLatin1String("Shell_TrayWnd"), Qt::CaseInsensitive) == 0 ||
        cls.compare(QLatin1String("Shell_SecondaryTrayWnd"), Qt::CaseInsensitive) == 0) {
        return false;
    }
    RECT fgRect{};
    if (!GetWindowRect(fg, &fgRect)) {
        return false;
    }
    return rectCoversFraction(fgRect, monRect, 0.96);
}

void collectLiveChildrenRecursive(HWND container,
                                  const RECT &monRect,
                                  DWORD selfPid,
                                  int depth,
                                  std::vector<WinLiveTarget> &out) {
    if (!container || depth > 3) {
        return;
    }
    HWND child = nullptr;
    int guard = 0;
    while ((child = FindWindowExW(container, child, nullptr, nullptr)) != nullptr && ++guard <= 64) {
        if (!IsWindowVisible(child) || IsIconic(child)) {
            continue;
        }
        DWORD pid = 0;
        const QString exePath = queryProcessPathForHwnd(child, &pid);
        if (pid == selfPid) {
            continue;
        }
        const QString cls = getWindowClassNameStr(child);
        if (isShellControlClass(cls)) {
            continue;
        }
        const QString exeLower = QFileInfo(exePath).fileName().toLower();
        if (cls.compare(QLatin1String("WorkerW"), Qt::CaseInsensitive) == 0 &&
            (exeLower.isEmpty() || exeLower == QLatin1String("explorer.exe"))) {
            // Win11 24H2 nests wallpaper WorkerW inside Progman: inspect its children
            collectLiveChildrenRecursive(child, monRect, selfPid, depth + 1, out);
            continue;
        }

        RECT rc{};
        if (!GetWindowRect(child, &rc) || !rectCoversFraction(rc, monRect, 0.40)) {
            continue;
        }

        WinLiveTarget target;
        target.hwnd = child;
        target.rect = rc;
        target.exeLower = exeLower;
        target.exePath = exePath;
        target.priority = (depth == 0) ? 0 : 1;
        out.push_back(target);

        // Also inspect immediate GPU/CEF child canvases (e.g. Chromium Intermediate D3D Window)
        struct DescCtx {
            const RECT *monRect;
            DWORD selfPid;
            QString parentExeLower;
            QString parentExePath;
            std::vector<WinLiveTarget> *out;
        } descCtx{&monRect, selfPid, exeLower, exePath, &out};

        EnumChildWindows(
            child,
            [](HWND sub, LPARAM lParam) -> BOOL {
                auto *ctx = reinterpret_cast<DescCtx *>(lParam);
                if (!IsWindowVisible(sub) || IsIconic(sub)) {
                    return TRUE;
                }
                RECT subRc{};
                if (!GetWindowRect(sub, &subRc) || !rectCoversFraction(subRc, *ctx->monRect, 0.40)) {
                    return TRUE;
                }
                DWORD subPid = 0;
                const QString subPath = queryProcessPathForHwnd(sub, &subPid);
                if (subPid == ctx->selfPid) {
                    return TRUE;
                }
                WinLiveTarget t;
                t.hwnd = sub;
                t.rect = subRc;
                t.exePath = subPath.isEmpty() ? ctx->parentExePath : subPath;
                t.exeLower = subPath.isEmpty() ? ctx->parentExeLower
                                               : QFileInfo(subPath).fileName().toLower();
                t.priority = 1;
                ctx->out->push_back(std::move(t));
                return ctx->out->size() < 24 ? TRUE : FALSE;
            },
            reinterpret_cast<LPARAM>(&descCtx));
    }
}

std::vector<WinLiveTarget> discoverWindowsLiveWallpapers(const RECT &monRect) {
    std::vector<WinLiveTarget> targets;
    const DWORD selfPid = GetCurrentProcessId();
    HWND hProgman = FindWindowW(L"Progman", nullptr);

    HWND hDefViewHost = nullptr;
    if (hProgman && FindWindowExW(hProgman, nullptr, L"SHELLDLL_DefView", nullptr)) {
        hDefViewHost = hProgman;
    } else {
        EnumWindows(
            [](HWND top, LPARAM lParam) -> BOOL {
                if (FindWindowExW(top, nullptr, L"SHELLDLL_DefView", nullptr)) {
                    *reinterpret_cast<HWND *>(lParam) = top;
                    return FALSE;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&hDefViewHost));
    }

    // 1. Classic Windows 10 / Windows 11 (<24H2): sibling WorkerW behind SHELLDLL_DefView's WorkerW
    if (hDefViewHost && hDefViewHost != hProgman) {
        HWND bgWorker = hDefViewHost;
        int guard = 0;
        while ((bgWorker = FindWindowExW(nullptr, bgWorker, L"WorkerW", nullptr)) != nullptr && ++guard <= 16) {
            if (!IsWindowVisible(bgWorker)) {
                continue;
            }
            const size_t beforeCount = targets.size();
            collectLiveChildrenRecursive(bgWorker, monRect, selfPid, 0, targets);
            if (targets.size() > beforeCount) {
                RECT wr{};
                if (GetWindowRect(bgWorker, &wr) && rectCoversFraction(wr, monRect, 0.40)) {
                    WinLiveTarget fallback;
                    fallback.hwnd = bgWorker;
                    fallback.rect = wr;
                    fallback.exeLower = targets[beforeCount].exeLower;
                    fallback.exePath = targets[beforeCount].exePath;
                    fallback.priority = 2;
                    targets.push_back(std::move(fallback));
                }
            }
        }
    }

    // 2. Windows 11 24H2+ Raised Desktop: live wallpaper parented directly under Progman or Progman\WorkerW
    if (hProgman) {
        collectLiveChildrenRecursive(hProgman, monRect, selfPid, 0, targets);
    }

    // 3. Fallback for unparented borderless live wallpaper renderers (Wallpaper Engine / Lively / Sucrose)
    if (targets.empty()) {
        struct TopCtx {
            const RECT *monRect;
            DWORD selfPid;
            std::vector<WinLiveTarget> *out;
        } topCtx{&monRect, selfPid, &targets};

        EnumWindows(
            [](HWND top, LPARAM lParam) -> BOOL {
                auto *ctx = reinterpret_cast<TopCtx *>(lParam);
                if (!IsWindowVisible(top) || IsIconic(top)) {
                    return TRUE;
                }
                const LONG_PTR style = GetWindowLongPtrW(top, GWL_STYLE);
                if ((style & WS_CAPTION) != 0) {
                    return TRUE; // Ignore titled UI / settings windows
                }
                RECT rc{};
                if (!GetWindowRect(top, &rc) || !rectCoversFraction(rc, *ctx->monRect, 0.75)) {
                    return TRUE;
                }
                DWORD pid = 0;
                const QString exePath = queryProcessPathForHwnd(top, &pid);
                if (pid == ctx->selfPid || exePath.isEmpty()) {
                    return TRUE;
                }
                const QString exeLower = QFileInfo(exePath).fileName().toLower();
                if (!isKnownLiveWallpaperExe(exeLower) || exeLower == QLatin1String("ui32.exe")) {
                    return TRUE;
                }
                WinLiveTarget t;
                t.hwnd = top;
                t.rect = rc;
                t.exeLower = exeLower;
                t.exePath = exePath;
                t.priority = 0;
                ctx->out->push_back(std::move(t));
                return ctx->out->size() < 8 ? TRUE : FALSE;
            },
            reinterpret_cast<LPARAM>(&topCtx));
    }

    std::stable_sort(targets.begin(), targets.end(), [](const WinLiveTarget &a, const WinLiveTarget &b) {
        return a.priority < b.priority;
    });
    return targets;
}

QImage captureLiveWindowForMonitor(HWND hwnd,
                                   const RECT &winRect,
                                   const RECT &monRect,
                                   int maxEdge) {
    const LONG winW = winRect.right - winRect.left;
    const LONG winH = winRect.bottom - winRect.top;
    const LONG monW = monRect.right - monRect.left;
    const LONG monH = monRect.bottom - monRect.top;
    if (!hwnd || winW < 64 || winH < 64 || winW > 16384 || winH > 16384 || monW < 64 || monH < 64) {
        return {};
    }

    const LONG ix0 = std::max(winRect.left, monRect.left);
    const LONG iy0 = std::max(winRect.top, monRect.top);
    const LONG ix1 = std::min(winRect.right, monRect.right);
    const LONG iy1 = std::min(winRect.bottom, monRect.bottom);
    const LONG cropW = ix1 - ix0;
    const LONG cropH = iy1 - iy0;
    if (cropW < 32 || cropH < 32) {
        return {};
    }

    HDC screenDC = GetDC(nullptr);
    if (!screenDC) {
        return {};
    }
    HDC memDC = CreateCompatibleDC(screenDC);
    ReleaseDC(nullptr, screenDC);
    if (!memDC) {
        return {};
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = winW;
    bmi.bmiHeader.biHeight = -winH; // Top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bitsPtr = nullptr;
    HBITMAP hBmp = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bitsPtr, nullptr, 0);
    if (!hBmp || !bitsPtr) {
        if (hBmp) {
            DeleteObject(hBmp);
        }
        DeleteDC(memDC);
        return {};
    }

    HGDIOBJ oldObj = SelectObject(memDC, hBmp);
    auto *pixels = static_cast<uint32_t *>(bitsPtr);
    const size_t totalPixels = static_cast<size_t>(winW) * static_cast<size_t>(winH);
    constexpr uint32_t kSentinel = 0x00010203u;

    const LONG srcOffX = ix0 - winRect.left;
    const LONG srcOffY = iy0 - winRect.top;

    auto validateRegion = [&]() -> bool {
        constexpr int kCols = 16;
        constexpr int kRows = 10;
        int nonSentinel = 0;
        int nonZeroRgb = 0;
        for (int r = 0; r < kRows; ++r) {
            const LONG sy = srcOffY + ((r * 2 + 1) * cropH) / (kRows * 2);
            if (sy < 0 || sy >= winH) {
                continue;
            }
            const uint32_t *row = pixels + static_cast<size_t>(sy) * static_cast<size_t>(winW);
            for (int c = 0; c < kCols; ++c) {
                const LONG sx = srcOffX + ((c * 2 + 1) * cropW) / (kCols * 2);
                if (sx < 0 || sx >= winW) {
                    continue;
                }
                const uint32_t px = row[sx];
                if (px != kSentinel) {
                    ++nonSentinel;
                    if ((px & 0x00FFFFFFu) != 0u) {
                        ++nonZeroRgb;
                    }
                }
            }
        }
        return nonSentinel > 0 && nonZeroRgb >= 2;
    };

    bool captured = false;
    const std::array<UINT, 3> flagOrder = {
        PW_RENDERFULLCONTENT,
        PW_CLIENTONLY | PW_RENDERFULLCONTENT,
        0u,
    };
    for (UINT flags : flagOrder) {
        std::fill(pixels, pixels + totalPixels, kSentinel);
        if (PrintWindow(hwnd, memDC, flags) && validateRegion()) {
            captured = true;
            break;
        }
    }

    QImage result;
    if (captured) {
        const double scale = (monW > maxEdge || monH > maxEdge)
                                 ? std::min(static_cast<double>(maxEdge) / static_cast<double>(monW),
                                            static_cast<double>(maxEdge) / static_cast<double>(monH))
                                 : 1.0;
        const int outW = std::max(16, static_cast<int>(std::lround(static_cast<double>(monW) * scale)));
        const int outH = std::max(16, static_cast<int>(std::lround(static_cast<double>(monH) * scale)));
        result = QImage(outW, outH, QImage::Format_RGB32);
        result.fill(Qt::black);

        const double stepX = static_cast<double>(monW) / static_cast<double>(outW);
        const double stepY = static_cast<double>(monH) / static_cast<double>(outH);

        for (int oy = 0; oy < outH; ++oy) {
            const LONG my = monRect.top + static_cast<LONG>((static_cast<double>(oy) + 0.5) * stepY);
            if (my < iy0 || my >= iy1) {
                continue;
            }
            const LONG sy = std::clamp<LONG>(my - winRect.top, 0, winH - 1);
            const LONG sy1 = std::min<LONG>(sy + 1, winH - 1);
            const uint32_t *sRow0 = pixels + static_cast<size_t>(sy) * static_cast<size_t>(winW);
            const uint32_t *sRow1 = pixels + static_cast<size_t>(sy1) * static_cast<size_t>(winW);
            auto *dRow = reinterpret_cast<QRgb *>(result.scanLine(oy));

            for (int ox = 0; ox < outW; ++ox) {
                const LONG mx = monRect.left + static_cast<LONG>((static_cast<double>(ox) + 0.5) * stepX);
                if (mx < ix0 || mx >= ix1) {
                    continue;
                }
                const LONG sx = std::clamp<LONG>(mx - winRect.left, 0, winW - 1);
                const LONG sx1 = std::min<LONG>(sx + 1, winW - 1);
                // Fast 2x2 box average to prevent aliasing when downscaling 1080p/4K -> <=640px
                const uint32_t p00 = sRow0[sx];
                const uint32_t p10 = sRow0[sx1];
                const uint32_t p01 = sRow1[sx];
                const uint32_t p11 = sRow1[sx1];
                const int r = static_cast<int>((((p00 >> 16) & 0xFFu) + ((p10 >> 16) & 0xFFu) +
                                                ((p01 >> 16) & 0xFFu) + ((p11 >> 16) & 0xFFu)) >> 2);
                const int g = static_cast<int>((((p00 >> 8) & 0xFFu) + ((p10 >> 8) & 0xFFu) +
                                                ((p01 >> 8) & 0xFFu) + ((p11 >> 8) & 0xFFu)) >> 2);
                const int b = static_cast<int>(((p00 & 0xFFu) + (p10 & 0xFFu) +
                                                (p01 & 0xFFu) + (p11 & 0xFFu)) >> 2);
                dRow[ox] = qRgb(r, g, b);
            }
        }
    }

    SelectObject(memDC, oldObj);
    DeleteObject(hBmp);
    DeleteDC(memDC);
    return result;
}

struct PersistentDib {
    HDC memDC = nullptr;
    HBITMAP hBmp = nullptr;
    HGDIOBJ oldObj = nullptr;
    uint32_t *pixels = nullptr;
    int width = 0;
    int height = 0;

    ~PersistentDib() { release(); }

    void release() {
        if (memDC && oldObj) {
            SelectObject(memDC, oldObj);
            oldObj = nullptr;
        }
        if (hBmp) {
            DeleteObject(hBmp);
            hBmp = nullptr;
        }
        if (memDC) {
            DeleteDC(memDC);
            memDC = nullptr;
        }
        pixels = nullptr;
        width = 0;
        height = 0;
    }

    bool ensureSize(int w, int h) {
        if (w < 2 || h < 2 || w > 8192 || h > 8192 ||
            static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > 36000000ULL) {
            release();
            return false;
        }
        if (memDC && hBmp && pixels && width == w && height == h) {
            return true;
        }
        release();
        HDC screenDC = GetDC(nullptr);
        if (!screenDC) {
            return false;
        }
        memDC = CreateCompatibleDC(screenDC);
        ReleaseDC(nullptr, screenDC);
        if (!memDC) {
            return false;
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void *bits = nullptr;
        hBmp = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!hBmp || !bits) {
            release();
            return false;
        }
        oldObj = SelectObject(memDC, hBmp);
        pixels = static_cast<uint32_t *>(bits);
        width = w;
        height = h;
        return true;
    }
};

bool validateDibGrid(const uint32_t *pixels, int strideW, int offX, int offY, int cropW, int cropH,
                     uint32_t sentinel, bool checkSentinel) {
    constexpr int kCols = 8;
    constexpr int kRows = 6;
    int nonSentinel = 0;
    int nonZeroRgb = 0;
    for (int r = 0; r < kRows; ++r) {
        const int sy = offY + ((r * 2 + 1) * cropH) / (kRows * 2);
        const uint32_t *row = pixels + static_cast<size_t>(sy) * static_cast<size_t>(strideW);
        for (int c = 0; c < kCols; ++c) {
            const int sx = offX + ((c * 2 + 1) * cropW) / (kCols * 2);
            const uint32_t px = row[sx];
            if (!checkSentinel || px != sentinel) {
                ++nonSentinel;
                if ((px & 0x00FFFFFFu) != 0u) {
                    ++nonZeroRgb;
                }
            }
        }
    }
    return nonSentinel > 0 && nonZeroRgb >= 2;
}

QImage copyCropFromDib(const uint32_t *pixels, int strideW, int srcOffX, int srcOffY, int cropW, int cropH) {
    QImage out(cropW, cropH, QImage::Format_RGB32);
    const size_t rowBytes = static_cast<size_t>(cropW) * sizeof(uint32_t);
    for (int y = 0; y < cropH; ++y) {
        const uint32_t *srcRow = pixels + static_cast<size_t>(srcOffY + y) * static_cast<size_t>(strideW) + srcOffX;
        std::memcpy(out.scanLine(y), srcRow, rowBytes);
    }
    return out;
}

QString findWallpaperEngineConfigNearProcess(const QString &exePath) {
    if (!exePath.isEmpty()) {
        const QDir exeDir = QFileInfo(exePath).dir();
        const QString direct = exeDir.filePath(QStringLiteral("config.json"));
        if (QFileInfo::exists(direct)) {
            return direct;
        }
        QDir parentDir = exeDir;
        if (parentDir.cdUp()) {
            const QString up = parentDir.filePath(QStringLiteral("config.json"));
            if (QFileInfo::exists(up)) {
                return up;
            }
        }
    }
    const QStringList defaults = {
        QStringLiteral("C:/Program Files (x86)/Steam/steamapps/common/wallpaper_engine/config.json"),
        QStringLiteral("C:/Program Files/Steam/steamapps/common/wallpaper_engine/config.json"),
    };
    for (const QString &p : defaults) {
        if (QFileInfo::exists(p)) {
            return p;
        }
    }
    return {};
}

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

#ifdef Q_OS_WIN
class ThemeEngine::LiveWallpaperWorker {
public:
    struct Config {
        QString screenName;
        QRect cardScreenRect;
        QSize screenSize;
        double dpr = 1.0;
        bool widgetVisible = true;
        bool wantBackdrop = true;
        bool wantPalette = false;
        int fpsLimit = 0;
        bool paused = false;
        bool pauseOnFullscreen = true;
        double monitorRefreshHz = 60.0;
        bool snapshotRequested = false;
        bool discoveryInvalidated = true;
    };

    struct PendingFrame {
        bool hasData = false;
        bool isLive = false;
        bool hasBackdrop = false;
        QImage backdrop;
        QRectF backdropSourceRect;
        QString displayLabel;
        QString previewPath;
        bool hasPalette = false;
        WallpaperPalette palette;
        int captureFps = 0;
        QString statusText;
        bool forceThemeEmit = false;
    };

    explicit LiveWallpaperWorker(ThemeEngine *owner) : m_owner(owner) {}

    ~LiveWallpaperWorker() { stop(); }

    void start() {
        if (m_thread.joinable()) {
            return;
        }
        m_stop.store(false);
        m_thread = std::thread([this]() { run(); });
    }

    void stop() {
        m_stop.store(true);
        {
            std::lock_guard lock(m_cfgMutex);
            m_cv.notify_all();
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    void updateConfig(const Config &next) {
        {
            std::lock_guard lock(m_cfgMutex);
            const bool keepSnap = m_cfg.snapshotRequested || next.snapshotRequested;
            const bool keepInv = m_cfg.discoveryInvalidated || next.discoveryInvalidated;
            m_cfg = next;
            m_cfg.snapshotRequested = keepSnap;
            m_cfg.discoveryInvalidated = keepInv;
            ++m_cfgVersion;
        }
        m_cv.notify_all();
    }

    void requestSnapshot() {
        {
            std::lock_guard lock(m_cfgMutex);
            m_cfg.snapshotRequested = true;
            ++m_cfgVersion;
        }
        m_cv.notify_all();
    }

    PendingFrame takePendingFrame() {
        std::lock_guard lock(m_frameMutex);
        m_framePending.store(false);
        PendingFrame out = std::move(m_pending);
        m_pending = PendingFrame{};
        return out;
    }

private:
    void postFrame(PendingFrame &&frame) {
        {
            std::lock_guard lock(m_frameMutex);
            if (m_pending.hasData) {
                if (!frame.hasPalette && m_pending.hasPalette) {
                    frame.hasPalette = true;
                    frame.palette = m_pending.palette;
                }
                frame.forceThemeEmit = frame.forceThemeEmit || m_pending.forceThemeEmit;
            }
            m_pending = std::move(frame);
            m_pending.hasData = true;
        }
        if (!m_framePending.exchange(true)) {
            QMetaObject::invokeMethod(m_owner, &ThemeEngine::consumePendingLiveFrame, Qt::QueuedConnection);
        }
    }

    void run() {
        using Clock = std::chrono::steady_clock;
        constexpr uint32_t kSentinel = 0x00010203u;

        struct HwndCapState {
            bool bitBltSupported = true;
            bool bitBltChecked = false;
            UINT printFlags = PW_RENDERFULLCONTENT;
            bool printFlagsCached = false;
        };

        PersistentDib cropDib;
        PersistentDib fullDib;
        std::vector<WinLiveTarget> cachedTargets;
        std::unordered_map<HWND, HwndCapState> hwndCaps;
        RECT cachedMonRect{};
        int cachedMonIdx = 0;
        HWND activeHwnd = nullptr;
        QString activeExePath;
        QString cachedLabel;
        QString cachedPreviewPath;
        bool wasLive = false;
        bool lastOccluded = false;
        QString lastPostedStatus;
        bool lastPostedLive = false;
        int frameCounter = 0;
        int fpsFrames = 0;
        int rollingFps = 0;

        auto lastDiscovery = Clock::now() - std::chrono::seconds(10);
        auto lastOcclusion = Clock::now() - std::chrono::seconds(10);
        auto lastPalette = Clock::now() - std::chrono::seconds(10);
        auto fpsWindowStart = Clock::now();

        auto postStatusIfChanged = [&](bool live, const QString &status, bool forceTheme = false) {
            if (!forceTheme && live == lastPostedLive && status == lastPostedStatus) {
                return;
            }
            lastPostedLive = live;
            lastPostedStatus = status;
            PendingFrame f;
            f.isLive = live;
            f.hasBackdrop = false;
            f.displayLabel = live ? cachedLabel : QString();
            f.previewPath = live ? cachedPreviewPath : QString();
            f.captureFps = 0;
            f.statusText = status;
            f.forceThemeEmit = forceTheme;
            postFrame(std::move(f));
        };

        while (!m_stop.load()) {
            Config cfg;
            uint64_t seenVersion = 0;
            {
                std::unique_lock lock(m_cfgMutex);
                cfg = m_cfg;
                seenVersion = m_cfgVersion;
                m_cfg.snapshotRequested = false;
                m_cfg.discoveryInvalidated = false;
            }

            // 1. True 0% CPU sleep when widget is hidden, or glass doesn't need backdrop/palette
            if (!cfg.widgetVisible) {
                rollingFps = 0;
                fpsFrames = 0;
                if (wasLive) {
                    postStatusIfChanged(true, trText("Paused (widget hidden)", "Пауза (віджет сховано)"));
                }
                std::unique_lock lock(m_cfgMutex);
                m_cv.wait(lock, [&]() { return m_stop.load() || m_cfgVersion != seenVersion; });
                continue;
            }

            if (!cfg.wantBackdrop && !cfg.wantPalette) {
                rollingFps = 0;
                fpsFrames = 0;
                if (wasLive) {
                    postStatusIfChanged(true, trText("Inactive (classic glass)", "Неактивно (класичне скло)"));
                }
                std::unique_lock lock(m_cfgMutex);
                m_cv.wait(lock, [&]() { return m_stop.load() || m_cfgVersion != seenVersion; });
                continue;
            }

            if (cfg.paused && !cfg.snapshotRequested) {
                rollingFps = 0;
                fpsFrames = 0;
                if (wasLive && lastPostedStatus != trText("Paused (last snapshot)", "Пауза (останній знімок)")) {
                    postStatusIfChanged(true, trText("Paused", "Пауза"));
                }
                std::unique_lock lock(m_cfgMutex);
                m_cv.wait(lock, [&]() { return m_stop.load() || m_cfgVersion != seenVersion; });
                continue;
            }

            const auto now = Clock::now();
            const bool needDiscovery = cfg.discoveryInvalidated || cachedTargets.empty() ||
                                       std::chrono::duration_cast<std::chrono::milliseconds>(now - lastDiscovery).count() >= 2500;
            if (needDiscovery) {
                lastDiscovery = now;
                if (resolveWindowsTargetMonitor(cfg.screenName, cachedMonRect, cachedMonIdx)) {
                    cachedTargets = discoverWindowsLiveWallpapers(cachedMonRect);
                } else {
                    cachedTargets.clear();
                }

                if (cachedTargets.empty()) {
                    activeHwnd = nullptr;
                    hwndCaps.clear();
                    cropDib.release();
                    fullDib.release();
                    if (wasLive) {
                        wasLive = false;
                        postStatusIfChanged(false, trText("Static wallpaper", "Статичні шпалери"), /*forceTheme=*/true);
                    }
                    std::unique_lock lock(m_cfgMutex);
                    m_cv.wait_for(lock, std::chrono::milliseconds(1500), [&]() {
                        return m_stop.load() || m_cfgVersion != seenVersion;
                    });
                    continue;
                }

                const WinLiveTarget &primary = cachedTargets.front();
                if (primary.hwnd != activeHwnd || primary.exePath != activeExePath) {
                    activeHwnd = primary.hwnd;
                    activeExePath = primary.exePath;
                    hwndCaps.clear();
                }
                const QString baseLabel = friendlyLiveWallpaperName(primary.exeLower);
                QString weTitle;
                QString wePreview;
                if (baseLabel == QLatin1String("Wallpaper Engine")) {
                    const QString cfgPath = findWallpaperEngineConfigNearProcess(primary.exePath);
                    if (!cfgPath.isEmpty()) {
                        wePreview = parseWallpaperEngineConfig(
                            cfgPath, cachedMonIdx, qEnvironmentVariable("USERNAME"), &weTitle);
                    }
                }
                cachedLabel = weTitle.isEmpty()
                                  ? QStringLiteral("%1 (Live)").arg(baseLabel)
                                  : QStringLiteral("%1 · %2").arg(baseLabel, weTitle);
                cachedPreviewPath = wePreview;
                wasLive = true;
            }

            if (cfg.pauseOnFullscreen && !cfg.snapshotRequested) {
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastOcclusion).count() >= 350) {
                    lastOcclusion = now;
                    lastOccluded = isWindowsMonitorOccludedByApp(cachedMonRect);
                }
                if (lastOccluded) {
                    rollingFps = 0;
                    fpsFrames = 0;
                    postStatusIfChanged(true, trText("Auto-paused (fullscreen app)", "Автопауза (повноекранне вікно)"));
                    std::unique_lock lock(m_cfgMutex);
                    m_cv.wait_for(lock, std::chrono::milliseconds(350), [&]() {
                        return m_stop.load() || m_cfgVersion != seenVersion;
                    });
                    continue;
                }
            }

            const auto captureStart = Clock::now();
            const double effDpr = std::max(1.0, cfg.dpr);
            const QRect monQtRect(0, 0,
                                  static_cast<int>(cachedMonRect.right - cachedMonRect.left),
                                  static_cast<int>(cachedMonRect.bottom - cachedMonRect.top));
            const QRect physCardRect = ThemeEngine::scaleRectForDpr(cfg.cardScreenRect, effDpr);
            const int physPad = static_cast<int>(std::lround(28.0 * effDpr));
            const QRect cropLocal = ThemeEngine::computePaddedCropRect(physCardRect, monQtRect, physPad);
            const LONG cropScreenX = cachedMonRect.left + cropLocal.x();
            const LONG cropScreenY = cachedMonRect.top + cropLocal.y();

            QImage captured;
            const WinLiveTarget *usedTarget = nullptr;
            bool usedFastPath = false;

            for (const WinLiveTarget &t : cachedTargets) {
                const LONG winW = t.rect.right - t.rect.left;
                const LONG winH = t.rect.bottom - t.rect.top;
                if (!t.hwnd || !IsWindow(t.hwnd) || winW < 64 || winH < 64) {
                    continue;
                }
                const LONG ix0 = std::max(t.rect.left, cropScreenX);
                const LONG iy0 = std::max(t.rect.top, cropScreenY);
                const LONG ix1 = std::min(t.rect.right, cropScreenX + cropLocal.width());
                const LONG iy1 = std::min(t.rect.bottom, cropScreenY + cropLocal.height());
                const int cw = static_cast<int>(ix1 - ix0);
                const int ch = static_cast<int>(iy1 - iy0);
                if (cw < 16 || ch < 16) {
                    continue;
                }
                const int srcOffX = static_cast<int>(ix0 - t.rect.left);
                const int srcOffY = static_cast<int>(iy0 - t.rect.top);
                HwndCapState &cap = hwndCaps[t.hwnd];

                if (cap.bitBltSupported && cropDib.ensureSize(cw, ch)) {
                    HDC srcDC = GetDC(t.hwnd);
                    if (srcDC) {
                        const bool needCheck = !cap.bitBltChecked || ((frameCounter % 30) == 0);
                        if (needCheck) {
                            const size_t n = static_cast<size_t>(cw) * static_cast<size_t>(ch);
                            std::fill(cropDib.pixels, cropDib.pixels + n, kSentinel);
                        }
                        const BOOL ok = BitBlt(cropDib.memDC, 0, 0, cw, ch, srcDC, srcOffX, srcOffY, SRCCOPY);
                        ReleaseDC(t.hwnd, srcDC);
                        if (ok && (!needCheck || validateDibGrid(cropDib.pixels, cw, 0, 0, cw, ch, kSentinel, true))) {
                            cap.bitBltChecked = true;
                            usedFastPath = true;
                            captured = copyCropFromDib(cropDib.pixels, cw, 0, 0, cw, ch);
                            usedTarget = &t;
                            break;
                        }
                    }
                    cap.bitBltSupported = false;
                }

                if (fullDib.ensureSize(static_cast<int>(winW), static_cast<int>(winH))) {
                    const bool checkNow = !cap.printFlagsCached || ((frameCounter % 30) == 0);
                    auto tryFlags = [&](UINT flags) -> bool {
                        if (checkNow) {
                            const size_t n = static_cast<size_t>(winW) * static_cast<size_t>(winH);
                            std::fill(fullDib.pixels, fullDib.pixels + n, kSentinel);
                        }
                        if (!PrintWindow(t.hwnd, fullDib.memDC, flags)) {
                            return false;
                        }
                        return !checkNow || validateDibGrid(fullDib.pixels, static_cast<int>(winW),
                                                            srcOffX, srcOffY, cw, ch, kSentinel, true);
                    };

                    bool got = false;
                    if (cap.printFlagsCached) {
                        got = tryFlags(cap.printFlags);
                        if (!got) {
                            cap.printFlagsCached = false;
                        }
                    }
                    if (!got) {
                        const std::array<UINT, 3> order = {
                            PW_RENDERFULLCONTENT,
                            PW_CLIENTONLY | PW_RENDERFULLCONTENT,
                            0u,
                        };
                        for (UINT fl : order) {
                            if (tryFlags(fl)) {
                                cap.printFlags = fl;
                                cap.printFlagsCached = true;
                                got = true;
                                break;
                            }
                        }
                    }
                    if (got) {
                        captured = copyCropFromDib(fullDib.pixels, static_cast<int>(winW), srcOffX, srcOffY, cw, ch);
                        usedTarget = &t;
                        break;
                    }
                }
            }

            ++frameCounter;
            const auto afterCap = Clock::now();
            if (!captured.isNull() && !cfg.paused) {
                ++fpsFrames;
                const auto fpsElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(afterCap - fpsWindowStart).count();
                if (fpsElapsedMs >= 1000) {
                    rollingFps = static_cast<int>(std::lround(static_cast<double>(fpsFrames) * 1000.0 / fpsElapsedMs));
                    fpsFrames = 0;
                    fpsWindowStart = afterCap;
                }
            } else {
                fpsFrames = 0;
                rollingFps = 0;
                fpsWindowStart = afterCap;
            }

            PendingFrame f;
            f.isLive = true;
            f.displayLabel = cachedLabel;
            f.previewPath = cachedPreviewPath;

            if (!captured.isNull() && usedTarget) {
                const LONG ix0 = std::max(usedTarget->rect.left, cropScreenX);
                const LONG iy0 = std::max(usedTarget->rect.top, cropScreenY);
                const QRectF physCropOut(
                    static_cast<double>(ix0 - cachedMonRect.left),
                    static_cast<double>(iy0 - cachedMonRect.top),
                    static_cast<double>(captured.width()),
                    static_cast<double>(captured.height()));
                f.hasBackdrop = cfg.wantBackdrop;
                f.backdrop = cfg.wantBackdrop ? captured : QImage();
                f.backdropSourceRect = ThemeEngine::unscaleRectForDpr(physCropOut, effDpr);

                if (cfg.paused) {
                    f.captureFps = 0;
                    f.statusText = trText("Paused (last snapshot)", "Пауза (останній знімок)");
                } else {
                    const int shownFps = rollingFps > 0
                                             ? rollingFps
                                             : ThemeEngine::computeEffectiveFps(cfg.fpsLimit, cfg.monitorRefreshHz);
                    f.captureFps = shownFps;
                    f.statusText = QStringLiteral("%1 · %2 FPS%3")
                                       .arg(cachedLabel)
                                       .arg(shownFps)
                                       .arg(usedFastPath ? QString() : QStringLiteral(" (DWM)"));
                }

                if (cfg.wantPalette &&
                    std::chrono::duration_cast<std::chrono::milliseconds>(afterCap - lastPalette).count() >= 4000) {
                    lastPalette = afterCap;
                    f.hasPalette = true;
                    f.palette = ThemeEngine::extractWallpaperPalette(captured);
                }
            } else {
                f.hasBackdrop = false;
                f.captureFps = 0;
                f.statusText = cfg.paused
                                   ? trText("Paused", "Пауза")
                                   : trText("%1 (clear glass)", "%1 (прозоре скло)").arg(cachedLabel);
                if (cfg.wantPalette && !cachedPreviewPath.isEmpty() &&
                    std::chrono::duration_cast<std::chrono::milliseconds>(afterCap - lastPalette).count() >= 4000) {
                    lastPalette = afterCap;
                    QImageReader reader(cachedPreviewPath);
                    reader.setAutoTransform(true);
                    reader.setDecideFormatFromContent(true);
                    reader.setScaledSize(QSize(64, 64));
                    const QImage prevImg = reader.read();
                    if (!prevImg.isNull()) {
                        f.hasPalette = true;
                        f.palette = ThemeEngine::extractWallpaperPalette(prevImg);
                    }
                }
            }

            lastPostedLive = f.isLive;
            lastPostedStatus = f.statusText;
            postFrame(std::move(f));

            if (cfg.paused) {
                std::unique_lock lock(m_cfgMutex);
                m_cv.wait(lock, [&]() { return m_stop.load() || m_cfgVersion != seenVersion; });
                continue;
            }

            const double captureMs = std::chrono::duration<double, std::milli>(afterCap - captureStart).count();
            const int targetFps = cfg.wantBackdrop
                                      ? ThemeEngine::computeEffectiveFps(cfg.fpsLimit, cfg.monitorRefreshHz)
                                      : 1;
            const double targetMs = 1000.0 / std::max(1, targetFps);
            const double sleepMs = std::max(targetMs - captureMs, captureMs * 0.35);
            const int waitMs = std::clamp(static_cast<int>(std::lround(sleepMs)), 4, 2000);

            std::unique_lock lock(m_cfgMutex);
            m_cv.wait_for(lock, std::chrono::milliseconds(waitMs), [&]() {
                return m_stop.load() || m_cfgVersion != seenVersion;
            });
        }

        cropDib.release();
        fullDib.release();
    }

    ThemeEngine *m_owner = nullptr;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_framePending{false};
    std::mutex m_cfgMutex;
    std::condition_variable m_cv;
    uint64_t m_cfgVersion = 0;
    Config m_cfg;
    std::mutex m_frameMutex;
    PendingFrame m_pending;
    std::thread m_thread;
};
#endif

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
    connect(&I18n::instance(), &I18n::languageChanged, this, [this]() {
        updateLiveCaptureStatusSummary();
        emit liveCaptureStatusChanged();
    });

#ifdef Q_OS_WIN
    if (auto *app = QCoreApplication::instance()) {
        m_winThemeFilter = std::make_unique<WinThemeChangeFilter>([this]() {
            m_reloadDebounce.start();
        });
        app->installNativeEventFilter(m_winThemeFilter.get());
    }
    m_liveWorker = std::make_unique<LiveWallpaperWorker>(this);
#endif

    setupConfigWatcher();
    refreshFromEnvironment();
    updateLiveCaptureStatusSummary();
#ifdef Q_OS_WIN
    syncLiveWorkerConfig(/*requestSnapshot=*/true, /*invalidateDiscovery=*/true);
    m_liveWorker->start();
#endif
}

ThemeEngine::~ThemeEngine() {
#ifdef Q_OS_WIN
    if (m_liveWorker) {
        m_liveWorker->stop();
        m_liveWorker.reset();
    }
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
        {QStringLiteral("emerald"),  trText("Emerald", "Смарагд"),   QColor(0x62, 0xb8, 0x7e), QColor(0x8a, 0xd3, 0xa2)},
        {QStringLiteral("graphite"), trText("Monochrome", "Монохром"), QColor(0x8c, 0x96, 0xa3), QColor(0xe2, 0xe7, 0xee)},
        {QStringLiteral("cyan"),     trText("Ice", "Крига"),         QColor(0x38, 0xbd, 0xf8), QColor(0x81, 0x8c, 0xf8)},
        {QStringLiteral("indigo"),   trText("Indigo", "Індіго"),     QColor(0x81, 0x8c, 0xf8), QColor(0xc0, 0x84, 0xfc)},
        {QStringLiteral("amber"),    trText("Amber", "Бурштин"),     QColor(0xf5, 0x9e, 0x0b), QColor(0xfb, 0x71, 0x85)},
        {QStringLiteral("rose"),     trText("Ruby", "Рубін"),        QColor(0xf4, 0x3f, 0x5e), QColor(0xfb, 0x92, 0x3c)},
        {QStringLiteral("aurora"),   trText("Aurora", "Аврора"),     QColor(0x34, 0xd3, 0x99), QColor(0x38, 0xbd, 0xf8)},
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
    updateLiveCaptureStatusSummary();
#ifdef Q_OS_WIN
    syncLiveWorkerConfig(/*requestSnapshot=*/wantBackdrop, /*invalidateDiscovery=*/false);
#endif
    emit themeChanged();
}

void ThemeEngine::setScreenName(const QString &screenName) {
    if (m_screenName == screenName) {
        return;
    }
    m_screenName = screenName;
    refreshFromEnvironment();
#ifdef Q_OS_WIN
    syncLiveWorkerConfig(/*requestSnapshot=*/true, /*invalidateDiscovery=*/true);
#endif
}

int ThemeEngine::computeEffectiveFps(int fpsLimit, double monitorRefreshHz) {
    if (fpsLimit == 15 || fpsLimit == 30 || fpsLimit == 60 || fpsLimit == 120) {
        return fpsLimit;
    }
    if (monitorRefreshHz < 1.0 || !std::isfinite(monitorRefreshHz)) {
        return 60;
    }
    return std::clamp(static_cast<int>(std::lround(monitorRefreshHz)), 30, 120);
}

QRect ThemeEngine::computePaddedCropRect(const QRect &cardRect, const QRect &monitorRect, int padPx) {
    const int monW = std::max(64, monitorRect.width());
    const int monH = std::max(64, monitorRect.height());
    const int pad = std::max(0, padPx);

    QRect base = cardRect;
    if (!base.isValid() || base.width() < 2 || base.height() < 2) {
        base = QRect((monW - 240) / 2, (monH - 100) / 2, std::min(240, monW), std::min(100, monH));
    }

    int x0 = std::clamp(base.left() - pad, 0, monW - 1);
    int y0 = std::clamp(base.top() - pad, 0, monH - 1);
    int x1 = std::clamp(base.left() + base.width() + pad, x0 + 1, monW);
    int y1 = std::clamp(base.top() + base.height() + pad, y0 + 1, monH);

    int w = x1 - x0;
    int h = y1 - y0;
    if (w < 64 && monW >= 64) {
        const int need = 64 - w;
        x0 = std::max(0, x0 - need / 2);
        x1 = std::min(monW, x0 + 64);
        x0 = std::max(0, x1 - 64);
        w = x1 - x0;
    }
    if (h < 64 && monH >= 64) {
        const int need = 64 - h;
        y0 = std::max(0, y0 - need / 2);
        y1 = std::min(monH, y0 + 64);
        y0 = std::max(0, y1 - 64);
        h = y1 - y0;
    }
    return QRect(x0, y0, w, h);
}

double ThemeEngine::resolveMonitorRefreshHz() const {
    if (!m_screenName.isEmpty()) {
        for (QScreen *s : QGuiApplication::screens()) {
            if (s->name() == m_screenName && s->refreshRate() >= 20.0) {
                return s->refreshRate();
            }
        }
    }
    if (QScreen *primary = QGuiApplication::primaryScreen()) {
        if (primary->refreshRate() >= 20.0) {
            return primary->refreshRate();
        }
    }
    return 60.0;
}

void ThemeEngine::setPerformanceSettings(int fpsLimit, bool paused, bool pauseOnFullscreen) {
    int cleanFps = 0;
    if (fpsLimit == 15 || fpsLimit == 30 || fpsLimit == 60 || fpsLimit == 120) {
        cleanFps = fpsLimit;
    }
    const bool changed = (m_liveWallpaperFpsLimit != cleanFps) ||
                         (m_liveWallpaperPaused != paused) ||
                         (m_pauseLiveOnFullscreen != pauseOnFullscreen);
    if (!changed) {
        return;
    }
    const bool unpaused = m_liveWallpaperPaused && !paused;
    m_liveWallpaperFpsLimit = cleanFps;
    m_liveWallpaperPaused = paused;
    m_pauseLiveOnFullscreen = pauseOnFullscreen;
    updateLiveCaptureStatusSummary();
#ifdef Q_OS_WIN
    syncLiveWorkerConfig(/*requestSnapshot=*/unpaused || paused, /*invalidateDiscovery=*/false);
#else
    Q_UNUSED(unpaused);
#endif
    emit liveCaptureStatusChanged();
}

void ThemeEngine::setWidgetVisible(bool visible) {
    if (m_widgetVisible == visible) {
        return;
    }
    m_widgetVisible = visible;
    updateLiveCaptureStatusSummary();
#ifdef Q_OS_WIN
    syncLiveWorkerConfig(/*requestSnapshot=*/visible, /*invalidateDiscovery=*/false);
#endif
    emit liveCaptureStatusChanged();
}

QRect ThemeEngine::scaleRectForDpr(const QRect &logicalRect, double dpr) {
    if (!logicalRect.isValid() || logicalRect.width() < 1 || logicalRect.height() < 1) {
        return {};
    }
    const double s = std::max(1.0, dpr);
    return QRect(static_cast<int>(std::lround(logicalRect.x() * s)),
                 static_cast<int>(std::lround(logicalRect.y() * s)),
                 std::max(1, static_cast<int>(std::lround(logicalRect.width() * s))),
                 std::max(1, static_cast<int>(std::lround(logicalRect.height() * s))));
}

QRectF ThemeEngine::unscaleRectForDpr(const QRectF &physRect, double dpr) {
    if (!physRect.isValid() || physRect.width() < 1.0 || physRect.height() < 1.0) {
        return {};
    }
    const double inv = 1.0 / std::max(1.0, dpr);
    return QRectF(physRect.x() * inv,
                  physRect.y() * inv,
                  physRect.width() * inv,
                  physRect.height() * inv);
}

void ThemeEngine::setCardScreenRect(const QRect &screenCardRect, const QSize &screenSize, double dpr) {
    const double cleanDpr = (dpr >= 0.5 && std::isfinite(dpr)) ? dpr : 1.0;
    if (m_cardScreenRect == screenCardRect && m_cardScreenSize == screenSize &&
        std::abs(m_cardScreenDpr - cleanDpr) < 0.005) {
        return;
    }
    m_cardScreenRect = screenCardRect;
    m_cardScreenSize = screenSize;
    m_cardScreenDpr = cleanDpr;
#ifdef Q_OS_WIN
    syncLiveWorkerConfig(/*requestSnapshot=*/false, /*invalidateDiscovery=*/false);
#endif
}

void ThemeEngine::requestLiveSnapshot() {
#ifdef Q_OS_WIN
    if (m_liveWorker) {
        m_liveWorker->requestSnapshot();
    }
#endif
}

void ThemeEngine::updateLiveCaptureStatusSummary() {
#ifndef Q_OS_WIN
    const int effFps = computeEffectiveFps(m_liveWallpaperFpsLimit, resolveMonitorRefreshHz());
    if (m_isLiveWallpaper) {
        m_liveCaptureFps = m_widgetVisible ? effFps : 0;
        m_liveCaptureStatus = m_widgetVisible
                                  ? trText("Native KWin Blur (GPU · %1 Hz)", "Нативний KWin Blur (GPU · %1 Hz)").arg(effFps)
                                  : trText("Paused (widget hidden)", "Пауза (віджет сховано)");
    } else {
        m_liveCaptureFps = 0;
        m_liveCaptureStatus = trText("Static wallpaper", "Статичні шпалери");
    }
#else
    if (!m_winLiveActive) {
        m_liveCaptureFps = 0;
        m_liveCaptureStatus = trText("Static wallpaper", "Статичні шпалери");
    } else if (!m_widgetVisible) {
        m_liveCaptureFps = 0;
        m_liveCaptureStatus = trText("Paused (widget hidden)", "Пауза (віджет сховано)");
    } else if (m_liveWallpaperPaused) {
        m_liveCaptureFps = 0;
        m_liveCaptureStatus = trText("Paused", "Пауза");
    }
#endif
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
            m_backdropSourceRect = QRectF();
            ++m_wallpaperRevision;
#ifdef __GLIBC__
            ::malloc_trim(0);
#endif
        }
    }
    recomputeResolvedColors();
    updateLiveCaptureStatusSummary();
#ifdef Q_OS_WIN
    syncLiveWorkerConfig(/*requestSnapshot=*/true, /*invalidateDiscovery=*/true);
#endif
    emit themeChanged();
    emit liveCaptureStatusChanged();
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

QString ThemeEngine::parseWallpaperEngineProjectPreview(const QString &projectOrAssetPath,
                                                        QString *outTitle) {
    if (outTitle) {
        outTitle->clear();
    }
    QString raw = projectOrAssetPath.trimmed();
    if (raw.isEmpty()) {
        return {};
    }
    // Strip KDE Wallpaper Engine plugin suffix like "+scene", "+video", "+web"
    const int plusIdx = raw.lastIndexOf(QLatin1Char('+'));
    if (plusIdx > 0 && plusIdx > raw.lastIndexOf(QLatin1Char('/')) &&
        plusIdx > raw.lastIndexOf(QLatin1Char('\\'))) {
        const QString suffix = raw.mid(plusIdx + 1).toLower();
        if (suffix == QLatin1String("scene") || suffix == QLatin1String("video") ||
            suffix == QLatin1String("web") || suffix == QLatin1String("application")) {
            raw = raw.left(plusIdx);
        }
    }
    if (raw.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        raw = QUrl(raw).toLocalFile();
    }
    raw = QDir::cleanPath(raw);

    const QFileInfo fi(raw);
    QDir projectDir;
    QString projectJsonPath;
    if (fi.isFile()) {
        const QString ext = fi.suffix().toLower();
        if (ext == QLatin1String("png") || ext == QLatin1String("jpg") ||
            ext == QLatin1String("jpeg") || ext == QLatin1String("webp") ||
            ext == QLatin1String("bmp")) {
            return fi.absoluteFilePath();
        }
        projectDir = fi.dir();
        if (fi.fileName().compare(QLatin1String("project.json"), Qt::CaseInsensitive) == 0) {
            projectJsonPath = fi.absoluteFilePath();
        } else if (projectDir.exists(QStringLiteral("project.json"))) {
            projectJsonPath = projectDir.filePath(QStringLiteral("project.json"));
        }
    } else if (fi.isDir()) {
        projectDir = QDir(fi.absoluteFilePath());
        if (projectDir.exists(QStringLiteral("project.json"))) {
            projectJsonPath = projectDir.filePath(QStringLiteral("project.json"));
        }
    } else if (fi.dir().exists()) {
        // WallpaperSource may reference an internal asset (e.g. scene.pkg) inside the project dir
        projectDir = fi.dir();
        if (projectDir.exists(QStringLiteral("project.json"))) {
            projectJsonPath = projectDir.filePath(QStringLiteral("project.json"));
        }
    } else {
        return {};
    }

    if (!projectJsonPath.isEmpty()) {
        QFile pf(projectJsonPath);
        if (pf.open(QIODevice::ReadOnly)) {
            const QJsonDocument doc = QJsonDocument::fromJson(pf.readAll());
            if (doc.isObject()) {
                const QJsonObject obj = doc.object();
                if (outTitle) {
                    *outTitle = obj.value(QStringLiteral("title")).toString().trimmed();
                }
                const QString previewRel = obj.value(QStringLiteral("preview")).toString().trimmed();
                if (!previewRel.isEmpty()) {
                    const QString previewAbs = QFileInfo(previewRel).isAbsolute()
                                                   ? previewRel
                                                   : projectDir.filePath(previewRel);
                    if (QFileInfo::exists(previewAbs)) {
                        return QFileInfo(previewAbs).absoluteFilePath();
                    }
                }
            }
        }
    }

    // Fallback: look for standard preview.* files in the wallpaper directory
    const QStringList candidates = {
        QStringLiteral("preview.jpg"),
        QStringLiteral("preview.png"),
        QStringLiteral("preview.webp"),
        QStringLiteral("preview.gif"),
        QStringLiteral("preview.jpeg"),
    };
    for (const QString &name : candidates) {
        const QString p = projectDir.filePath(name);
        if (QFileInfo::exists(p)) {
            return QFileInfo(p).absoluteFilePath();
        }
    }
    return {};
}

QString ThemeEngine::parseWallpaperEngineConfig(const QString &configJsonPath,
                                                int monitorIndex,
                                                const QString &userName,
                                                QString *outTitle) {
    if (outTitle) {
        outTitle->clear();
    }
    QFile f(configJsonPath);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return {};
    }
    const QJsonObject root = doc.object();

    auto extractSelected = [](const QJsonObject &userObj) -> QJsonObject {
        return userObj.value(QStringLiteral("general")).toObject()
            .value(QStringLiteral("wallpaperconfig")).toObject()
            .value(QStringLiteral("selectedwallpapers")).toObject();
    };

    QJsonObject selected;
    if (!userName.isEmpty()) {
        for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
            if (it.key().compare(userName, Qt::CaseInsensitive) == 0 && it.value().isObject()) {
                selected = extractSelected(it.value().toObject());
                break;
            }
        }
    }
    if (selected.isEmpty()) {
        for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
            if (it.key().startsWith(QLatin1Char('?')) || !it.value().isObject()) {
                continue;
            }
            const QJsonObject cand = extractSelected(it.value().toObject());
            if (!cand.isEmpty()) {
                selected = cand;
                break;
            }
        }
    }
    if (selected.isEmpty()) {
        return {};
    }

    const QString monKey = QStringLiteral("Monitor%1").arg(std::max(0, monitorIndex));
    QString wpFile;
    auto tryKey = [&](const QString &k) {
        if (!wpFile.isEmpty()) {
            return;
        }
        const QJsonValue v = selected.value(k);
        if (v.isObject()) {
            const QString file = v.toObject().value(QStringLiteral("file")).toString().trimmed();
            if (!file.isEmpty()) {
                wpFile = file;
            }
        }
    };

    tryKey(monKey);
    if (wpFile.isEmpty()) {
        for (auto it = selected.constBegin(); it != selected.constEnd(); ++it) {
            if (it.key().startsWith(monKey, Qt::CaseInsensitive) && it.value().isObject()) {
                const QString file = it.value().toObject().value(QStringLiteral("file")).toString().trimmed();
                if (!file.isEmpty()) {
                    wpFile = file;
                    break;
                }
            }
        }
    }
    tryKey(QStringLiteral("Monitor0"));
    if (wpFile.isEmpty()) {
        for (auto it = selected.constBegin(); it != selected.constEnd(); ++it) {
            if (it.value().isObject()) {
                const QString file = it.value().toObject().value(QStringLiteral("file")).toString().trimmed();
                if (!file.isEmpty()) {
                    wpFile = file;
                    break;
                }
            }
        }
    }

    if (wpFile.isEmpty()) {
        return {};
    }
    return parseWallpaperEngineProjectPreview(wpFile, outTitle);
}

bool ThemeEngine::isBackdropSignificantlyDifferent(const QImage &a, const QImage &b) {
    if (a.isNull() != b.isNull()) {
        return true;
    }
    if (a.isNull()) {
        return false;
    }
    if (a.size() != b.size()) {
        return true;
    }

    const QImage imgA = (a.format() == QImage::Format_RGB32 || a.format() == QImage::Format_ARGB32)
                            ? a
                            : a.convertToFormat(QImage::Format_RGB32);
    const QImage imgB = (b.format() == QImage::Format_RGB32 || b.format() == QImage::Format_ARGB32)
                            ? b
                            : b.convertToFormat(QImage::Format_RGB32);
    const int w = imgA.width();
    const int h = imgA.height();
    if (w < 2 || h < 2) {
        return true;
    }

    constexpr int kCols = 16;
    constexpr int kRows = 9;
    double sumDelta = 0.0;
    int maxDelta = 0;
    int samples = 0;
    for (int r = 0; r < kRows; ++r) {
        const int y = ((r * 2 + 1) * h) / (kRows * 2);
        const auto *rowA = reinterpret_cast<const QRgb *>(imgA.constScanLine(y));
        const auto *rowB = reinterpret_cast<const QRgb *>(imgB.constScanLine(y));
        for (int c = 0; c < kCols; ++c) {
            const int x = ((c * 2 + 1) * w) / (kCols * 2);
            const QRgb ca = rowA[x];
            const QRgb cb = rowB[x];
            const int dr = std::abs(qRed(ca) - qRed(cb));
            const int dg = std::abs(qGreen(ca) - qGreen(cb));
            const int db = std::abs(qBlue(ca) - qBlue(cb));
            const int delta = std::max({dr, dg, db});
            sumDelta += static_cast<double>(dr + dg + db) / 3.0;
            maxDelta = std::max(maxDelta, delta);
            ++samples;
        }
    }
    if (samples <= 0) {
        return true;
    }
    return (sumDelta / static_cast<double>(samples)) >= 2.2 || maxDelta >= 14;
}

PlasmaWallpaperInfo ThemeEngine::parsePlasmaWallpaperInfo(const QString &appletsrcPath,
                                                          int screenIndex) {
    PlasmaWallpaperInfo info;
    info.fillMode = 2; // KDE Plasma default: KeepAspectRatioByExpanding (Scaled and Cropped)
    QFile f(appletsrcPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return info;
    }

    struct PluginEntry {
        QString imageRaw;
        QString wallpaperSource;
        QString wallpaperWorkDir;
        int fillMode = 2;
    };
    struct ContainmentInfo {
        int lastScreen = -1;
        QString plugin;
        QString wallpaperPlugin;
        QMap<QString, PluginEntry> wpEntries;
    };
    QMap<int, ContainmentInfo> containments;

    static const QRegularExpression reContainment(QStringLiteral(R"(^\[Containments\]\[(\d+)\]$)"));
    static const QRegularExpression reWallpaper(
        QStringLiteral(R"(^\[Containments\]\[(\d+)\]\[Wallpaper\]\[([^\]]+)\]\[General\]$)"));

    QTextStream ts(&f);
    int curId = -1;
    QString curWpPlugin;

    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('['))) {
            curId = -1;
            curWpPlugin.clear();
            if (auto m = reContainment.match(line); m.hasMatch()) {
                curId = m.captured(1).toInt();
            } else if (auto mw = reWallpaper.match(line); mw.hasMatch()) {
                curId = mw.captured(1).toInt();
                curWpPlugin = mw.captured(2);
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

        if (curWpPlugin.isEmpty()) {
            if (key == QLatin1String("lastScreen")) {
                containments[curId].lastScreen = val.toInt();
            } else if (key == QLatin1String("plugin")) {
                containments[curId].plugin = val;
            } else if (key == QLatin1String("wallpaperplugin")) {
                containments[curId].wallpaperPlugin = val;
            }
        } else {
            PluginEntry &entry = containments[curId].wpEntries[curWpPlugin];
            if (key == QLatin1String("Image")) {
                entry.imageRaw = val;
            } else if (key == QLatin1String("WallpaperSource")) {
                entry.wallpaperSource = val;
            } else if (key == QLatin1String("WallpaperWorkDir")) {
                entry.wallpaperWorkDir = val;
            } else if (key == QLatin1String("FillMode")) {
                bool ok = false;
                const int fm = val.toInt(&ok);
                if (ok) {
                    entry.fillMode = fm;
                }
            }
        }
    }

    auto isDesktopContainment = [](const ContainmentInfo &c) {
        const bool desktopType = c.plugin.isEmpty() ||
                                 c.plugin.contains(QLatin1String("desktop"), Qt::CaseInsensitive) ||
                                 c.plugin.contains(QLatin1String("folder"), Qt::CaseInsensitive);
        return desktopType && (!c.wallpaperPlugin.isEmpty() || !c.wpEntries.isEmpty());
    };

    auto resolveContainment = [](const ContainmentInfo &c) -> PlasmaWallpaperInfo {
        PlasmaWallpaperInfo out;
        out.fillMode = 2;
        const QString activePlugin = c.wallpaperPlugin.isEmpty()
                                         ? QStringLiteral("org.kde.image")
                                         : c.wallpaperPlugin;
        if (activePlugin == QLatin1String("org.kde.image")) {
            const PluginEntry entry = c.wpEntries.value(QStringLiteral("org.kde.image"));
            out.imagePath = resolveWallpaperFile(entry.imageRaw);
            out.fillMode = entry.fillMode;
            out.isLive = false;
            return out;
        }

        // Non-static wallpaper plugin (Wallpaper Engine KDE, Smart Video Wallpaper, Shader, Slideshow, etc.)
        // Never fall back to stale [Wallpaper][org.kde.image] default wallpaper!
        out.isLive = true;
        const PluginEntry entry = c.wpEntries.value(activePlugin);
        out.fillMode = entry.fillMode;

        if (activePlugin.contains(QLatin1String("wallpaperEngine"), Qt::CaseInsensitive)) {
            QString weTitle;
            if (!entry.wallpaperSource.isEmpty()) {
                out.imagePath = parseWallpaperEngineProjectPreview(entry.wallpaperSource, &weTitle);
            }
            if (out.imagePath.isEmpty() && !entry.wallpaperWorkDir.isEmpty()) {
                out.imagePath = parseWallpaperEngineProjectPreview(entry.wallpaperWorkDir, &weTitle);
            }
            out.displayLabel = weTitle.isEmpty()
                                   ? QStringLiteral("Wallpaper Engine (Live)")
                                   : QStringLiteral("Wallpaper Engine · %1").arg(weTitle);
            return out;
        }

        if (!entry.imageRaw.isEmpty()) {
            out.imagePath = resolveWallpaperFile(entry.imageRaw);
        }
        out.displayLabel = trText("Live wallpaper", "Живі шпалери (Live)");
        return out;
    };

    // 1. Exact screen match (prefer highest containment id if multiple exist)
    if (screenIndex >= 0) {
        PlasmaWallpaperInfo bestMatch;
        bool foundExact = false;
        for (auto it = containments.constBegin(); it != containments.constEnd(); ++it) {
            if (it->lastScreen == screenIndex && isDesktopContainment(*it)) {
                const PlasmaWallpaperInfo cand = resolveContainment(*it);
                if (cand.isLive || !cand.imagePath.isEmpty()) {
                    bestMatch = cand;
                    foundExact = true;
                }
            }
        }
        if (foundExact) {
            return bestMatch;
        }
    }

    // 2. Fallback: active desktop containment with screen >= 0, preferring live or user images
    PlasmaWallpaperInfo anyDesktop;
    bool hasAny = false;
    PlasmaWallpaperInfo preferred;
    bool hasPreferred = false;
    for (auto it = containments.constBegin(); it != containments.constEnd(); ++it) {
        if (!isDesktopContainment(*it)) {
            continue;
        }
        const PlasmaWallpaperInfo cand = resolveContainment(*it);
        if (!cand.isLive && cand.imagePath.isEmpty()) {
            continue;
        }
        if (it->lastScreen >= 0) {
            anyDesktop = cand;
            hasAny = true;
            if (cand.isLive || !cand.imagePath.startsWith(QLatin1String("/usr/share/"))) {
                preferred = cand;
                hasPreferred = true;
            }
        } else if (!hasAny) {
            anyDesktop = cand;
            hasAny = true;
        }
    }
    return hasPreferred ? preferred : anyDesktop;
}

QString ThemeEngine::parsePlasmaWallpaperFromConfig(const QString &appletsrcPath,
                                                    int screenIndex,
                                                    int *outFillMode) {
    const PlasmaWallpaperInfo info = parsePlasmaWallpaperInfo(appletsrcPath, screenIndex);
    if (outFillMode) {
        *outFillMode = info.fillMode;
    }
    return info.imagePath;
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

#ifdef Q_OS_WIN
void ThemeEngine::syncLiveWorkerConfig(bool requestSnapshot, bool invalidateDiscovery) {
    if (!m_liveWorker) {
        return;
    }
    LiveWallpaperWorker::Config cfg;
    cfg.screenName = m_screenName;
    cfg.cardScreenRect = m_cardScreenRect;
    cfg.screenSize = m_cardScreenSize;
    cfg.dpr = m_cardScreenDpr;
    cfg.widgetVisible = m_widgetVisible;
    cfg.wantBackdrop = needsWallpaperBackdrop();
    cfg.wantPalette = (m_appearance.themeMode == QLatin1String("wallpaper") ||
                       m_appearance.gradientSource == QLatin1String("wallpaper"));
    cfg.fpsLimit = m_liveWallpaperFpsLimit;
    cfg.paused = m_liveWallpaperPaused;
    cfg.pauseOnFullscreen = m_pauseLiveOnFullscreen;
    cfg.monitorRefreshHz = resolveMonitorRefreshHz();
    cfg.snapshotRequested = requestSnapshot;
    cfg.discoveryInvalidated = invalidateDiscovery;
    m_liveWorker->updateConfig(cfg);
}

void ThemeEngine::consumePendingLiveFrame() {
    if (!m_liveWorker) {
        return;
    }
    const auto frame = m_liveWorker->takePendingFrame();
    if (!frame.hasData) {
        return;
    }

    const bool statusChanged = (m_liveCaptureFps != frame.captureFps) ||
                               (m_liveCaptureStatus != frame.statusText) ||
                               (m_isLiveWallpaper != frame.isLive);
    m_liveCaptureFps = frame.captureFps;
    m_liveCaptureStatus = frame.statusText;

    if (!frame.isLive) {
        const bool wasLive = m_winLiveActive;
        m_winLiveActive = false;
        m_isLiveWallpaper = false;
        m_backdropSourceRect = QRectF();
        if (wasLive) {
            refreshFromEnvironment();
        } else if (statusChanged) {
            emit liveCaptureStatusChanged();
        }
        return;
    }

    const bool justActivated = !m_winLiveActive;
    m_winLiveActive = true;
    m_isLiveWallpaper = true;

    const bool labelChanged = !frame.displayLabel.isEmpty() && (m_wallpaperFileName != frame.displayLabel);
    if (!frame.displayLabel.isEmpty()) {
        m_wallpaperFileName = frame.displayLabel;
        m_wallpaperPath = frame.previewPath.isEmpty() ? frame.displayLabel : frame.previewPath;
    }
    m_wallpaperFillMode = 0;

    bool needThemeEmit = justActivated || labelChanged || frame.forceThemeEmit;
    if (frame.hasPalette && frame.palette.valid) {
        auto colorDist = [](const QColor &x, const QColor &y) -> int {
            return std::abs(x.red() - y.red()) +
                   std::abs(x.green() - y.green()) +
                   std::abs(x.blue() - y.blue());
        };
        const bool shifted = (m_wallpaperPalette.valid != frame.palette.valid) ||
                             (m_wallpaperPalette.isLight != frame.palette.isLight) ||
                             colorDist(m_wallpaperPalette.accent1, frame.palette.accent1) >= 24 ||
                             colorDist(m_wallpaperPalette.accent2, frame.palette.accent2) >= 24 ||
                             colorDist(m_wallpaperPalette.surfaceTint, frame.palette.surfaceTint) >= 20;
        if (shifted || !m_wallpaperPalette.valid) {
            m_wallpaperPalette = frame.palette;
            needThemeEmit = true;
        }
    }

    bool backdropUpdated = false;
    if (frame.hasBackdrop && !frame.backdrop.isNull()) {
        m_wallpaperBackdrop = frame.backdrop;
        m_backdropSourceRect = frame.backdropSourceRect;
        ++m_wallpaperRevision;
        backdropUpdated = true;
    } else if (!needsWallpaperBackdrop() && !m_wallpaperBackdrop.isNull()) {
        m_wallpaperBackdrop = QImage();
        m_backdropSourceRect = QRectF();
        ++m_wallpaperRevision;
        backdropUpdated = true;
    }

    if (needThemeEmit) {
        recomputeResolvedColors();
        emit themeChanged();
    } else if (backdropUpdated) {
        emit backdropChanged();
    }
    if (statusChanged) {
        emit liveCaptureStatusChanged();
    }
}

bool ThemeEngine::tryReadWindowsLiveWallpaper(bool keepBackdrop,
                                              bool allowWhenOccluded,
                                              bool fromPollTimer) {
    RECT monRect{};
    int monIdx = 0;
    if (!resolveWindowsTargetMonitor(m_screenName, monRect, monIdx)) {
        return false;
    }

    const std::vector<WinLiveTarget> targets = discoverWindowsLiveWallpapers(monRect);
    if (targets.empty()) {
        m_winLiveActive = false;
        m_isLiveWallpaper = false;
        m_backdropSourceRect = QRectF();
        return false;
    }

    const bool justActivated = !m_winLiveActive;
    m_winLiveActive = true;
    m_isLiveWallpaper = true;

    const bool wantPalette =
        m_appearance.themeMode == QLatin1String("wallpaper") ||
        m_appearance.gradientSource == QLatin1String("wallpaper");

    if (!keepBackdrop && !wantPalette) {
        if (!m_wallpaperBackdrop.isNull()) {
            m_wallpaperBackdrop = QImage();
            m_backdropSourceRect = QRectF();
            ++m_wallpaperRevision;
        }
        return true;
    }

    if (fromPollTimer && !allowWhenOccluded && !justActivated &&
        isWindowsMonitorOccludedByApp(monRect)) {
        return true;
    }

    const int maxEdge = keepBackdrop ? 640 : 96;
    QImage captured;
    const WinLiveTarget *matchedTarget = &targets.front();
    for (const auto &t : targets) {
        captured = captureLiveWindowForMonitor(t.hwnd, t.rect, monRect, maxEdge);
        if (!captured.isNull()) {
            matchedTarget = &t;
            break;
        }
    }

    const QString baseLabel = friendlyLiveWallpaperName(matchedTarget->exeLower);
    QString weTitle;
    QString wePreviewPath;
    if (baseLabel == QLatin1String("Wallpaper Engine")) {
        const QString cfgPath = findWallpaperEngineConfigNearProcess(matchedTarget->exePath);
        if (!cfgPath.isEmpty()) {
            wePreviewPath = parseWallpaperEngineConfig(
                cfgPath, monIdx, qEnvironmentVariable("USERNAME"), &weTitle);
        }
    }
    const QString displayLabel = weTitle.isEmpty()
                                     ? QStringLiteral("%1 (Live)").arg(baseLabel)
                                     : QStringLiteral("%1 · %2").arg(baseLabel, weTitle);

    auto paletteShifted = [](const WallpaperPalette &a, const WallpaperPalette &b) -> bool {
        if (a.valid != b.valid || a.isLight != b.isLight) {
            return true;
        }
        auto colorDist = [](const QColor &x, const QColor &y) -> int {
            return std::abs(x.red() - y.red()) +
                   std::abs(x.green() - y.green()) +
                   std::abs(x.blue() - y.blue());
        };
        return colorDist(a.accent1, b.accent1) >= 24 ||
               colorDist(a.accent2, b.accent2) >= 24 ||
               colorDist(a.surfaceTint, b.surfaceTint) >= 20;
    };

    if (!captured.isNull()) {
        const bool labelChanged = (m_wallpaperFileName != displayLabel);
        const bool backdropChangedNow =
            keepBackdrop && isBackdropSignificantlyDifferent(m_wallpaperBackdrop, captured);
        if (fromPollTimer && !justActivated && !labelChanged &&
            (!keepBackdrop || !backdropChangedNow) &&
            (!wantPalette || (m_wallpaperPalette.valid &&
                              m_lastPaletteRefresh.isValid() &&
                              m_lastPaletteRefresh.elapsed() < 4000))) {
            return true;
        }

        m_wallpaperPath = displayLabel;
        m_wallpaperFileName = displayLabel;
        m_wallpaperFillMode = 0; // Exact 1:1 monitor-aligned capture

        bool needFullThemeEmit = justActivated || labelChanged || !m_wallpaperPalette.valid;
        if (needFullThemeEmit || !fromPollTimer ||
            !m_lastPaletteRefresh.isValid() || m_lastPaletteRefresh.elapsed() >= 4000) {
            const WallpaperPalette nextPal = extractWallpaperPalette(captured);
            if (paletteShifted(m_wallpaperPalette, nextPal)) {
                m_wallpaperPalette = nextPal;
                needFullThemeEmit = true;
            } else if (!m_wallpaperPalette.valid) {
                m_wallpaperPalette = nextPal;
            }
            m_lastPaletteRefresh.restart();
        }

        if (keepBackdrop) {
            m_wallpaperBackdrop = captured;
            m_backdropSourceRect = QRectF();
            ++m_wallpaperRevision;
        } else if (!m_wallpaperBackdrop.isNull()) {
            m_wallpaperBackdrop = QImage();
            m_backdropSourceRect = QRectF();
            ++m_wallpaperRevision;
        }

        if (fromPollTimer) {
            if (needFullThemeEmit) {
                recomputeResolvedColors();
                emit themeChanged();
            } else if (backdropChangedNow) {
                emit backdropChanged();
            }
        }
        return true;
    }

    // Live wallpaper IS active, but PrintWindow could not grab GPU frames (e.g. protected swapchain).
    // NEVER fall back to Windows' static default wallpaper — clear backdrop for translucent glass
    // and extract adaptive colors from Wallpaper Engine's project preview if available.
    const bool hadBackdrop = !m_wallpaperBackdrop.isNull();
    const bool labelChanged = (m_wallpaperFileName != displayLabel);
    m_wallpaperPath = wePreviewPath.isEmpty() ? displayLabel : wePreviewPath;
    m_wallpaperFileName = displayLabel;
    m_wallpaperFillMode = 2;
    if (hadBackdrop) {
        m_wallpaperBackdrop = QImage();
        ++m_wallpaperRevision;
    }

    bool paletteUpdated = false;
    if (!wePreviewPath.isEmpty() &&
        (!m_wallpaperPalette.valid || justActivated || labelChanged || !fromPollTimer)) {
        QImageReader reader(wePreviewPath);
        reader.setAutoTransform(true);
        reader.setDecideFormatFromContent(true);
        reader.setScaledSize(QSize(96, 96));
        const QImage previewImg = reader.read();
        if (!previewImg.isNull()) {
            const WallpaperPalette nextPal = extractWallpaperPalette(previewImg);
            if (paletteShifted(m_wallpaperPalette, nextPal)) {
                m_wallpaperPalette = nextPal;
                paletteUpdated = true;
            }
            m_lastPaletteRefresh.restart();
        }
    }

    if (fromPollTimer && (justActivated || hadBackdrop || labelChanged || paletteUpdated)) {
        recomputeResolvedColors();
        emit themeChanged();
    }
    return true;
}
#endif

void ThemeEngine::readWallpaper(bool keepBackdrop) {
#ifdef Q_OS_WIN
    {
        // Fast non-blocking check: if a live wallpaper window exists on this monitor,
        // never run synchronous PrintWindow on the UI thread — delegate capture to LiveWallpaperWorker.
        RECT monRect{};
        int monIdx = 0;
        if (resolveWindowsTargetMonitor(m_screenName, monRect, monIdx) &&
            !discoverWindowsLiveWallpapers(monRect).empty()) {
            m_winLiveActive = true;
            m_isLiveWallpaper = true;
            syncLiveWorkerConfig(/*requestSnapshot=*/keepBackdrop, /*invalidateDiscovery=*/true);
            return;
        }
        m_winLiveActive = false;
    }
#else
    {
        const QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
        if (!cfgDir.isEmpty()) {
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
                const PlasmaWallpaperInfo info = parsePlasmaWallpaperInfo(plasmaRc, screenIdx);
                if (info.isLive) {
                    m_isLiveWallpaper = true;
                    m_wallpaperPath = info.imagePath;
                    m_wallpaperFileName = info.displayLabel.isEmpty()
                                              ? trText("Live wallpaper", "Живі шпалери (Live)")
                                              : info.displayLabel;
                    m_wallpaperFillMode = info.fillMode;
                    // On KDE Wayland, keep backdrop null for live wallpaper plugins so KWin
                    // compositor blur-behind renders the live animated wallpaper in real time.
                    if (!m_wallpaperBackdrop.isNull()) {
                        m_wallpaperBackdrop = QImage();
                    }
                    if (!info.imagePath.isEmpty()) {
                        QImageReader reader(info.imagePath);
                        reader.setAutoTransform(true);
                        reader.setDecideFormatFromContent(true);
                        reader.setScaledSize(QSize(96, 96));
                        const QImage previewImg = reader.read();
                        m_wallpaperPalette = extractWallpaperPalette(previewImg);
                    } else {
                        m_wallpaperPalette = WallpaperPalette{};
                    }
                    ++m_wallpaperRevision;
#ifdef __GLIBC__
                    ::malloc_trim(0);
#endif
                    return;
                }
            }
        }
    }
#endif

    m_isLiveWallpaper = false;
    m_backdropSourceRect = QRectF();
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
