#include "ui/DesktopWidgetWindow.h"

#include "core/I18n.h"
#include "core/LiquidGlassRenderer.h"
#include "core/UserProfileStore.h"
#include "core/WebHubLauncher.h"
#include "core/WidgetLayoutEngine.h"

#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <cwchar>
#include <functional>
#include <iterator>
#include <windows.h>
#else
#include <KWindowEffects>
#include <LayerShellQt/Window>
#endif

#include <QApplication>
#include <QCursor>
#include <QEasingCurve>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QPainterPath>
#include <QRegion>
#include <QScreen>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace bw {

#ifdef Q_OS_WIN
namespace {

HWND findDesktopShellTopHost() {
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

    // Locate the highest-Z desktop shell / live-wallpaper host window so BatteryWidget
    // stays strictly ABOVE desktop icons, Progman, WorkerW, and live wallpapers (Wallpaper
    // Engine / Lively / Sucrose) while remaining strictly BELOW all normal app windows.
    HWND topShell = nullptr;
    for (HWND w = GetTopWindow(nullptr); w != nullptr; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!IsWindowVisible(w)) {
            continue;
        }
        if (w == hProgman || w == hDefViewHost) {
            topShell = w;
            break;
        }
        wchar_t cls[32]{};
        if (GetClassNameW(w, cls, static_cast<int>(std::size(cls))) > 0 &&
            std::wcscmp(cls, L"WorkerW") == 0) {
            if (FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr) {
                topShell = w;
                break;
            }
            if (FindWindowExW(w, nullptr, nullptr, nullptr) != nullptr) {
                RECT wr{};
                if (GetWindowRect(w, &wr) &&
                    (wr.right - wr.left) >= 640 && (wr.bottom - wr.top) >= 360) {
                    topShell = w;
                    break;
                }
            }
        }
    }
    return topShell ? topShell : (hDefViewHost ? hDefViewHost : hProgman);
}

bool isShellAboveTarget(HWND targetHwnd, HWND shellHost) {
    if (!targetHwnd || !shellHost) {
        return false;
    }
    for (HWND w = GetWindow(targetHwnd, GW_HWNDPREV); w != nullptr; w = GetWindow(w, GW_HWNDPREV)) {
        if (w == shellHost) {
            return true;
        }
    }
    return false;
}

HWND computeDesktopInsertAfter(HWND targetHwnd, bool *alreadyPinned = nullptr) {
    if (alreadyPinned) {
        *alreadyPinned = false;
    }
    HWND shellHost = findDesktopShellTopHost();
    if (!shellHost) {
        return HWND_BOTTOM;
    }
    HWND above = GetWindow(shellHost, GW_HWNDPREV);
    if (above == targetHwnd) {
        if (alreadyPinned) {
            *alreadyPinned = true;
        }
        above = GetWindow(above, GW_HWNDPREV);
    }
    return above ? above : HWND_TOP;
}

class WinDesktopPinFilter : public QAbstractNativeEventFilter {
public:
    WinDesktopPinFilter(HWND targetHwnd, std::function<void()> onWorkareaChanged)
        : m_targetHwnd(targetHwnd), m_onWorkareaChanged(std::move(onWorkareaChanged)) {}

    void setTargetHwnd(HWND hwnd) { m_targetHwnd = hwnd; }

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override {
        if (eventType != QByteArrayLiteral("windows_generic_MSG") || !message) {
            return false;
        }
        const auto *msg = static_cast<const MSG *>(message);
        if (m_targetHwnd && msg->hwnd == m_targetHwnd) {
            if (msg->message == WM_WINDOWPOSCHANGING) {
                auto *wp = reinterpret_cast<WINDOWPOS *>(msg->lParam);
                if (wp && !(wp->flags & SWP_NOZORDER)) {
                    bool alreadyPinned = false;
                    HWND insertAfter = computeDesktopInsertAfter(m_targetHwnd, &alreadyPinned);
                    if (alreadyPinned) {
                        wp->flags |= SWP_NOZORDER;
                    } else {
                        wp->hwndInsertAfter = insertAfter;
                    }
                }
                return false;
            }
            if (msg->message == WM_MOUSEACTIVATE) {
                if (result) {
                    *result = MA_NOACTIVATE;
                }
                return true;
            }
        }
        if (msg->message == WM_DISPLAYCHANGE ||
            (msg->message == WM_SETTINGCHANGE && msg->wParam == SPI_SETWORKAREA)) {
            if (m_onWorkareaChanged) {
                m_onWorkareaChanged();
            }
        }
        return false;
    }

private:
    HWND m_targetHwnd = nullptr;
    std::function<void()> m_onWorkareaChanged;
};

} // namespace
#endif

DesktopWidgetWindow::DesktopWidgetWindow(DeviceManager *deviceManager,
                                         ThemeEngine *themeEngine,
                                         QObject *parent)
    : QObject(parent),
      m_deviceManager(deviceManager),
      m_themeEngine(themeEngine),
      m_view(std::make_unique<WidgetCanvasWindow>(deviceManager, themeEngine)) {
    const AppConfig cfg = m_deviceManager->currentConfig();
    m_screenName = cfg.screenName;
    if (cfg.windowX >= 0 && cfg.windowY >= 0) {
        m_x = cfg.windowX;
        m_y = cfg.windowY;
        m_hasSavedPos = true;
    }

    if (m_themeEngine) {
        m_themeEngine->setScreenName(m_screenName);
        connect(m_themeEngine, &ThemeEngine::themeChanged, this, [this]() {
            applyTooltipTheme();
            updateBlurAndInputMask(true);
#ifdef Q_OS_WIN
            pinToDesktopLayer();
#endif
        });
    }

    m_surfaceWidth = m_view->surfaceWidth();
    m_surfaceHeight = m_view->surfaceHeight();
    m_cardWidth = m_view->targetWidth();
    m_cardHeight = m_view->targetHeight();

    connect(m_view.get(), &WidgetCanvasWindow::surfaceSizeChanged, this, &DesktopWidgetWindow::updateSurfaceSize);
    connect(m_view.get(), &WidgetCanvasWindow::cardRectChanged, this, &DesktopWidgetWindow::updateCardRect);
    connect(m_view.get(), &WidgetCanvasWindow::framePainted, this, [this]() {
        if ((m_isDragging || m_isResizing) && m_awaitingFrameSwap) {
            // Queue compositor sync AFTER QBackingStore::flush() commits wl_surface + setMargins,
            // so QtWayland holds the next UpdateRequest until KWin actually presents the moved frame.
            QMetaObject::invokeMethod(this, [this]() {
                if ((m_isDragging || m_isResizing) && m_awaitingFrameSwap && m_view) {
                    m_view->requestCompositorSync();
                }
            }, Qt::QueuedConnection);
        }
    });
    connect(m_view.get(), &WidgetCanvasWindow::compositorFramePresented, this, [this]() {
        m_awaitingFrameSwap = false;
    });
    connect(m_view.get(), &WidgetCanvasWindow::dragStarted, this, &DesktopWidgetWindow::beginDrag);
    connect(m_view.get(), &WidgetCanvasWindow::dragMoved, this, &DesktopWidgetWindow::dragBy);
    connect(m_view.get(), &WidgetCanvasWindow::dragEnded, this, &DesktopWidgetWindow::endDrag);
    connect(m_view.get(), &WidgetCanvasWindow::resizeStarted, this, &DesktopWidgetWindow::beginResize);
    connect(m_view.get(), &WidgetCanvasWindow::resizeMoved, this, &DesktopWidgetWindow::resizeTo);
    connect(m_view.get(), &WidgetCanvasWindow::resizeEnded, this, &DesktopWidgetWindow::endResize);
    connect(m_view.get(), &WidgetCanvasWindow::resetAutoSizeRequested, this, [this]() {
        if (m_deviceManager) {
            m_deviceManager->resetCustomWindowSize();
        }
    });
    connect(m_view.get(), &WidgetCanvasWindow::contextMenuRequested, this, &DesktopWidgetWindow::showContextMenu);
    connect(m_view.get(), &WidgetCanvasWindow::hoverTooltipRequested, this, &DesktopWidgetWindow::showHoverTooltip);
    connect(m_view.get(), &WidgetCanvasWindow::hoverTooltipHideRequested, this, &DesktopWidgetWindow::hideHoverTooltip);
    connect(m_view.get(), &WidgetCanvasWindow::deviceHubRequested, this, &DesktopWidgetWindow::openDeviceHub);

    if (m_deviceManager) {
        connect(m_deviceManager, &DeviceManager::widgetVisibleChanged, this, [this]() {
            if (m_deviceManager) {
                setVisibleByUser(m_deviceManager->widgetVisible());
            }
        });
        connect(m_deviceManager, &DeviceManager::screenNameChanged, this, [this]() {
            if (m_deviceManager) {
                applyTargetScreen(m_deviceManager->screenName(), true);
            }
        });
    }
    if (qGuiApp) {
        connect(qGuiApp, &QGuiApplication::screenAdded, this, [this](QScreen *) {
            QTimer::singleShot(0, this, [this]() {
                applyTargetScreen(m_screenName, false);
            });
        });
        connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) {
            QTimer::singleShot(0, this, [this]() {
                applyTargetScreen(m_screenName, false);
            });
        });
    }
}

DesktopWidgetWindow::~DesktopWidgetWindow() {
    close();
}

void DesktopWidgetWindow::ensureTooltipCreated() {
    if (m_tooltipContainer) {
        return;
    }
    m_tooltipContainer = std::make_unique<QWidget>();
#ifdef Q_OS_WIN
    m_tooltipContainer->setWindowFlags(
        Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
        Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
#else
    m_tooltipContainer->setWindowFlags(
        Qt::Window | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
#endif
    m_tooltipContainer->setAttribute(Qt::WA_TranslucentBackground, true);
    m_tooltipContainer->setAttribute(Qt::WA_ShowWithoutActivating, true);

    auto *tipLayout = new QHBoxLayout(m_tooltipContainer.get());
    tipLayout->setContentsMargins(0, 0, 0, 0);
    m_tooltipLabel = new QLabel(m_tooltipContainer.get());
    m_tooltipLabel->setTextFormat(Qt::RichText);
    applyTooltipTheme();
    tipLayout->addWidget(m_tooltipLabel);

    m_tooltipOpacity = new QGraphicsOpacityEffect(m_tooltipLabel);
    m_tooltipOpacity->setOpacity(0.0);
    m_tooltipLabel->setGraphicsEffect(m_tooltipOpacity);

    m_tooltipFadeAnim = new QPropertyAnimation(m_tooltipOpacity, "opacity", this);
    m_tooltipFadeAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_tooltipFadeAnim, &QPropertyAnimation::finished, this, [this]() {
        if (m_tooltipHiding && m_tooltipContainer) {
            m_tooltipContainer->hide();
            m_tooltipHiding = false;
        }
    });
}

void DesktopWidgetWindow::applyTooltipTheme() {
    if (!m_tooltipLabel) {
        return;
    }
    const bool light = m_themeEngine && m_themeEngine->isLight();
    const bool liquid = !m_themeEngine || m_themeEngine->isLiquidGlass();
    const QColor bg = m_themeEngine ? m_themeEngine->surfaceColor() : QColor(32, 35, 38);
    const QColor border = (m_themeEngine && m_themeEngine->borderGradientEnabled())
                              ? m_themeEngine->borderColor1()
                              : (light ? QColor(20, 26, 34, 48) : QColor(255, 255, 255, 28));
    const QString fgHex = light ? QStringLiteral("#1b2027") : QStringLiteral("#fcfcfc");
    const int bgAlpha = light ? (liquid ? 228 : 236) : (liquid ? 210 : 222);
    const int borderAlpha = (m_themeEngine && m_themeEngine->borderGradientEnabled())
                                ? (light ? 140 : 128)
                                : (liquid ? (light ? 120 : 88) : border.alpha());
    if (liquid) {
        const QString topHi = light ? QStringLiteral("rgba(255, 255, 255, 242)")
                                    : QStringLiteral("rgba(255, 255, 255, 30)");
        const QString botCol = QStringLiteral("rgba(%1, %2, %3, %4)")
                                   .arg(bg.red()).arg(bg.green()).arg(bg.blue()).arg(bgAlpha);
        const QString topRim = light ? QStringLiteral("rgba(255, 255, 255, 230)")
                                     : QStringLiteral("rgba(255, 255, 255, 118)");
        m_tooltipLabel->setStyleSheet(
            QStringLiteral(
                "QLabel {"
                "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %1, stop:0.22 %2, stop:1 %2);"
                "  border: 1px solid rgba(%3, %4, %5, %6);"
                "  border-top: 1px solid %7;"
                "  border-radius: 12px;"
                "  color: %8;"
                "  padding: 9px 13px;"
                "  font-family: \"JetBrainsMono Nerd Font\", \"JetBrains Mono\", \"Cascadia Mono\", \"Consolas\", monospace;"
                "  font-size: 11px;"
                "}")
                .arg(topHi, botCol)
                .arg(border.red()).arg(border.green()).arg(border.blue()).arg(borderAlpha)
                .arg(topRim, fgHex));
    } else {
        m_tooltipLabel->setStyleSheet(
            QStringLiteral(
                "QLabel {"
                "  background-color: rgba(%1, %2, %3, %4);"
                "  border: 1px solid rgba(%5, %6, %7, %8);"
                "  border-radius: 10px;"
                "  color: %9;"
                "  padding: 9px 12px;"
                "  font-family: \"JetBrainsMono Nerd Font\", \"JetBrains Mono\", \"Cascadia Mono\", \"Consolas\", monospace;"
                "  font-size: 11px;"
                "}")
                .arg(bg.red()).arg(bg.green()).arg(bg.blue()).arg(bgAlpha)
                .arg(border.red()).arg(border.green()).arg(border.blue()).arg(borderAlpha)
                .arg(fgHex));
    }
}

QScreen *DesktopWidgetWindow::resolveTargetScreen() const {
    if (!m_screenName.isEmpty()) {
        for (QScreen *s : QGuiApplication::screens()) {
            if (s->name() == m_screenName) {
                return s;
            }
        }
    }
    return QGuiApplication::primaryScreen();
}

QRect DesktopWidgetWindow::targetScreenGeometry() const {
    if (QScreen *s = resolveTargetScreen()) {
        return s->geometry();
    }
    return QRect(0, 0, 1920, 1080);
}

QSize DesktopWidgetWindow::targetWorkareaSize() const {
    if (m_workareaSize.isValid() && m_workareaSize.width() > 0 && m_workareaSize.height() > 0) {
        return m_workareaSize;
    }
    if (QScreen *s = resolveTargetScreen()) {
        const QSize avail = s->availableGeometry().size();
        if (avail.isValid() && avail.width() > 0 && avail.height() > 0) {
            return avail;
        }
    }
    return targetScreenGeometry().size();
}

void DesktopWidgetWindow::setupWorkareaProbe() {
#ifdef Q_OS_WIN
    return;
#else
    if (m_workareaProbe) {
        return;
    }
    // Invisible, input-transparent all-edge layer surface with exclusiveZone=0 so KWin
    // reports the exact usable desktop workarea (excluding panels/taskbars on every edge).
    m_workareaProbe = std::make_unique<QWindow>();
    m_workareaProbe->setFlags(Qt::FramelessWindowHint | Qt::WindowTransparentForInput);
    m_workareaProbe->setMask(QRegion());
    if (auto *probeLayer = LayerShellQt::Window::get(m_workareaProbe.get())) {
        probeLayer->setLayer(LayerShellQt::Window::LayerBottom);
        probeLayer->setAnchors(LayerShellQt::Window::Anchors(
            LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom |
            LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight));
        probeLayer->setExclusiveZone(0);
        probeLayer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
        probeLayer->setActivateOnShow(false);
        probeLayer->setDesiredSize(QSize(0, 0));
        probeLayer->setScope(QStringLiteral("battery-widget-workarea"));
        if (QScreen *s = resolveTargetScreen()) {
            probeLayer->setScreen(s);
        }
    }
    connect(m_workareaProbe.get(), &QWindow::widthChanged,
            this, &DesktopWidgetWindow::updateWorkareaFromProbe);
    connect(m_workareaProbe.get(), &QWindow::heightChanged,
            this, &DesktopWidgetWindow::updateWorkareaFromProbe);
    m_workareaProbe->show();
#endif
}

void DesktopWidgetWindow::updateWorkareaFromProbe() {
    if (!m_workareaProbe) {
        return;
    }
    const QSize sz = m_workareaProbe->size();
    if (sz.width() > 0 && sz.height() > 0 && sz != m_workareaSize) {
        m_workareaSize = sz;
        applyPositionAndMargins();
    }
}

void DesktopWidgetWindow::applyTargetScreen(const QString &preferredScreenName, bool userRequested) {
    m_screenName = preferredScreenName.trimmed();
    QScreen *target = resolveTargetScreen();
    const bool screenChanged = (target != m_activeScreen);

    if (m_layerConfigured && target && screenChanged) {
        m_activeScreen = target;
        hideHoverTooltip();
#ifndef Q_OS_WIN
        const bool shouldShow = m_view && m_view->isVisible();
        if (shouldShow) {
            m_view->hide();
        }
        if (m_workareaProbe) {
            m_workareaProbe->close();
            m_workareaProbe.reset();
        }
        m_workareaSize = QSize();
        if (m_view) {
            m_view->setScreen(target);
            if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
                layerWin->setScreen(target);
            }
        }
        setupWorkareaProbe();
        applyPositionAndMargins();
        if (shouldShow && m_view) {
            m_view->show();
            updateBlurAndInputMask(true);
            QTimer::singleShot(60, this, [this]() { updateBlurAndInputMask(true); });
        }
#else
        if (m_view) {
            m_view->setScreen(target);
        }
        applyPositionAndMargins();
        pinToDesktopLayer();
#endif
    } else if (m_layerConfigured && target) {
        applyPositionAndMargins();
    } else {
        m_activeScreen = target;
    }

    if (m_themeEngine) {
        m_themeEngine->setScreenName(target ? target->name() : QString());
        if (userRequested) {
            m_themeEngine->requestLiveSnapshot();
        }
    }
    if (userRequested && m_deviceManager) {
        m_deviceManager->saveWindowGeometry(m_x, m_y, m_screenName);
    }
}

void DesktopWidgetWindow::show() {
    m_activeScreen = resolveTargetScreen();
    setupWorkareaProbe();

    const QSize area = targetWorkareaSize();
    if (!m_hasSavedPos) {
        m_x = std::max(16, area.width() - m_cardWidth - 24);
        m_y = 24;
    }
    if (m_view && m_activeScreen) {
        m_view->setScreen(m_activeScreen);
    }
    if (m_themeEngine) {
        m_themeEngine->setScreenName(m_activeScreen ? m_activeScreen->name() : QString());
    }
    m_view->setWidth(m_surfaceWidth);
    m_view->setHeight(m_surfaceHeight);
    m_view->setMinimumSize(QSize(m_surfaceWidth, m_surfaceHeight));
    m_view->setMaximumSize(QSize(m_surfaceWidth, m_surfaceHeight));

    if (!m_layerConfigured) {
#ifdef Q_OS_WIN
        m_view->setFlags(Qt::FramelessWindowHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus);
        const HWND hwnd = reinterpret_cast<HWND>(m_view->winId());
        if (hwnd) {
            LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            exStyle |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
            exStyle &= ~WS_EX_APPWINDOW;
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);

            m_winEventFilter = std::make_unique<WinDesktopPinFilter>(hwnd, [this]() {
                QMetaObject::invokeMethod(this, [this]() {
                    applyPositionAndMargins();
                    pinToDesktopLayer();
                }, Qt::QueuedConnection);
            });
            if (auto *app = QCoreApplication::instance()) {
                app->installNativeEventFilter(m_winEventFilter.get());
            }
            m_winZOrderWatchdog.setTimerType(Qt::CoarseTimer);
            m_winZOrderWatchdog.setInterval(1500);
            connect(&m_winZOrderWatchdog, &QTimer::timeout, this, [this]() {
                if (!m_view || !m_view->isVisible()) {
                    return;
                }
                const HWND curHwnd = reinterpret_cast<HWND>(m_view->winId());
                const HWND shellHost = findDesktopShellTopHost();
                if (curHwnd && shellHost && isShellAboveTarget(curHwnd, shellHost)) {
                    pinToDesktopLayer();
                }
            });
            m_winZOrderWatchdog.start();
        }
#else
        if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
            layerWin->setLayer(LayerShellQt::Window::LayerBottom);
            layerWin->setAnchors(LayerShellQt::Window::Anchors(
                LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft));
            layerWin->setExclusiveZone(0);
            layerWin->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layerWin->setActivateOnShow(false);
            layerWin->setDesiredSize(QSize(m_surfaceWidth, m_surfaceHeight));
            layerWin->setScope(QStringLiteral("battery-widget"));
            if (QScreen *s = resolveTargetScreen()) {
                layerWin->setScreen(s);
            }
        }
#endif
        m_layerConfigured = true;
    }

    applyPositionAndMargins();
    m_view->show();
    if (m_themeEngine) {
        m_themeEngine->setWidgetVisible(true);
    }
#ifdef Q_OS_WIN
    pinToDesktopLayer();
#endif
    m_view->startAppearAnimation();
    updateBlurAndInputMask(true);
    QTimer::singleShot(0, this, [this]() { updateBlurAndInputMask(true); });
    QTimer::singleShot(120, this, [this]() { updateBlurAndInputMask(true); });
}

void DesktopWidgetWindow::setVisibleByUser(bool visible) {
    if (visible) {
        if (!m_view || !m_view->isVisible()) {
            show();
        }
        return;
    }
    hideHoverTooltip();
    if (m_view && m_view->isVisible()) {
        m_view->hide();
    }
    if (m_themeEngine) {
        m_themeEngine->setWidgetVisible(false);
    }
}

bool DesktopWidgetWindow::isWidgetVisible() const {
    return m_view && m_view->isVisible();
}

#ifdef Q_OS_WIN
void DesktopWidgetWindow::pinToDesktopLayer() {
    if (!m_view) {
        return;
    }
    const HWND hwnd = reinterpret_cast<HWND>(m_view->winId());
    if (!hwnd) {
        return;
    }
    bool alreadyPinned = false;
    HWND insertAfter = computeDesktopInsertAfter(hwnd, &alreadyPinned);
    if (!alreadyPinned) {
        SetWindowPos(hwnd, insertAfter, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}
#endif

void DesktopWidgetWindow::close() {
    hideHoverTooltip();
#ifdef Q_OS_WIN
    m_winZOrderWatchdog.stop();
    if (m_winEventFilter) {
        if (auto *app = QCoreApplication::instance()) {
            app->removeNativeEventFilter(m_winEventFilter.get());
        }
        m_winEventFilter.reset();
    }
#endif
    if (m_workareaProbe) {
        m_workareaProbe->close();
    }
    if (m_view) {
        m_view->close();
    }
    if (m_themeEngine) {
        m_themeEngine->setWidgetVisible(false);
    }
}

void DesktopWidgetWindow::beginDrag(double, double) {
    if (m_deviceManager && m_deviceManager->lockPosition()) {
        return;
    }
    hideHoverTooltip();
    m_isDragging = true;
    m_awaitingFrameSwap = false;
    m_dragThrottle.restart();
#ifdef Q_OS_WIN
    const QScreen *scr = resolveTargetScreen();
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);
    m_dragStartGlobalPos = QCursor::pos();
    m_dragStartGlobalCardPos = avail.topLeft() + QPoint(m_x, m_y);
#endif
}

void DesktopWidgetWindow::dragBy(double dx, double dy) {
    if (m_deviceManager && m_deviceManager->lockPosition()) {
        return;
    }
#ifdef Q_OS_WIN
    Q_UNUSED(dx);
    Q_UNUSED(dy);
    const QPoint globalCard = m_dragStartGlobalCardPos + (QCursor::pos() - m_dragStartGlobalPos);
    const int cw = std::clamp(m_cardWidth, 1, m_surfaceWidth);
    const int ch = std::clamp(m_cardHeight, 1, m_surfaceHeight);
    QScreen *scr = QGuiApplication::screenAt(globalCard + QPoint(cw / 2, ch / 2));
    if (!scr) {
        scr = resolveTargetScreen();
    }
    if (scr && scr->name() != m_screenName) {
        m_screenName = scr->name();
        if (m_themeEngine) {
            m_themeEngine->setScreenName(m_screenName);
        }
    }
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);
    m_x = globalCard.x() - avail.x();
    m_y = globalCard.y() - avail.y();
    m_hasSavedPos = true;
    applyPositionAndMargins();
#else
    // Wait until KWin presents the previous setMargins commit (via compositorFramePresented)
    // so stale pre-move 1K-4K Hz pointer events can never double-count and oscillate the window.
    const QScreen *scr = resolveTargetScreen();
    const double hz = (scr && scr->refreshRate() >= 24.0) ? scr->refreshRate() : 60.0;
    const int frameMs = std::clamp(static_cast<int>(std::ceil(1000.0 / hz)), 4, 17);
    const int fallbackMs = std::max(frameMs * 4, 24);
    if (m_awaitingFrameSwap && m_dragThrottle.isValid() && m_dragThrottle.elapsed() < fallbackMs) {
        return;
    }
    const int idx = static_cast<int>(std::lround(dx));
    const int idy = static_cast<int>(std::lround(dy));
    if (idx == 0 && idy == 0) {
        return;
    }
    const int prevX = m_x;
    const int prevY = m_y;
    m_x += idx;
    m_y += idy;
    m_hasSavedPos = true;
    m_awaitingFrameSwap = true;
    m_dragThrottle.restart();
    applyPositionAndMargins();
    if (m_x == prevX && m_y == prevY) {
        // Clamped at workarea boundary — no surface move occurred
        m_awaitingFrameSwap = false;
    }
#endif
}

void DesktopWidgetWindow::endDrag() {
    m_isDragging = false;
    m_awaitingFrameSwap = false;
    QScreen *s = resolveTargetScreen();
    m_activeScreen = s;
#ifdef Q_OS_WIN
    if (s) {
        m_screenName = s->name();
    }
#endif
    m_deviceManager->saveWindowGeometry(m_x, m_y, m_screenName);
    if (m_themeEngine) {
        m_themeEngine->setScreenName(s ? s->name() : QString());
        m_themeEngine->requestLiveSnapshot();
    }
#ifdef Q_OS_WIN
    pinToDesktopLayer();
#endif
}

void DesktopWidgetWindow::beginResize(Qt::Edges edges, const QPointF &globalPos) {
    if (m_deviceManager && m_deviceManager->lockPosition()) {
        return;
    }
    hideHoverTooltip();
    m_isResizing = true;
    m_resizeEdges = edges;
    m_resizeStartRect = QRect(m_x, m_y, m_cardWidth, m_cardHeight);
    m_resizeStartGlobalPos = QPoint(static_cast<int>(std::lround(globalPos.x())),
                                    static_cast<int>(std::lround(globalPos.y())));
    m_awaitingFrameSwap = false;
    m_dragThrottle.restart();
}

void DesktopWidgetWindow::resizeTo(const QPointF &globalPos) {
    if (!m_isResizing || (m_deviceManager && m_deviceManager->lockPosition())) {
        return;
    }
#ifndef Q_OS_WIN
    const QScreen *scr = resolveTargetScreen();
    const double hz = (scr && scr->refreshRate() >= 24.0) ? scr->refreshRate() : 60.0;
    const int frameMs = std::clamp(static_cast<int>(std::ceil(1000.0 / hz)), 4, 17);
    const int fallbackMs = std::max(frameMs * 4, 24);
    if (m_awaitingFrameSwap && m_dragThrottle.isValid() && m_dragThrottle.elapsed() < fallbackMs) {
        return;
    }
#endif
    const QPoint cur(static_cast<int>(std::lround(globalPos.x())),
                     static_cast<int>(std::lround(globalPos.y())));
    const QPoint delta = cur - m_resizeStartGlobalPos;
    const QSize minSz = m_view ? m_view->minimumCardSize() : QSize(120, 76);
    const QSize area = targetWorkareaSize();
    const QRect next = WidgetLayoutEngine::applyResizeDrag(m_resizeStartRect, m_resizeEdges, delta, minSz, area);
    if (next == QRect(m_x, m_y, m_cardWidth, m_cardHeight)) {
        return;
    }

    m_x = next.x();
    m_y = next.y();
    m_hasSavedPos = true;
    m_cardWidth = next.width();
    m_cardHeight = next.height();
    m_surfaceWidth = next.width();
    m_surfaceHeight = next.height();

    if (m_view) {
        m_view->setInteractiveResizeSize(next.size());
        m_view->setMinimumSize(next.size());
        m_view->setMaximumSize(next.size());
#ifdef Q_OS_WIN
        const QScreen *scr = resolveTargetScreen();
        const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);
        // Atomic position+size update prevents 1-frame flicker of anchored right/bottom edge on Win32
        m_view->setGeometry(avail.x() + m_x, avail.y() + m_y, next.width(), next.height());
#else
        m_view->resize(next.size());
        if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
            layerWin->setDesiredSize(next.size());
        }
#endif
    }
#ifndef Q_OS_WIN
    m_awaitingFrameSwap = true;
    m_dragThrottle.restart();
#endif
    applyPositionAndMargins();
    updateBlurAndInputMask(true);
}

void DesktopWidgetWindow::endResize() {
    if (!m_isResizing) {
        return;
    }
    m_isResizing = false;
    m_resizeEdges = {};
    m_awaitingFrameSwap = false;
    if (m_view) {
        m_view->clearInteractiveResizeSize();
    }
    QScreen *s = resolveTargetScreen();
    m_activeScreen = s;
    if (m_deviceManager) {
        m_deviceManager->saveWindowGeometry(m_x, m_y, m_screenName, m_cardWidth, m_cardHeight);
    }
    if (m_themeEngine) {
        m_themeEngine->setScreenName(s ? s->name() : QString());
        m_themeEngine->requestLiveSnapshot();
    }
#ifdef Q_OS_WIN
    pinToDesktopLayer();
#endif
}

void DesktopWidgetWindow::updateSurfaceSize(int w, int h) {
    if (w <= 0 || h <= 0) {
        return;
    }
    const bool changed = (w != m_surfaceWidth || h != m_surfaceHeight);
    m_surfaceWidth = w;
    m_surfaceHeight = h;
    if (!changed) {
        return;
    }
    m_view->setMinimumSize(QSize(m_surfaceWidth, m_surfaceHeight));
    m_view->setMaximumSize(QSize(m_surfaceWidth, m_surfaceHeight));
    m_view->resize(m_surfaceWidth, m_surfaceHeight);
#ifndef Q_OS_WIN
    if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
        layerWin->setDesiredSize(QSize(m_surfaceWidth, m_surfaceHeight));
    }
#endif
    applyPositionAndMargins();
    updateBlurAndInputMask(true);
}

void DesktopWidgetWindow::updateCardRect(int w, int h) {
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w == m_cardWidth && h == m_cardHeight) {
        return;
    }
    m_cardWidth = w;
    m_cardHeight = h;
    applyPositionAndMargins();
    updateBlurAndInputMask();
}

void DesktopWidgetWindow::applyPositionAndMargins() {
    const QSize area = targetWorkareaSize();
    const int cw = std::clamp(m_cardWidth, 1, m_surfaceWidth);
    const int ch = std::clamp(m_cardHeight, 1, m_surfaceHeight);

    const int maxCardX = std::max(0, area.width() - cw);
    const int maxCardY = std::max(0, area.height() - ch);
    m_x = std::clamp(m_x, 0, maxCardX);
    m_y = std::clamp(m_y, 0, maxCardY);

    const int maxSurfX = std::max(0, area.width() - m_surfaceWidth);
    const int maxSurfY = std::max(0, area.height() - m_surfaceHeight);
    const int surfX = std::clamp(m_x, 0, maxSurfX);
    const int surfY = std::clamp(m_y, 0, maxSurfY);

    const int newOffX = std::clamp(m_x - surfX, 0, std::max(0, m_surfaceWidth - cw));
    const int newOffY = std::clamp(m_y - surfY, 0, std::max(0, m_surfaceHeight - ch));
    const bool offsetChanged = (newOffX != m_cardOffsetX || newOffY != m_cardOffsetY);
    m_cardOffsetX = newOffX;
    m_cardOffsetY = newOffY;

    const QScreen *scr = resolveTargetScreen();
    const QRect scrGeom = scr ? scr->geometry() : QRect(0, 0, 1920, 1080);
    const QRect avail = scr ? scr->availableGeometry() : scrGeom;

#ifdef Q_OS_WIN
    const QPoint targetPos(avail.x() + surfX, avail.y() + surfY);
    if (m_view->position() != targetPos) {
        m_view->setPosition(targetPos);
    }
#else
    if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
        layerWin->setMargins(QMargins(surfX, surfY, 0, 0));
    }
#endif
    if (offsetChanged) {
        m_view->setCardOffset(m_cardOffsetX, m_cardOffsetY);
        updateBlurAndInputMask();
    }

    // Feed exact screen-space card rect to WidgetCanvasWindow for 1:1 optical wallpaper refraction
    const QPoint panelOffset(std::max(0, avail.x() - scrGeom.x()),
                             std::max(0, avail.y() - scrGeom.y()));
    const QRect screenCardRect(m_x + panelOffset.x(), m_y + panelOffset.y(), cw, ch);
    m_view->setScreenBackdropGeometry(screenCardRect, scrGeom.size());
    if (m_themeEngine) {
        const double dpr = scr ? scr->devicePixelRatio() : 1.0;
        m_themeEngine->setCardScreenRect(screenCardRect, scrGeom.size(), dpr);
    }
}

void DesktopWidgetWindow::updateBlurAndInputMask(bool force) {
    const int bw = std::clamp(m_cardWidth, 1, m_surfaceWidth);
    const int bh = std::clamp(m_cardHeight, 1, m_surfaceHeight);
    if (!m_view || bw <= 0 || bh <= 0) {
        return;
    }
    const QRect cardRect(m_cardOffsetX, m_cardOffsetY, bw, bh);
    if (!force && cardRect == m_appliedCardRect) {
        return;
    }
    m_appliedCardRect = cardRect;

    m_view->setMask(QRegion(cardRect));

#ifndef Q_OS_WIN
    const bool isLiquid = !m_themeEngine || m_themeEngine->isLiquidGlass();
    const bool hasNativeRefraction =
        isLiquid && m_themeEngine && m_themeEngine->refraction() > 0.01 &&
        !m_themeEngine->wallpaperBackdrop().isNull();

    if (hasNativeRefraction) {
        // Native optical refraction fills the rounded silhouette cleanly; disabling KWin's
        // polygonal blur avoids outer blur halos fighting the curved glass bevel.
        KWindowEffects::enableBlurBehind(m_view.get(), false);
    } else {
        const double scale = m_view ? m_view->uiScale() : 1.0;
        const double radius = (isLiquid ? LiquidGlassRenderer::kLiquidRadius : LiquidGlassRenderer::kClassicRadius) * scale;
        QPainterPath path;
        path.addRoundedRect(QRectF(cardRect), radius, radius);
        const QRegion region(path.toFillPolygon().toPolygon());
        KWindowEffects::enableBlurBehind(m_view.get(), true, region);
    }
#endif
}

void DesktopWidgetWindow::showContextMenu(const QString &deviceId, double localX, double localY) {
    hideHoverTooltip();
    auto *menu = new QMenu();
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if (!deviceId.isEmpty()) {
        const auto devOpt = m_deviceManager->findTrackedDevice(deviceId);
        bool addedDeviceAction = false;
        if (devOpt.has_value() && !devOpt->hubUrl.isEmpty()) {
            const QString host = WebHubLauncher::shortHostLabel(devOpt->hubUrl);
            const QString label = host.isEmpty()
                                      ? trText("Open web hub in Chrome", "Відкрити веб-хаб у Chrome")
                                      : trText("Open %1 in Chrome", "Відкрити %1 у Chrome").arg(host);
            QAction *hubAct = menu->addAction(label);
            connect(hubAct, &QAction::triggered, this, [this, deviceId]() {
                openDeviceHub(deviceId);
            });
            addedDeviceAction = true;
        }
        if (!devOpt.has_value() || !isWiredOnlyProvider(devOpt->provider)) {
            QAction *resetAct = menu->addAction(trText("Reset discharge cycle", "Скинути цикл розряду"));
            connect(resetAct, &QAction::triggered, this, [this, deviceId]() {
                m_deviceManager->resetDeviceCycle(deviceId);
            });
            addedDeviceAction = true;
        }
        if (addedDeviceAction) {
            menu->addSeparator();
        }
    }

    const bool isMinimal = m_deviceManager->minimalMode();
    QAction *toggleMinimalAct = menu->addAction(
        isMinimal ? trText("Detailed mode", "Детальний режим") : trText("Minimal mode", "Режим мінімалізму"));
    connect(toggleMinimalAct, &QAction::triggered, this, [this, isMinimal]() {
        m_deviceManager->setMinimalMode(!isMinimal);
    });

    QAction *lockAct = menu->addAction(trText("Lock position and size", "Заблокувати позицію і розмір"));
    lockAct->setCheckable(true);
    lockAct->setChecked(m_deviceManager->lockPosition());
    connect(lockAct, &QAction::toggled, this, [this](bool checked) {
        m_deviceManager->setLockPosition(checked);
    });

    if (m_deviceManager->hasCustomWindowSize()) {
        QAction *autoSizeAct = menu->addAction(trText("Reset to auto size", "Скинути до авторозміру"));
        connect(autoSizeAct, &QAction::triggered, this, [this]() {
            m_deviceManager->resetCustomWindowSize();
        });
    }

    const QList<QScreen *> screens = QGuiApplication::screens();
    const QString savedScreen = m_deviceManager->screenName();
    if (screens.size() > 1 || !savedScreen.isEmpty()) {
        QMenu *monitorMenu = menu->addMenu(trText("Monitor", "Монітор"));
        QAction *autoAct = monitorMenu->addAction(trText("Primary monitor (Auto)", "Основний монітор (Авто)"));
        autoAct->setCheckable(true);
        autoAct->setChecked(savedScreen.isEmpty());
        connect(autoAct, &QAction::triggered, this, [this]() {
            m_deviceManager->setScreenName(QString());
        });
        monitorMenu->addSeparator();

        QScreen *primary = QGuiApplication::primaryScreen();
        bool foundSaved = savedScreen.isEmpty();
        for (QScreen *scr : screens) {
            if (!scr) continue;
            const QSize g = scr->geometry().size();
            QString label = QStringLiteral("%1 · %2×%3").arg(scr->name()).arg(g.width()).arg(g.height());
            if (scr == primary) {
                label += trText(" (Primary)", " (Основний)");
            }
            QAction *scrAct = monitorMenu->addAction(label);
            scrAct->setCheckable(true);
            const bool isCurrent = (savedScreen == scr->name());
            scrAct->setChecked(isCurrent);
            if (isCurrent) {
                foundSaved = true;
            }
            const QString targetName = scr->name();
            connect(scrAct, &QAction::triggered, this, [this, targetName]() {
                m_deviceManager->setScreenName(targetName);
            });
        }
        if (!foundSaved) {
            QAction *missingAct = monitorMenu->addAction(
                savedScreen + trText(" (Disconnected)", " (Відключено)"));
            missingAct->setCheckable(true);
            missingAct->setChecked(true);
            missingAct->setEnabled(false);
        }
    }

    QAction *hideAct = menu->addAction(trText("Hide widget", "Сховати віджет"));
    connect(hideAct, &QAction::triggered, this, &DesktopWidgetWindow::hideWidgetRequested);

    QAction *refreshAct = menu->addAction(trText("Refresh battery", "Оновити заряд"));
    connect(refreshAct, &QAction::triggered, this, [this]() {
        if (m_deviceManager) {
            m_deviceManager->triggerPollNow(true);
        }
    });

    menu->addSeparator();

    QAction *settingsAct = menu->addAction(trText("Settings", "Налаштування"));
    connect(settingsAct, &QAction::triggered, this, [this]() {
        emit settingsRequested(0);
    });

#ifdef Q_OS_WIN
    const QPoint localPt(static_cast<int>(std::lround(localX)), static_cast<int>(std::lround(localY)));
    menu->popup(m_view->mapToGlobal(localPt));
#else
    menu->winId();
    if (QWindow *menuWin = menu->windowHandle()) {
        menuWin->setTransientParent(m_view.get());
    }
    const QPoint localPt(static_cast<int>(std::lround(localX)), static_cast<int>(std::lround(localY)));
    menu->popup(m_view->mapToGlobal(localPt));
#endif
}

void DesktopWidgetWindow::showHoverTooltip(int index, double, double localY) {
    const QVariantMap d = m_deviceManager->deviceTooltipData(index);
    if (d.isEmpty()) {
        hideHoverTooltip();
        return;
    }

    ensureTooltipCreated();

    const QString name = d.value(QStringLiteral("name")).toString().toHtmlEscaped();
    const QString stateLabel = d.value(QStringLiteral("stateLabel")).toString().toHtmlEscaped();
    const bool isWiredOnly = d.value(QStringLiteral("isWiredOnly")).toBool();
    const QString hubHost = d.value(QStringLiteral("hubHost")).toString().toHtmlEscaped();
    const bool hasBattery = d.value(QStringLiteral("hasBattery")).toBool();
    const int pct = d.value(QStringLiteral("batteryPercent")).toInt();
    const QString voltage = d.value(QStringLiteral("voltageText")).toString().toHtmlEscaped();
    const QString polling = d.value(QStringLiteral("pollingText")).toString().toHtmlEscaped();
    const QString dpi = d.value(QStringLiteral("dpiText")).toString().toHtmlEscaped();
    const QString activeDetailed = d.value(QStringLiteral("activeTimeDetailed")).toString().toHtmlEscaped();
    const QString calendarDetailed = d.value(QStringLiteral("calendarTimeDetailed")).toString().toHtmlEscaped();
    const QString startDate = d.value(QStringLiteral("cycleStartDate")).toString().toHtmlEscaped();
    const QString delta = d.value(QStringLiteral("cycleDeltaText")).toString().toHtmlEscaped();

    const QString hintColor = (m_themeEngine && m_themeEngine->isLight())
                                  ? QStringLiteral("#4b5563")
                                  : QStringLiteral("#a8b3bd");

    QString html = QStringLiteral("<b>%1</b> · %2").arg(name, stateLabel);
    if (isWiredOnly) {
        html += trText("<br>Wired USB device", "<br>Провідний USB-пристрій");
        if (!hubHost.isEmpty()) {
            html += trText("<br><span style=\"color:%2;\">Click to open %1 in Chrome</span>",
                           "<br><span style=\"color:%2;\">Клік — відкрити %1 у Chrome</span>")
                        .arg(hubHost, hintColor);
        }
    } else {
        QStringList line2;
        if (hasBattery) {
            QString battPart = trText("Battery: <b>%1%</b>", "Заряд: <b>%1%</b>").arg(pct);
            if (!voltage.isEmpty()) {
                battPart += QStringLiteral(" (%1)").arg(voltage);
            }
            line2.append(battPart);
        }
        if (!polling.isEmpty()) line2.append(polling);
        if (!dpi.isEmpty())     line2.append(dpi);

        if (!line2.isEmpty()) {
            html += QStringLiteral("<br>") + line2.join(QStringLiteral(" · "));
        }
        html += trText("<br>Active this cycle: <b>%1</b>", "<br>Активно за цикл: <b>%1</b>").arg(activeDetailed);
        if (!delta.isEmpty()) {
            html += QStringLiteral(" (%1)").arg(delta);
        }
        html += trText("<br>Elapsed: <b>%1</b>", "<br>Календарно: <b>%1</b>").arg(calendarDetailed);
        if (!startDate.isEmpty()) {
            html += trText(" (since %1)", " (з %1)").arg(startDate);
        }
        if (!hubHost.isEmpty()) {
            html += trText("<br><span style=\"color:%2;\">Click to open %1 in Chrome</span>",
                           "<br><span style=\"color:%2;\">Клік — відкрити %1 у Chrome</span>")
                        .arg(hubHost, hintColor);
        }
    }

    m_tooltipLabel->setText(html);
    m_tooltipLabel->adjustSize();
    m_tooltipContainer->adjustSize();
    m_tooltipContainer->winId();

    const QSize area = targetWorkareaSize();
    const int tipW = m_tooltipContainer->width();
    const int tipH = m_tooltipContainer->height();
    const int cardW = std::clamp(m_cardWidth, 1, m_surfaceWidth);
    const int cardH = std::clamp(m_cardHeight, 1, m_surfaceHeight);

    int tipX = 8;
    int tipY = 8;
    if (cardH > static_cast<int>(cardW * 1.35)) {
        // Tall vertical widget: anchor tooltip to the side next to the hovered row
        tipX = m_x + cardW + 10;
        if (tipX + tipW + 8 > area.width()) {
            tipX = std::max(8, m_x - tipW - 10);
        }
        const int anchorY = m_y + static_cast<int>(std::lround(localY - m_cardOffsetY)) - tipH / 2;
        tipY = std::clamp(anchorY, 8, std::max(8, area.height() - tipH - 8));
    } else {
        tipX = std::clamp(m_x + (cardW - tipW) / 2, 8, std::max(8, area.width() - tipW - 8));
        tipY = m_y + cardH + 10;
        if (tipY + tipH + 8 > area.height()) {
            tipY = std::max(8, m_y - tipH - 10);
        }
    }

#ifdef Q_OS_WIN
    const QScreen *scr = resolveTargetScreen();
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);
    m_tooltipContainer->move(avail.x() + tipX, avail.y() + tipY);
#else
    if (QWindow *tw = m_tooltipContainer->windowHandle()) {
        if (auto *layerTip = LayerShellQt::Window::get(tw)) {
            layerTip->setLayer(LayerShellQt::Window::LayerOverlay);
            layerTip->setAnchors(LayerShellQt::Window::Anchors(
                LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft));
            layerTip->setExclusiveZone(0);
            layerTip->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layerTip->setActivateOnShow(false);
            layerTip->setDesiredSize(m_tooltipContainer->size());
            layerTip->setMargins(QMargins(tipX, tipY, 0, 0));
            if (QScreen *s = resolveTargetScreen()) {
                layerTip->setScreen(s);
            }
        }
        QPainterPath tipPath;
        tipPath.addRoundedRect(QRectF(0, 0, tipW, tipH), 10.0, 10.0);
        KWindowEffects::enableBlurBehind(tw, true, QRegion(tipPath.toFillPolygon().toPolygon()));
    }
#endif

    m_tooltipHiding = false;
    m_tooltipFadeAnim->stop();
    if (!m_tooltipContainer->isVisible()) {
        m_tooltipOpacity->setOpacity(0.0);
        m_tooltipContainer->show();
    }
    m_tooltipFadeAnim->setDuration(140);
    m_tooltipFadeAnim->setStartValue(m_tooltipOpacity->opacity());
    m_tooltipFadeAnim->setEndValue(1.0);
    m_tooltipFadeAnim->start();
}

void DesktopWidgetWindow::hideHoverTooltip() {
    if (!m_tooltipContainer || !m_tooltipContainer->isVisible()) {
        return;
    }
    if (m_tooltipHiding) {
        return;
    }
    m_tooltipHiding = true;
    m_tooltipFadeAnim->stop();
    m_tooltipFadeAnim->setDuration(100);
    m_tooltipFadeAnim->setStartValue(m_tooltipOpacity->opacity());
    m_tooltipFadeAnim->setEndValue(0.0);
    m_tooltipFadeAnim->start();
}

void DesktopWidgetWindow::openDeviceHub(const QString &deviceId) {
    hideHoverTooltip();
    if (m_deviceManager) {
        m_deviceManager->openDeviceHub(deviceId);
    }
}

} // namespace bw
