#include "ui/DesktopWidgetWindow.h"

#include <KWindowEffects>
#include <LayerShellQt/Window>

#include <QActionGroup>
#include <QApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QMenu>
#include <QPainterPath>
#include <QQmlContext>
#include <QRegion>
#include <QScreen>
#include <QSurfaceFormat>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace bw {

DesktopWidgetWindow::DesktopWidgetWindow(DeviceManager *deviceManager, QObject *parent)
    : QObject(parent),
      m_deviceManager(deviceManager),
      m_view(std::make_unique<QQuickView>()) {
    QSurfaceFormat fmt = m_view->format();
    fmt.setAlphaBufferSize(8);
    m_view->setFormat(fmt);
    m_view->setColor(Qt::transparent);
    m_view->setFlags(Qt::FramelessWindowHint);
    m_view->setResizeMode(QQuickView::SizeViewToRootObject);

    const AppConfig cfg = m_deviceManager->currentConfig();
    m_screenName = cfg.screenName;
    if (cfg.windowX >= 0 && cfg.windowY >= 0) {
        m_x = cfg.windowX;
        m_y = cfg.windowY;
        m_hasSavedPos = true;
    }

    m_view->rootContext()->setContextProperty(QStringLiteral("deviceManager"), m_deviceManager);
    m_view->rootContext()->setContextProperty(QStringLiteral("windowController"), this);
    m_view->setSource(QUrl(QStringLiteral("qrc:/qml/MainWidget.qml")));

    // Prepare rich hover tooltip widget (positioned via LayerShell Overlay on Wayland; no Qt::ToolTip conflict)
    m_tooltip = std::make_unique<QLabel>();
    m_tooltip->setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    m_tooltip->setAttribute(Qt::WA_TranslucentBackground, true);
    m_tooltip->setAttribute(Qt::WA_ShowWithoutActivating, true);

    connect(m_view.get(), &QQuickWindow::frameSwapped, this, [this]() {
        m_awaitingFrameSwap = false;
    });
    connect(m_view.get(), &QQuickWindow::sceneGraphInitialized,
            this, &DesktopWidgetWindow::updateBlurMask, Qt::QueuedConnection);
    m_tooltip->setTextFormat(Qt::RichText);
    m_tooltip->setStyleSheet(QStringLiteral(
        "QLabel {"
        "  background-color: rgba(16, 20, 28, 175);"
        "  border: 1px solid rgba(255, 255, 255, 72);"
        "  border-radius: 14px;"
        "  color: #f6f8fb;"
        "  padding: 10px 13px;"
        "  font-size: 12px;"
        "}"));
}

DesktopWidgetWindow::~DesktopWidgetWindow() {
    close();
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

void DesktopWidgetWindow::show() {
    const QRect geom = targetScreenGeometry();
    if (!m_hasSavedPos) {
        m_x = std::max(16, geom.width() - m_width - 24);
        m_y = 24;
    }
    m_view->setWidth(m_width);
    m_view->setHeight(m_height);
    m_view->setMinimumSize(QSize(m_width, m_height));
    m_view->setMaximumSize(QSize(m_width, m_height));

    if (!m_layerConfigured) {
        if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
            layerWin->setLayer(LayerShellQt::Window::LayerBottom);
            layerWin->setAnchors(LayerShellQt::Window::Anchors(
                LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft));
            layerWin->setExclusiveZone(-1);
            layerWin->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layerWin->setActivateOnShow(false);
            layerWin->setScope(QStringLiteral("battery-widget"));
            if (QScreen *s = resolveTargetScreen()) {
                layerWin->setScreen(s);
            }
        }
        m_layerConfigured = true;
    }

    applyPositionAndMargins();
    m_view->show();
    updateBlurMask();
    QTimer::singleShot(0, this, &DesktopWidgetWindow::updateBlurMask);
}

void DesktopWidgetWindow::close() {
    hideHoverTooltip();
    if (m_view) {
        m_view->close();
    }
}

void DesktopWidgetWindow::beginDrag(double, double) {
    hideHoverTooltip();
    m_awaitingFrameSwap = false;
}

void DesktopWidgetWindow::dragBy(double dx, double dy) {
    // Gate Wayland setMargins updates to once per compositor frame to prevent 1K-4K Hz mouse oscillation
    if (m_awaitingFrameSwap) {
        return;
    }
    const int idx = static_cast<int>(std::lround(dx));
    const int idy = static_cast<int>(std::lround(dy));
    if (idx == 0 && idy == 0) {
        return;
    }
    m_x += idx;
    m_y += idy;
    m_hasSavedPos = true;
    m_awaitingFrameSwap = true;
    applyPositionAndMargins();
}

void DesktopWidgetWindow::endDrag() {
    m_awaitingFrameSwap = false;
    QScreen *s = resolveTargetScreen();
    m_screenName = s ? s->name() : QString();
    m_deviceManager->saveWindowGeometry(m_x, m_y, m_screenName);
}

void DesktopWidgetWindow::updateContentSize(int w, int h) {
    if (w <= 0 || h <= 0) {
        return;
    }
    const bool changed = (w != m_width || h != m_height);
    m_width = w;
    m_height = h;
    if (!changed) {
        return;
    }
    m_view->setMinimumSize(QSize(m_width, m_height));
    m_view->setMaximumSize(QSize(m_width, m_height));
    m_view->resize(m_width, m_height);
    if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
        layerWin->setDesiredSize(QSize(m_width, m_height));
    }
    applyPositionAndMargins();
    updateBlurMask();
}

void DesktopWidgetWindow::applyPositionAndMargins() {
    const QRect geom = targetScreenGeometry();
    const int maxX = std::max(0, geom.width() - m_width);
    const int maxY = std::max(0, geom.height() - m_height);
    m_x = std::clamp(m_x, 0, maxX);
    m_y = std::clamp(m_y, 0, maxY);

    if (auto *layerWin = LayerShellQt::Window::get(m_view.get())) {
        layerWin->setMargins(QMargins(m_x, m_y, 0, 0));
    }
    m_view->requestUpdate();
}

void DesktopWidgetWindow::updateBlurMask() {
    if (!m_view || m_width <= 0 || m_height <= 0) {
        return;
    }
    QPainterPath path;
    path.addRoundedRect(QRectF(0, 0, m_width, m_height), 26.0, 26.0);
    const QRegion region(path.toFillPolygon().toPolygon());
    // Call unconditionally: on KWin Wayland, ext_background_effect_manager_v1 binds
    // asynchronously and KF6WindowSystem attaches/re-applies blur once the surface is ready.
    KWindowEffects::enableBlurBehind(m_view.get(), true, region);
}

void DesktopWidgetWindow::showContextMenu(const QString &deviceId, double localX, double localY) {
    hideHoverTooltip();
    auto *menu = new QMenu();
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto *modeGroup = new QActionGroup(menu);
    modeGroup->setExclusive(true);
    const bool isMinimal = m_deviceManager->minimalMode();

    QAction *detailedAct = menu->addAction(QStringLiteral("Детальний режим"));
    detailedAct->setCheckable(true);
    detailedAct->setChecked(!isMinimal);
    modeGroup->addAction(detailedAct);
    connect(detailedAct, &QAction::triggered, this, [this]() {
        m_deviceManager->setMinimalMode(false);
    });

    QAction *minimalAct = menu->addAction(QStringLiteral("Мінімалізм"));
    minimalAct->setCheckable(true);
    minimalAct->setChecked(isMinimal);
    modeGroup->addAction(minimalAct);
    connect(minimalAct, &QAction::triggered, this, [this]() {
        m_deviceManager->setMinimalMode(true);
    });

    menu->addSeparator();

    if (!deviceId.isEmpty()) {
        QAction *resetAct = menu->addAction(QStringLiteral("Скинути цикл"));
        connect(resetAct, &QAction::triggered, this, [this, deviceId]() {
            m_deviceManager->resetDeviceCycle(deviceId);
        });
        menu->addSeparator();
    }

    QAction *addAct = menu->addAction(QStringLiteral("Додати девайс…"));
    connect(addAct, &QAction::triggered, this, &DesktopWidgetWindow::addDeviceRequested);

    menu->winId();
    if (QWindow *menuWin = menu->windowHandle()) {
        menuWin->setTransientParent(m_view.get());
    }
    const QPoint localPt(static_cast<int>(std::lround(localX)), static_cast<int>(std::lround(localY)));
    menu->popup(m_view->mapToGlobal(localPt));
}

void DesktopWidgetWindow::showHoverTooltip(int index, double, double) {
    const QVariantMap d = m_deviceManager->deviceTooltipData(index);
    if (d.isEmpty()) {
        hideHoverTooltip();
        return;
    }

    const QString name = d.value(QStringLiteral("name")).toString().toHtmlEscaped();
    const QString stateLabel = d.value(QStringLiteral("stateLabel")).toString().toHtmlEscaped();
    const bool hasBattery = d.value(QStringLiteral("hasBattery")).toBool();
    const int pct = d.value(QStringLiteral("batteryPercent")).toInt();
    const QString voltage = d.value(QStringLiteral("voltageText")).toString().toHtmlEscaped();
    const QString polling = d.value(QStringLiteral("pollingText")).toString().toHtmlEscaped();
    const QString dpi = d.value(QStringLiteral("dpiText")).toString().toHtmlEscaped();
    const QString activeDetailed = d.value(QStringLiteral("activeTimeDetailed")).toString().toHtmlEscaped();
    const QString calendarDetailed = d.value(QStringLiteral("calendarTimeDetailed")).toString().toHtmlEscaped();
    const QString startDate = d.value(QStringLiteral("cycleStartDate")).toString().toHtmlEscaped();
    const QString delta = d.value(QStringLiteral("cycleDeltaText")).toString().toHtmlEscaped();

    QStringList line2;
    if (hasBattery) {
        QString battPart = QStringLiteral("Заряд: <b>%1%</b>").arg(pct);
        if (!voltage.isEmpty()) {
            battPart += QStringLiteral(" (%1)").arg(voltage);
        }
        line2.append(battPart);
    }
    if (!polling.isEmpty()) line2.append(polling);
    if (!dpi.isEmpty())     line2.append(dpi);

    QString html = QStringLiteral("<b>%1</b> · %2").arg(name, stateLabel);
    if (!line2.isEmpty()) {
        html += QStringLiteral("<br>") + line2.join(QStringLiteral(" · "));
    }
    html += QStringLiteral("<br>Активно за цикл: <b>%1</b>").arg(activeDetailed);
    if (!delta.isEmpty()) {
        html += QStringLiteral(" (%1)").arg(delta);
    }
    html += QStringLiteral("<br>Календарно: <b>%1</b>").arg(calendarDetailed);
    if (!startDate.isEmpty()) {
        html += QStringLiteral(" (з %1)").arg(startDate);
    }

    m_tooltip->setText(html);
    m_tooltip->adjustSize();
    m_tooltip->winId(); // Ensure QWindow exists for LayerShellQt

    const QRect geom = targetScreenGeometry();
    const int tipW = m_tooltip->width();
    const int tipH = m_tooltip->height();

    int tipX = std::clamp(m_x + (m_width - tipW) / 2, 8, std::max(8, geom.width() - tipW - 8));
    int tipY = m_y + m_height + 10;
    if (tipY + tipH + 8 > geom.height()) {
        tipY = std::max(8, m_y - tipH - 10);
    }

    if (QWindow *tw = m_tooltip->windowHandle()) {
        if (auto *layerTip = LayerShellQt::Window::get(tw)) {
            layerTip->setLayer(LayerShellQt::Window::LayerOverlay);
            layerTip->setAnchors(LayerShellQt::Window::Anchors(
                LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft));
            layerTip->setExclusiveZone(-1);
            layerTip->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layerTip->setActivateOnShow(false);
            layerTip->setDesiredSize(m_tooltip->size());
            layerTip->setMargins(QMargins(tipX, tipY, 0, 0));
            if (QScreen *s = resolveTargetScreen()) {
                layerTip->setScreen(s);
            }
        }
        QPainterPath tipPath;
        tipPath.addRoundedRect(QRectF(0, 0, tipW, tipH), 14.0, 14.0);
        KWindowEffects::enableBlurBehind(tw, true, QRegion(tipPath.toFillPolygon().toPolygon()));
    }
    m_tooltip->show();
}

void DesktopWidgetWindow::hideHoverTooltip() {
    if (m_tooltip && m_tooltip->isVisible()) {
        m_tooltip->hide();
    }
}

} // namespace bw
