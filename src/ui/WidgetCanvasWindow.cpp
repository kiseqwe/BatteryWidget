#include "ui/WidgetCanvasWindow.h"

#include <QEvent>
#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QRegularExpression>
#include <QSurfaceFormat>
#include <QSvgRenderer>
#include <algorithm>
#include <cmath>

namespace bw {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kRippleDurationMs = 420;

double easeOutCubic(double t) {
    const double u = 1.0 - std::clamp(t, 0.0, 1.0);
    return 1.0 - u * u * u;
}

QColor lerpColor(const QColor &a, const QColor &b, double t) {
    const double k = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(
        a.redF() + (b.redF() - a.redF()) * k,
        a.greenF() + (b.greenF() - a.greenF()) * k,
        a.blueF() + (b.blueF() - a.blueF()) * k,
        a.alphaF() + (b.alphaF() - a.alphaF()) * k);
}

QFont makeUiFont(int pixelSize, QFont::Weight weight = QFont::Normal) {
    QFont f;
    f.setFamilies({
        QStringLiteral("JetBrainsMono Nerd Font"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("monospace"),
    });
    f.setPixelSize(pixelSize);
    f.setWeight(weight);
    return f;
}

} // namespace

void WidgetCanvasWindow::AnimDouble::animateTo(double target, qint64 nowMs, int durMs) {
    if (durMs <= 0 || std::abs(current - target) < 1e-4) {
        snap(target);
        return;
    }
    if (active && std::abs(to - target) < 1e-4) {
        return;
    }
    from = current;
    to = target;
    startMs = nowMs;
    durationMs = durMs;
    active = true;
}

bool WidgetCanvasWindow::AnimDouble::tick(qint64 nowMs) {
    if (!active) {
        return false;
    }
    const double elapsed = static_cast<double>(nowMs - startMs);
    if (elapsed >= durationMs) {
        current = to;
        active = false;
        return false;
    }
    const double k = easeOutCubic(elapsed / durationMs);
    current = from + (to - from) * k;
    return true;
}

void WidgetCanvasWindow::AnimColor::animateTo(const QColor &target, qint64 nowMs, int durMs) {
    if (!current.isValid() || durMs <= 0 || current == target) {
        snap(target);
        return;
    }
    if (active && to == target) {
        return;
    }
    from = current;
    to = target;
    startMs = nowMs;
    durationMs = durMs;
    active = true;
}

bool WidgetCanvasWindow::AnimColor::tick(qint64 nowMs) {
    if (!active) {
        return false;
    }
    const double elapsed = static_cast<double>(nowMs - startMs);
    if (elapsed >= durationMs) {
        current = to;
        active = false;
        return false;
    }
    current = lerpColor(from, to, easeOutCubic(elapsed / durationMs));
    return true;
}

WidgetCanvasWindow::WidgetCanvasWindow(DeviceManager *deviceManager,
                                       ThemeEngine *themeEngine,
                                       QWindow *parent)
    : QRasterWindow(parent),
      m_deviceManager(deviceManager),
      m_themeEngine(themeEngine) {
    QSurfaceFormat fmt = format();
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);
    setFlags(Qt::FramelessWindowHint);

    m_clock.start();

    m_animTimer.setInterval(16);
    m_animTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_animTimer, &QTimer::timeout, this, &WidgetCanvasWindow::onAnimTick);

    m_hoverTimer.setSingleShot(true);
    m_hoverTimer.setInterval(300);
    connect(&m_hoverTimer, &QTimer::timeout, this, [this]() {
        if (m_isHovered && !m_dragging && m_hoveredIndex >= 0 && m_hoveredIndex < m_devices.size()) {
            emit hoverTooltipRequested(m_hoveredIndex, m_lastHoverPos.x(), m_lastHoverPos.y());
        }
    });

    m_appearOpacity.snap(0.0);
    m_appearScale.snap(0.96);
    m_pressScale.snap(1.0);
    m_cardHover.snap(0.0);
    m_tiltX.snap(0.0);
    m_tiltY.snap(0.0);

    syncFromTheme(false);
    syncFromModel(false);

    if (m_deviceManager) {
        auto onModelUpdated = [this]() { syncFromModel(true); };
        connect(m_deviceManager, &DeviceManager::countChanged, this, onModelUpdated);
        connect(m_deviceManager, &DeviceManager::minimalModeChanged, this, onModelUpdated);
        connect(m_deviceManager, &DeviceManager::anyChargingChanged, this, onModelUpdated);
        connect(m_deviceManager, &QAbstractItemModel::dataChanged, this,
                [this](const QModelIndex &, const QModelIndex &, const QList<int> &) { syncFromModel(true); });
        connect(m_deviceManager, &QAbstractItemModel::modelReset, this, onModelUpdated);
        connect(m_deviceManager, &QAbstractItemModel::rowsInserted, this,
                [this](const QModelIndex &, int, int) { syncFromModel(true); });
        connect(m_deviceManager, &QAbstractItemModel::rowsRemoved, this,
                [this](const QModelIndex &, int, int) { syncFromModel(true); });
    }

    if (m_themeEngine) {
        connect(m_themeEngine, &ThemeEngine::themeChanged, this, [this]() { syncFromTheme(true); });
    }
}

int WidgetCanvasWindow::targetWidth() const {
    const int count = m_devices.size();
    const bool minimal = m_deviceManager && m_deviceManager->minimalMode();
    if (count == 0) {
        return 224;
    }
    if (minimal) {
        return (count == 1) ? 86 : std::max(164, count * 74 + 18);
    }
    return (count == 1) ? 246 : std::max(170, count * 76 + 18);
}

int WidgetCanvasWindow::targetHeight() const {
    const int count = m_devices.size();
    const bool minimal = m_deviceManager && m_deviceManager->minimalMode();
    if (count == 0) {
        return 78;
    }
    if (minimal) {
        return (count == 1) ? 92 : 94;
    }
    return (count == 1) ? 92 : 104;
}

int WidgetCanvasWindow::surfaceWidth() const {
    const int count = m_devices.size();
    if (count == 0) {
        return 224;
    }
    if (count == 1) {
        return 246;
    }
    return std::max(170, count * 76 + 18);
}

int WidgetCanvasWindow::surfaceHeight() const {
    const int count = m_devices.size();
    if (count == 0) {
        return 78;
    }
    if (count == 1) {
        return 92;
    }
    return 104;
}

void WidgetCanvasWindow::setCardOffset(int x, int y) {
    if (m_cardOffsetX == x && m_cardOffsetY == y) {
        return;
    }
    m_cardOffsetX = x;
    m_cardOffsetY = y;
    m_hasDirtyPaint = true;
    update();
}

void WidgetCanvasWindow::setScreenBackdropGeometry(const QRect &screenCardRect, const QSize &screenSize) {
    if (m_screenCardRect == screenCardRect && m_screenSize == screenSize) {
        return;
    }
    m_screenCardRect = screenCardRect;
    m_screenSize = screenSize;
    m_cachedGlassKey.valid = false;
    m_hasDirtyPaint = true;
    update();
}

void WidgetCanvasWindow::requestCompositorSync() {
    m_compositorSyncPending = true;
    requestUpdate();
}

double WidgetCanvasWindow::currentCardRadius() const {
    return m_cornerRadius.current;
}

void WidgetCanvasWindow::startAppearAnimation() {
    const qint64 now = m_clock.elapsed();
    m_appearOpacity.snap(0.0);
    m_appearScale.snap(0.96);
    m_appearOpacity.animateTo(1.0, now, 220);
    m_appearScale.animateTo(1.0, now, 240);
    ensureAnimating();
    m_hasDirtyPaint = true;
    update();
}

QColor WidgetCanvasWindow::computeTargetRingColor(const DeviceSnapshot &dev) const {
    if (!dev.hasBattery) {
        return m_themeEngine ? m_themeEngine->ringTrackColor() : QColor(255, 255, 255, 61);
    }
    if (dev.isCharging) {
        return m_themeEngine ? m_themeEngine->chargingColor() : QColor(0x62, 0xb8, 0x7e);
    }
    if (dev.batteryPercent > 30) {
        return m_themeEngine ? m_themeEngine->ringDefaultColor() : QColor(0xd9, 0xdd, 0xe3);
    }
    const bool light = m_themeEngine && m_themeEngine->isLight();
    if (dev.batteryPercent > 15) {
        return light ? QColor(0xb4, 0x7a, 0x16) : QColor(0xc9, 0x9f, 0x45);
    }
    return light ? QColor(0xb8, 0x3b, 0x35) : QColor(0xcc, 0x5a, 0x54);
}

void WidgetCanvasWindow::syncFromTheme(bool animate) {
    const qint64 now = m_clock.elapsed();
    const QColor surface = m_themeEngine ? m_themeEngine->surfaceColor() : QColor(0x20, 0x23, 0x26);
    const QColor b1 = m_themeEngine ? m_themeEngine->borderColor1() : QColor(0x62, 0xb8, 0x7e);
    const QColor b2 = m_themeEngine ? m_themeEngine->borderColor2() : QColor(0x8a, 0xd3, 0xa2);
    const QColor fgP = m_themeEngine ? m_themeEngine->fgPrimary() : QColor(252, 252, 252, 235);
    const QColor fgS = m_themeEngine ? m_themeEngine->fgSecondary() : QColor(252, 252, 252, 145);
    const QColor fgM = m_themeEngine ? m_themeEngine->fgMuted() : QColor(252, 252, 252, 198);
    const bool gradOn = m_themeEngine && m_themeEngine->borderGradientEnabled();
    const double bOp = gradOn ? m_themeEngine->borderOpacity() : 0.0;
    const double ambOp = gradOn ? m_themeEngine->ambientTintOpacity() : 0.0;
    const bool isLiquid = !m_themeEngine || m_themeEngine->isLiquidGlass();
    const double refrTarget = (isLiquid && m_themeEngine) ? m_themeEngine->refraction() : 0.0;
    const double radiusTarget = isLiquid ? LiquidGlassRenderer::kLiquidRadius : LiquidGlassRenderer::kClassicRadius;

    if (animate) {
        m_animSurface.animateTo(surface, now, 280);
        m_animBorder1.animateTo(b1, now, 280);
        m_animBorder2.animateTo(b2, now, 280);
        m_fgPrimary.animateTo(fgP, now, 240);
        m_fgSecondary.animateTo(fgS, now, 240);
        m_fgMuted.animateTo(fgM, now, 240);
        m_borderOpacity.animateTo(bOp, now, 240);
        m_ambientOpacity.animateTo(ambOp, now, 240);
        m_refraction.animateTo(refrTarget, now, 220);
        m_cornerRadius.animateTo(radiusTarget, now, 220);
    } else {
        m_animSurface.snap(surface);
        m_animBorder1.snap(b1);
        m_animBorder2.snap(b2);
        m_fgPrimary.snap(fgP);
        m_fgSecondary.snap(fgS);
        m_fgMuted.snap(fgM);
        m_borderOpacity.snap(bOp);
        m_ambientOpacity.snap(ambOp);
        m_refraction.snap(refrTarget);
        m_cornerRadius.snap(radiusTarget);
    }
    m_cachedGlassKey.valid = false;
    if (!isLiquid) {
        m_cachedGlassBody = QImage();
        m_lensField.clear();
    }

    const QString tint = m_themeEngine ? m_themeEngine->iconTintHex() : QStringLiteral("ffffff");
    if (tint != m_cachedTintHex) {
        m_iconCache.clear();
        m_cachedTintHex = tint;
    }

    // Re-target per-device ring colors for the new theme
    for (int i = 0; i < m_devices.size() && i < static_cast<int>(m_deviceAnims.size()); ++i) {
        const QColor targetRing = computeTargetRingColor(m_devices[i]);
        if (animate) {
            m_deviceAnims[i].ringColor.animateTo(targetRing, now, 320);
        } else {
            m_deviceAnims[i].ringColor.snap(targetRing);
        }
    }

    if (animate) {
        ensureAnimating();
    }
    m_hasDirtyPaint = true;
    update();
}

void WidgetCanvasWindow::syncFromModel(bool animate) {
    const qint64 now = m_clock.elapsed();

    QList<DeviceSnapshot> next;
    if (m_deviceManager) {
        const int count = m_deviceManager->rowCount();
        next.reserve(count);
        for (int i = 0; i < count; ++i) {
            const QModelIndex idx = m_deviceManager->index(i, 0);
            DeviceSnapshot snap;
            snap.deviceId = m_deviceManager->data(idx, DeviceManager::IdRole).toString();
            snap.name = m_deviceManager->data(idx, DeviceManager::NameRole).toString();
            snap.icon = m_deviceManager->data(idx, DeviceManager::IconRole).toString();
            snap.batteryPercent = m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt();
            snap.hasBattery = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
            snap.isCharging = m_deviceManager->data(idx, DeviceManager::IsChargingRole).toBool();
            snap.isSleeping = m_deviceManager->data(idx, DeviceManager::IsSleepingRole).toBool();
            snap.isDisconnected = m_deviceManager->data(idx, DeviceManager::IsDisconnectedRole).toBool();
            snap.isWiredOnly = m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool();
            snap.hasHubUrl = m_deviceManager->data(idx, DeviceManager::HasHubUrlRole).toBool();
            snap.hubHost = m_deviceManager->data(idx, DeviceManager::HubHostRole).toString();
            snap.pollingText = m_deviceManager->data(idx, DeviceManager::PollingTextRole).toString();
            snap.dpiText = m_deviceManager->data(idx, DeviceManager::DpiTextRole).toString();
            snap.activeTimeCompact = m_deviceManager->data(idx, DeviceManager::ActiveTimeCompactRole).toString();
            next.append(std::move(snap));
        }
    }

    // Preserve existing per-device animations matched by deviceId
    std::vector<DeviceAnimState> nextAnims;
    nextAnims.reserve(static_cast<size_t>(next.size()));
    const bool minimal = m_deviceManager && m_deviceManager->minimalMode();
    const bool isSingle = (next.size() == 1);

    for (int i = 0; i < next.size(); ++i) {
        const DeviceSnapshot &dev = next[i];
        DeviceAnimState st;
        for (const auto &old : m_deviceAnims) {
            if (old.deviceId == dev.deviceId) {
                st = old;
                break;
            }
        }
        st.deviceId = dev.deviceId;

        const double pctTarget = dev.hasBattery ? std::clamp(static_cast<double>(dev.batteryPercent), 0.0, 100.0) : 0.0;
        const QColor colorTarget = computeTargetRingColor(dev);
        const double ringSizeTarget = isSingle ? 50.0 : (minimal ? 48.0 : 46.0);
        const double opTarget = (dev.isSleeping || dev.isDisconnected) ? 0.50 : 1.0;
        const double glowTarget = dev.isCharging ? 1.0 : 0.0;
        const double boltTarget = dev.isCharging ? 1.0 : 0.62;
        const double hoverTarget = (m_hoveredIndex == i && dev.hasHubUrl) ? 1.0 : 0.0;

        if (!st.initialized || !animate) {
            st.percent.snap(pctTarget);
            st.ringColor.snap(colorTarget);
            st.ringSize.snap(ringSizeTarget);
            st.opacity.snap(opTarget);
            st.chargeGlow.snap(glowTarget);
            st.boltScale.snap(boltTarget);
            st.hoverLevel.snap(hoverTarget);
            st.initialized = true;
        } else {
            st.percent.animateTo(pctTarget, now, 380);
            st.ringColor.animateTo(colorTarget, now, 320);
            st.ringSize.animateTo(ringSizeTarget, now, 260);
            st.opacity.animateTo(opTarget, now, 240);
            st.chargeGlow.animateTo(glowTarget, now, 360);
            st.boltScale.animateTo(boltTarget, now, 240);
            st.hoverLevel.animateTo(hoverTarget, now, 180);
        }
        nextAnims.push_back(std::move(st));
    }

    m_devices = std::move(next);
    m_deviceAnims = std::move(nextAnims);
    if (m_hoveredIndex >= m_devices.size()) {
        m_hoveredIndex = -1;
    }

    const int sw = surfaceWidth();
    const int sh = surfaceHeight();
    if (sw != m_lastEmittedSurfaceW || sh != m_lastEmittedSurfaceH) {
        m_lastEmittedSurfaceW = sw;
        m_lastEmittedSurfaceH = sh;
        emit surfaceSizeChanged(sw, sh);
    }

    const int tw = targetWidth();
    const int th = targetHeight();
    const double ringXTarget = minimal ? std::round(((tw - 4) - 50.0) / 2.0) : 12.0;
    const double infoXTarget = minimal ? 64.0 : 76.0;
    const double infoOpTarget = minimal ? 0.0 : 1.0;
    const double emptyOpTarget = m_devices.isEmpty() ? 1.0 : 0.0;
    const double multiSpTarget = minimal ? 6.0 : 8.0;
    const double multiSlotHTarget = minimal ? 78.0 : 88.0;
    const double multiCapOpTarget = minimal ? 0.0 : 1.0;

    if (animate) {
        m_cardW.animateTo(tw, now, 260);
        m_cardH.animateTo(th, now, 260);
        m_singleRingX.animateTo(ringXTarget, now, 260);
        m_singleInfoX.animateTo(infoXTarget, now, 240);
        m_singleInfoOpacity.animateTo(infoOpTarget, now, minimal ? 130 : 230);
        m_emptyOpacity.animateTo(emptyOpTarget, now, 200);
        m_multiSpacing.animateTo(multiSpTarget, now, 240);
        m_multiSlotH.animateTo(multiSlotHTarget, now, 240);
        m_multiCaptionOpacity.animateTo(multiCapOpTarget, now, 160);
        ensureAnimating();
    } else {
        m_cardW.snap(tw);
        m_cardH.snap(th);
        m_singleRingX.snap(ringXTarget);
        m_singleInfoX.snap(infoXTarget);
        m_singleInfoOpacity.snap(infoOpTarget);
        m_emptyOpacity.snap(emptyOpTarget);
        m_multiSpacing.snap(multiSpTarget);
        m_multiSlotH.snap(multiSlotHTarget);
        m_multiCaptionOpacity.snap(multiCapOpTarget);
        m_lastEmittedCardW = tw;
        m_lastEmittedCardH = th;
        emit cardRectChanged(tw, th);
        // Still start animation timer if a device is already charging on startup
        for (const auto &dev : m_devices) {
            if (dev.isCharging) {
                ensureAnimating();
                break;
            }
        }
    }

    m_hasDirtyPaint = true;
    update();
}

void WidgetCanvasWindow::ensureAnimating() {
    if (!m_animTimer.isActive()) {
        m_animTimer.start();
    }
}

void WidgetCanvasWindow::onAnimTick() {
    const qint64 now = m_clock.elapsed();
    bool anyActive = false;

    anyActive |= m_cardW.tick(now);
    anyActive |= m_cardH.tick(now);
    anyActive |= m_appearOpacity.tick(now);
    anyActive |= m_appearScale.tick(now);
    anyActive |= m_pressScale.tick(now);
    anyActive |= m_cardHover.tick(now);
    anyActive |= m_singleRingX.tick(now);
    anyActive |= m_singleInfoX.tick(now);
    anyActive |= m_singleInfoOpacity.tick(now);
    anyActive |= m_emptyOpacity.tick(now);
    anyActive |= m_multiSpacing.tick(now);
    anyActive |= m_multiSlotH.tick(now);
    anyActive |= m_multiCaptionOpacity.tick(now);

    anyActive |= m_animSurface.tick(now);
    anyActive |= m_animBorder1.tick(now);
    anyActive |= m_animBorder2.tick(now);
    anyActive |= m_fgPrimary.tick(now);
    anyActive |= m_fgSecondary.tick(now);
    anyActive |= m_fgMuted.tick(now);
    anyActive |= m_borderOpacity.tick(now);
    anyActive |= m_ambientOpacity.tick(now);
    anyActive |= m_refraction.tick(now);
    anyActive |= m_cornerRadius.tick(now);
    anyActive |= m_tiltX.tick(now);
    anyActive |= m_tiltY.tick(now);

    if (m_rippleActive) {
        if (now - m_rippleStartMs >= kRippleDurationMs) {
            m_rippleActive = false;
            m_cachedGlassKey.valid = false;
        } else {
            anyActive = true;
        }
    }

    bool anyChargingVisual = false;
    for (size_t i = 0; i < m_deviceAnims.size(); ++i) {
        auto &st = m_deviceAnims[i];
        anyActive |= st.percent.tick(now);
        anyActive |= st.ringColor.tick(now);
        anyActive |= st.ringSize.tick(now);
        anyActive |= st.opacity.tick(now);
        anyActive |= st.chargeGlow.tick(now);
        anyActive |= st.boltScale.tick(now);
        anyActive |= st.hoverLevel.tick(now);
        if (i < static_cast<size_t>(m_devices.size()) && (m_devices[i].isCharging || st.chargeGlow.current > 0.01)) {
            anyChargingVisual = true;
        }
    }

    const int curW = static_cast<int>(std::lround(m_cardW.current));
    const int curH = static_cast<int>(std::lround(m_cardH.current));
    if (curW != m_lastEmittedCardW || curH != m_lastEmittedCardH) {
        m_lastEmittedCardW = curW;
        m_lastEmittedCardH = curH;
        emit cardRectChanged(curW, curH);
    }

    if (!anyActive && !anyChargingVisual) {
        m_animTimer.stop();
    }
    m_hasDirtyPaint = true;
    update();
}

QRectF WidgetCanvasWindow::cardRectF() const {
    return QRectF(m_cardOffsetX, m_cardOffsetY, std::max(1.0, m_cardW.current), std::max(1.0, m_cardH.current));
}

QRectF WidgetCanvasWindow::contentRectF() const {
    return cardRectF().adjusted(2.0, 2.0, -2.0, -2.0);
}

QRectF WidgetCanvasWindow::multiSlotRect(int index, int count) const {
    const QRectF content = contentRectF();
    const double slotW = 68.0;
    const double slotH = m_multiSlotH.current;
    const double sp = m_multiSpacing.current;
    const double totalW = count * slotW + std::max(0, count - 1) * sp;
    const double startX = content.x() + (content.width() - totalW) * 0.5;
    const double startY = content.y() + (content.height() - slotH) * 0.5;
    return QRectF(startX + index * (slotW + sp), startY, slotW, slotH);
}

int WidgetCanvasWindow::hitTestDevice(const QPointF &pos) const {
    if (!cardRectF().contains(pos) || m_devices.isEmpty()) {
        return -1;
    }
    if (m_devices.size() == 1) {
        return 0;
    }
    for (int i = 0; i < m_devices.size(); ++i) {
        if (multiSlotRect(i, m_devices.size()).contains(pos)) {
            return i;
        }
    }
    return -1;
}

QPixmap WidgetCanvasWindow::getTintedIconPixmap(const QString &iconName, const QString &tintHex, int logicalSize) {
    const double dpr = std::max(1.0, devicePixelRatio());
    const int px = std::max(8, static_cast<int>(std::lround(logicalSize * dpr)));
    const QString safeName = iconName.isEmpty() ? QStringLiteral("generic") : iconName;
    const QString key = QStringLiteral("%1|%2|%3").arg(safeName, tintHex).arg(px);

    auto it = m_iconCache.constFind(key);
    if (it != m_iconCache.constEnd()) {
        return it.value();
    }
    if (m_iconCache.size() > 32) {
        m_iconCache.clear();
    }

    QString hex = tintHex.trimmed();
    if (!hex.startsWith(QLatin1Char('#'))) {
        hex.prepend(QLatin1Char('#'));
    }
    const QColor tintColor(hex);
    const QString safeHex = tintColor.isValid() ? tintColor.name(QColor::HexRgb) : QStringLiteral("#ffffff");

    QFile f(QStringLiteral(":/icons/%1.svg").arg(safeName));
    if (!f.open(QIODevice::ReadOnly)) {
        f.setFileName(QStringLiteral(":/icons/generic.svg"));
        if (!f.open(QIODevice::ReadOnly)) {
            return {};
        }
    }
    QString svgText = QString::fromUtf8(f.readAll());
    static const QRegularExpression whiteRe(QStringLiteral("#ffffff"), QRegularExpression::CaseInsensitiveOption);
    svgText.replace(whiteRe, safeHex);

    if (tintColor.isValid() && tintColor.lightnessF() < 0.45f) {
        static const QRegularExpression wheelRe(QStringLiteral("#5b6677"), QRegularExpression::CaseInsensitiveOption);
        svgText.replace(wheelRe, QStringLiteral("#e2e7ee"));
    }

    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QSvgRenderer renderer(svgText.toUtf8());
    if (renderer.isValid()) {
        QPainter rp(&img);
        rp.setRenderHint(QPainter::Antialiasing, true);
        rp.setRenderHint(QPainter::SmoothPixmapTransform, true);
        renderer.render(&rp, QRectF(0, 0, px, px));
        rp.end();
    }
    QPixmap pm = QPixmap::fromImage(img);
    pm.setDevicePixelRatio(dpr);
    m_iconCache.insert(key, pm);
    return pm;
}

QPixmap WidgetCanvasWindow::getBoltPixmap(int logicalSize) {
    const double dpr = std::max(1.0, devicePixelRatio());
    const int px = std::max(6, static_cast<int>(std::lround(logicalSize * dpr)));
    const QString key = QStringLiteral("__bolt__|%1").arg(px);

    auto it = m_iconCache.constFind(key);
    if (it != m_iconCache.constEnd()) {
        return it.value();
    }

    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QSvgRenderer renderer(QStringLiteral(":/icons/bolt.svg"));
    if (renderer.isValid()) {
        QPainter rp(&img);
        rp.setRenderHint(QPainter::Antialiasing, true);
        rp.setRenderHint(QPainter::SmoothPixmapTransform, true);
        renderer.render(&rp, QRectF(0, 0, px, px));
        rp.end();
    }
    QPixmap pm = QPixmap::fromImage(img);
    pm.setDevicePixelRatio(dpr);
    m_iconCache.insert(key, pm);
    return pm;
}

void WidgetCanvasWindow::paintEvent(QPaintEvent *) {
    m_hasDirtyPaint = false;
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(0, 0, width(), height(), Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRectF card = cardRectF();
    if (card.width() < 2.0 || card.height() < 2.0 || m_appearOpacity.current < 0.005) {
        emit framePainted();
        return;
    }

    p.save();
    p.setOpacity(std::clamp(m_appearOpacity.current, 0.0, 1.0));

    const double sc = m_appearScale.current * m_pressScale.current;
    if (std::abs(sc - 1.0) > 0.0005) {
        const QPointF center = card.center();
        p.translate(center);
        p.scale(sc, sc);
        p.translate(-center);
    }

    paintGlassAndBorder(p, card);

    const QRectF content = card.adjusted(2.0, 2.0, -2.0, -2.0);
    const double contentR = std::max(0.0, currentCardRadius() - 2.0);
    QPainterPath clipPath;
    clipPath.addRoundedRect(content, contentR, contentR);
    p.setClipPath(clipPath);

    if (m_devices.isEmpty()) {
        paintEmptyState(p, content);
    } else if (m_devices.size() == 1 && !m_deviceAnims.empty()) {
        paintSingleDevice(p, content, m_devices[0], m_deviceAnims[0]);
    } else {
        paintMultiDevices(p, content);
    }

    p.restore();
    emit framePainted();
}

void WidgetCanvasWindow::ensureLiquidBackdropCache(const QRectF &card, const LiquidGlassParams &params) {
    if (!params.backdrop || params.backdrop->isNull() || params.refraction <= 0.005 ||
        !params.screenCardRect.isValid() || !params.screenSize.isValid()) {
        m_cachedGlassBody = QImage();
        m_cachedGlassKey.valid = false;
        return;
    }

    const quint64 wpRev = m_themeEngine ? m_themeEngine->wallpaperRevision() : 0;
    const double dpr = std::max(1.0, devicePixelRatio());
    const int pw = std::max(2, static_cast<int>(std::lround(card.width() * dpr)));
    const int ph = std::max(2, static_cast<int>(std::lround(card.height() * dpr)));

    LiquidCacheKey key;
    key.valid = true;
    key.pw = pw;
    key.ph = ph;
    key.dprQ = static_cast<int>(std::lround(dpr * 100));
    key.cardX = static_cast<int>(std::lround(params.screenCardRect.x()));
    key.cardY = static_cast<int>(std::lround(params.screenCardRect.y()));
    key.cardW = static_cast<int>(std::lround(params.screenCardRect.width()));
    key.cardH = static_cast<int>(std::lround(params.screenCardRect.height()));
    key.scrW = static_cast<int>(std::lround(params.screenSize.width()));
    key.scrH = static_cast<int>(std::lround(params.screenSize.height()));
    key.wpRev = wpRev;
    key.refrQ = static_cast<int>(std::lround(params.refraction * 1000));
    key.opQ = static_cast<int>(std::lround(params.glassOpacity * 1000));
    key.surfaceRgba = params.surfaceColor.rgba();
    key.isLight = params.isLight;
    key.tiltXQ = static_cast<int>(std::lround(params.tiltNorm.x() * 40));
    key.tiltYQ = static_cast<int>(std::lround(params.tiltNorm.y() * 40));
    key.rippleQ = params.hasRipple ? static_cast<int>(std::lround(params.rippleProgress * 60)) : -1;
    key.hoverQ = static_cast<int>(std::lround(params.hoverLevel * 40));
    key.radiusQ = static_cast<int>(std::lround(params.cornerRadius * 10));

    if (m_cachedGlassKey == key && !m_cachedGlassBody.isNull()) {
        return;
    }

    LiquidGlassParams renderParams = params;
    renderParams.pixelSize = QSize(pw, ph);
    renderParams.dpr = dpr;
    if (LiquidGlassRenderer::renderRefractedBodyWithCache(renderParams, m_lensField, m_cachedGlassBody)) {
        m_cachedGlassKey = key;
    } else {
        m_cachedGlassBody = QImage();
        m_cachedGlassKey.valid = false;
    }
}

void WidgetCanvasWindow::paintGlassAndBorder(QPainter &p, const QRectF &card) {
    const bool isLiquid = !m_themeEngine || m_themeEngine->isLiquidGlass();
    if (!isLiquid) {
        paintClassicGlassAndBorder(p, card);
        return;
    }

    LiquidGlassParams params;
    params.dpr = std::max(1.0, devicePixelRatio());
    params.cornerRadius = currentCardRadius();
    params.refraction = m_refraction.current;
    params.glassOpacity = m_themeEngine ? m_themeEngine->glassOpacity() : 0.60;
    params.isLight = m_themeEngine && m_themeEngine->isLight();
    params.surfaceColor = m_animSurface.current;
    params.borderColor1 = m_animBorder1.current;
    params.borderColor2 = m_animBorder2.current;
    params.neutralBorderColor = m_themeEngine ? m_themeEngine->neutralBorderColor() : QColor(255, 255, 255, 36);
    params.borderWidth = m_themeEngine ? m_themeEngine->borderWidth() : 1.25;
    params.borderOpacity = m_borderOpacity.current;
    params.ambientOpacity = m_ambientOpacity.current;
    params.hoverLevel = m_cardHover.current;
    params.tiltNorm = QPointF(m_tiltX.current, m_tiltY.current);

    if (m_rippleActive) {
        const double rawT = std::clamp(static_cast<double>(m_clock.elapsed() - m_rippleStartMs) / kRippleDurationMs,
                                       0.0, 1.0);
        params.hasRipple = true;
        params.rippleOriginNorm = m_rippleOriginNorm;
        params.rippleProgress = easeOutCubic(rawT);
    }

    if (m_themeEngine && !m_themeEngine->wallpaperBackdrop().isNull() &&
        m_screenCardRect.isValid() && m_screenSize.isValid()) {
        params.backdrop = &m_themeEngine->wallpaperBackdrop();
        // Match animated card size in screen coordinates so resizing morphs refraction seamlessly
        params.screenCardRect = QRectF(m_screenCardRect.x(), m_screenCardRect.y(), card.width(), card.height());
        params.screenSize = QSizeF(m_screenSize);
        params.fillMode = m_themeEngine->wallpaperFillMode();
    }

    ensureLiquidBackdropCache(card, params);
    LiquidGlassRenderer::paintGlassSurface(p, card, params, m_cachedGlassBody.isNull() ? nullptr : &m_cachedGlassBody);
}

void WidgetCanvasWindow::paintClassicGlassAndBorder(QPainter &p, const QRectF &card) {
    const bool isLight = m_themeEngine && m_themeEngine->isLight();
    const double hover = m_cardHover.current;
    const double baseGlass = m_themeEngine ? m_themeEngine->glassOpacity() : 0.60;
    const double radius = std::min({currentCardRadius(), card.width() * 0.5, card.height() * 0.5});

    QPainterPath bodyPath;
    bodyPath.addRoundedRect(card, radius, radius);

    p.save();
    p.setClipPath(bodyPath);

    // 1. Base smoked glass body
    QColor bodyCol = m_animSurface.current;
    bodyCol.setAlphaF(std::min(0.95, baseGlass + 0.05 * hover));
    p.fillPath(bodyPath, bodyCol);

    // 2. Whisper-subtle vertical glass depth
    QLinearGradient depthGrad(card.topLeft(), card.bottomLeft());
    depthGrad.setColorAt(0.00, isLight
                                   ? QColor::fromRgbF(1.0, 1.0, 1.0, 0.36 + 0.08 * hover)
                                   : QColor::fromRgbF(1.0, 1.0, 1.0, 0.05 + 0.025 * hover));
    depthGrad.setColorAt(0.45, Qt::transparent);
    depthGrad.setColorAt(1.00, isLight
                                   ? QColor::fromRgbF(0.0, 0.0, 0.0, 0.04)
                                   : QColor::fromRgbF(0.0, 0.0, 0.0, 0.11));
    p.fillPath(bodyPath, depthGrad);

    // 3. Subtle ambient gradient wash matching border palette
    const double ambOp = m_ambientOpacity.current * (1.0 + 0.35 * hover);
    if (ambOp > 0.002) {
        p.save();
        p.setOpacity(p.opacity() * std::min(1.0, ambOp));
        QLinearGradient ambGrad(card.topLeft(), card.topRight());
        const QColor b1 = m_animBorder1.current;
        const QColor b2 = m_animBorder2.current;
        ambGrad.setColorAt(0.00, b1);
        ambGrad.setColorAt(0.55, QColor::fromRgbF(b1.redF(), b1.greenF(), b1.blueF(), 0.25));
        ambGrad.setColorAt(1.00, b2);
        p.fillPath(bodyPath, ambGrad);
        p.restore();
    }

    // 4. Quiet neutral hairline border
    QColor neutral = m_themeEngine ? m_themeEngine->neutralBorderColor() : QColor(255, 255, 255, 30);
    neutral.setAlphaF(std::min(0.45, neutral.alphaF() + 0.06 * hover));
    p.setPen(QPen(neutral, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), std::max(0.0, radius - 0.5), std::max(0.0, radius - 0.5));

    // 5. Crisp vector gradient border ring (OddEvenFill outer minus inner rounded rect)
    const double gradBorderOp = std::min(1.0, m_borderOpacity.current + (m_borderOpacity.current > 0.005 ? 0.14 * hover : 0.0));
    if (gradBorderOp > 0.005) {
        const double bw = m_themeEngine ? m_themeEngine->borderWidth() : 1.25;
        const double innerR = std::max(0.0, radius - bw);
        QPainterPath ringPath;
        ringPath.setFillRule(Qt::OddEvenFill);
        ringPath.addRoundedRect(card, radius, radius);
        ringPath.addRoundedRect(card.adjusted(bw, bw, -bw, -bw), innerR, innerR);

        QLinearGradient borderGrad(card.topLeft(), card.bottomRight());
        borderGrad.setColorAt(0.0, m_animBorder1.current);
        borderGrad.setColorAt(1.0, m_animBorder2.current);

        p.save();
        p.setOpacity(p.opacity() * gradBorderOp);
        p.fillPath(ringPath, borderGrad);
        p.restore();
    }

    p.restore();
}

void WidgetCanvasWindow::paintEmptyState(QPainter &p, const QRectF &content) {
    if (m_emptyOpacity.current < 0.01) {
        return;
    }
    p.save();
    p.setOpacity(p.opacity() * m_emptyOpacity.current);

    const QFont titleFont = makeUiFont(12, QFont::Medium);
    const QFont subFont = makeUiFont(10, QFont::Normal);
    const QFontMetricsF titleFm(titleFont);
    const QFontMetricsF subFm(subFont);
    const double totalH = titleFm.height() + 3.0 + subFm.height();
    const double topY = content.y() + (content.height() - totalH) * 0.5;

    p.setFont(titleFont);
    p.setPen(m_fgPrimary.current);
    p.drawText(QRectF(content.x(), topY, content.width(), titleFm.height()),
               Qt::AlignHCenter | Qt::AlignVCenter,
               QStringLiteral("Немає девайсів"));

    p.setFont(subFont);
    p.setPen(m_fgSecondary.current);
    p.drawText(QRectF(content.x(), topY + titleFm.height() + 3.0, content.width(), subFm.height()),
               Qt::AlignHCenter | Qt::AlignVCenter,
               QStringLiteral("Додайте через іконку в треї"));

    p.restore();
}

void WidgetCanvasWindow::paintSingleDevice(QPainter &p,
                                           const QRectF &content,
                                           const DeviceSnapshot &dev,
                                           const DeviceAnimState &st) {
    const qint64 now = m_clock.elapsed();
    const double chargePhase = std::fmod(static_cast<double>(now), 2400.0) / 2400.0;
    const double chargeBreath = 0.5 - 0.5 * std::cos(chargePhase * 2.0 * kPi);
    const bool minimal = m_deviceManager && m_deviceManager->minimalMode();

    const QColor chargingText = m_themeEngine ? m_themeEngine->chargingTextColor() : QColor(0xd8, 0xf2, 0xe0);
    const QColor chargingDot = m_themeEngine ? m_themeEngine->chargingColor() : QColor(0x62, 0xb8, 0x7e);
    const QColor chipBg = m_themeEngine ? m_themeEngine->chipBg() : QColor(255, 255, 255, 16);
    const QColor chipBorder = m_themeEngine ? m_themeEngine->chipBorder() : QColor(255, 255, 255, 24);

    // Left (or centered in Minimal) Ring + % column
    const double ringSz = st.ringSize.current;
    const QFont pctFont = makeUiFont(minimal ? 12 : 11, QFont::Medium);
    const QFontMetricsF pctFm(pctFont);
    const double colSpacing = minimal ? 4.0 : 3.0;
    const double colH = ringSz + colSpacing + pctFm.height();
    const double colTop = content.y() + (content.height() - colH) * 0.5;
    const double ringX = content.x() + m_singleRingX.current;

    paintDeviceRing(p, QRectF(ringX, colTop, ringSz, ringSz), dev, st, chargePhase, chargeBreath);

    QString pctText;
    if (dev.isWiredOnly) {
        pctText = dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB");
    } else {
        pctText = dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—");
    }
    const QColor pctCol = dev.isCharging
                              ? chargingText
                              : ((dev.isSleeping || dev.isDisconnected) ? m_fgSecondary.current : m_fgPrimary.current);
    p.setFont(pctFont);
    p.setPen(pctCol);
    p.drawText(QRectF(ringX - 10.0, colTop + ringSz + colSpacing, ringSz + 20.0, pctFm.height()),
               Qt::AlignHCenter | Qt::AlignVCenter,
               pctText);

    // Right detailed telemetry column (fades & glides out in Minimal mode)
    if (m_singleInfoOpacity.current > 0.01) {
        p.save();
        p.setOpacity(p.opacity() * m_singleInfoOpacity.current);

        const double infoX = content.x() + m_singleInfoX.current;
        const double infoW = 154.0;
        const QFont nameFont = makeUiFont(12, QFont::Medium);
        const QFont chipFont = makeUiFont(10, QFont::Medium);
        const QFont statusFont = makeUiFont(10, QFont::Normal);
        const QFontMetricsF nameFm(nameFont);
        const QFontMetricsF chipFm(chipFont);
        const QFontMetricsF statusFm(statusFont);

        const bool showChips = dev.isWiredOnly
                                   ? true
                                   : (!dev.pollingText.isEmpty() || !dev.dpiText.isEmpty());
        const double chipsH = showChips ? 19.0 : 0.0;
        const double totalInfoH = nameFm.height() + (showChips ? (5.0 + chipsH) : 0.0) + 5.0 + statusFm.height();
        double y = content.y() + (content.height() - totalInfoH) * 0.5;

        // Device name
        p.setFont(nameFont);
        p.setPen(m_fgPrimary.current);
        const QString elidedName = nameFm.elidedText(dev.name, Qt::ElideRight, infoW);
        p.drawText(QRectF(infoX, y, infoW, nameFm.height()), Qt::AlignLeft | Qt::AlignVCenter, elidedName);
        y += nameFm.height() + 5.0;

        // Telemetry chips (Hz / DPI or USB / hubHost)
        if (showChips) {
            double cx = infoX;
            p.setFont(chipFont);
            const bool isLiquid = !m_themeEngine || m_themeEngine->isLiquidGlass();
            const bool isLight = m_themeEngine && m_themeEngine->isLight();

            const bool showFirst = dev.isWiredOnly || !dev.pollingText.isEmpty();
            if (showFirst) {
                const QString t1 = dev.isWiredOnly ? QStringLiteral("USB") : dev.pollingText;
                const double w1 = chipFm.horizontalAdvance(t1) + (isLiquid ? 14.0 : 11.0);
                const QRectF chipRect(cx, y, w1, 19.0);
                if (isLiquid) {
                    LiquidGlassRenderer::paintLiquidPill(p, chipRect, isLight, m_cardHover.current * 0.4);
                } else {
                    p.setPen(QPen(chipBorder, 1.0));
                    p.setBrush(chipBg);
                    p.drawRoundedRect(chipRect.adjusted(0.5, 0.5, -0.5, -0.5), 5.0, 5.0);
                }
                p.setPen(m_fgMuted.current);
                p.drawText(chipRect, Qt::AlignCenter, t1);
                cx += w1 + 5.0;
            }

            const bool showSecond = dev.isWiredOnly ? !dev.hubHost.isEmpty() : !dev.dpiText.isEmpty();
            if (showSecond) {
                const QString raw2 = dev.isWiredOnly ? dev.hubHost : dev.dpiText;
                const double textW = std::min(chipFm.horizontalAdvance(raw2), 92.0);
                const double w2 = std::min(104.0, textW + (isLiquid ? 14.0 : 11.0));
                const QRectF chipRect(cx, y, w2, 19.0);
                if (isLiquid) {
                    LiquidGlassRenderer::paintLiquidPill(p, chipRect, isLight, m_cardHover.current * 0.4);
                } else {
                    p.setPen(QPen(chipBorder, 1.0));
                    p.setBrush(chipBg);
                    p.drawRoundedRect(chipRect.adjusted(0.5, 0.5, -0.5, -0.5), 5.0, 5.0);
                }
                p.setPen(m_fgMuted.current);
                const QString elided2 = chipFm.elidedText(raw2, Qt::ElideRight, w2 - 11.0);
                p.drawText(chipRect, Qt::AlignCenter, elided2);
            }
            y += chipsH + 5.0;
        }

        // Status row + pulsing charging dot
        double sx = infoX;
        if (dev.isCharging) {
            const double dotPhase = std::fmod(static_cast<double>(now), 2200.0) / 2200.0;
            const double dotAlpha = 0.42 + 0.58 * (0.5 - 0.5 * std::cos(dotPhase * 2.0 * kPi));
            p.save();
            p.setOpacity(p.opacity() * dotAlpha);
            p.setPen(Qt::NoPen);
            p.setBrush(chargingDot);
            const double dotY = y + (statusFm.height() - 6.0) * 0.5;
            p.drawEllipse(QRectF(sx, dotY, 6.0, 6.0));
            p.restore();
            sx += 12.0;
        }

        QString statusText;
        if (dev.isWiredOnly) {
            if (dev.isDisconnected) {
                statusText = QStringLiteral("Відключено");
            } else {
                statusText = dev.hasHubUrl ? QStringLiteral("Підключено · Клік — хаб") : QStringLiteral("Підключено");
            }
        } else if (dev.isCharging) {
            statusText = (dev.hasBattery && dev.batteryPercent >= 100)
                             ? QStringLiteral("Заряджено")
                             : QStringLiteral("Заряджається");
        } else if (dev.isDisconnected) {
            statusText = QStringLiteral("Відключено · ") + dev.activeTimeCompact;
        } else if (dev.isSleeping) {
            statusText = QStringLiteral("Спить · ") + dev.activeTimeCompact;
        } else {
            statusText = QStringLiteral("Активно: ") + dev.activeTimeCompact;
        }

        const double availW = std::max(10.0, infoW - (sx - infoX));
        p.setFont(statusFont);
        p.setPen(dev.isCharging ? chargingText : m_fgSecondary.current);
        p.drawText(QRectF(sx, y, availW, statusFm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   statusFm.elidedText(statusText, Qt::ElideRight, availW));

        p.restore();
    }
}

void WidgetCanvasWindow::paintMultiDevices(QPainter &p, const QRectF &content) {
    Q_UNUSED(content);
    const qint64 now = m_clock.elapsed();
    const double chargePhase = std::fmod(static_cast<double>(now), 2400.0) / 2400.0;
    const double chargeBreath = 0.5 - 0.5 * std::cos(chargePhase * 2.0 * kPi);
    const bool minimal = m_deviceManager && m_deviceManager->minimalMode();
    const QColor chargingText = m_themeEngine ? m_themeEngine->chargingTextColor() : QColor(0xd8, 0xf2, 0xe0);

    const QFont pctFont = makeUiFont(minimal ? 12 : 11, QFont::Medium);
    const QFont capFont = makeUiFont(10, QFont::Normal);
    const QFontMetricsF pctFm(pctFont);
    const QFontMetricsF capFm(capFont);

    const int count = m_devices.size();
    for (int i = 0; i < count && i < static_cast<int>(m_deviceAnims.size()); ++i) {
        const DeviceSnapshot &dev = m_devices[i];
        const DeviceAnimState &st = m_deviceAnims[i];
        const QRectF slot = multiSlotRect(i, count);

        // Hover pill behind clickable slot
        if (st.hoverLevel.current > 0.01 && dev.hasHubUrl) {
            const bool isLiquid = !m_themeEngine || m_themeEngine->isLiquidGlass();
            const bool isLight = m_themeEngine && m_themeEngine->isLight();
            if (isLiquid) {
                p.save();
                p.setOpacity(p.opacity() * st.hoverLevel.current);
                const QRectF pillRect = slot.adjusted(1.5, 1.5, -1.5, -1.5);
                QPainterPath slotPath;
                slotPath.addRoundedRect(pillRect, 13.0, 13.0);
                QLinearGradient sg(pillRect.topLeft(), pillRect.bottomLeft());
                sg.setColorAt(0.0, isLight ? QColor(255, 255, 255, 115) : QColor(255, 255, 255, 34));
                sg.setColorAt(1.0, isLight ? QColor(240, 245, 252, 55) : QColor(255, 255, 255, 10));
                p.fillPath(slotPath, sg);
                QLinearGradient rimG(pillRect.topLeft(), pillRect.bottomRight());
                rimG.setColorAt(0.0, isLight ? QColor(255, 255, 255, 200) : QColor(255, 255, 255, 110));
                rimG.setColorAt(0.5, QColor(255, 255, 255, 22));
                rimG.setColorAt(1.0, isLight ? QColor(255, 255, 255, 130) : QColor(255, 255, 255, 68));
                p.setPen(QPen(QBrush(rimG), 1.0));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(pillRect.adjusted(0.5, 0.5, -0.5, -0.5), 12.5, 12.5);
                p.restore();
            } else {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor::fromRgbF(1.0, 1.0, 1.0, 0.055 * st.hoverLevel.current));
                p.drawRoundedRect(slot, 10.0, 10.0);
            }
        }

        const double ringSz = st.ringSize.current;
        const double spacing = minimal ? 4.0 : 3.0;
        const double capH = capFm.height() * m_multiCaptionOpacity.current;
        const double totalH = ringSz + spacing + pctFm.height() + (capH > 0.5 ? (spacing + capH) : 0.0);
        double y = slot.y() + (slot.height() - totalH) * 0.5;

        const double ringX = slot.x() + (slot.width() - ringSz) * 0.5;
        paintDeviceRing(p, QRectF(ringX, y, ringSz, ringSz), dev, st, chargePhase, chargeBreath);
        y += ringSz + spacing;

        QString pctText;
        if (dev.isWiredOnly) {
            pctText = dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB");
        } else {
            pctText = dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—");
        }
        const QColor pctCol = dev.isCharging
                                  ? chargingText
                                  : ((dev.isSleeping || dev.isDisconnected) ? m_fgSecondary.current : m_fgPrimary.current);
        p.setFont(pctFont);
        p.setPen(pctCol);
        p.drawText(QRectF(slot.x(), y, slot.width(), pctFm.height()), Qt::AlignHCenter | Qt::AlignVCenter, pctText);
        y += pctFm.height() + spacing;

        if (m_multiCaptionOpacity.current > 0.01) {
            QString capText;
            if (dev.isWiredOnly) {
                capText = dev.isDisconnected ? QStringLiteral("Офлайн") : dev.name;
            } else if (dev.isCharging) {
                capText = QStringLiteral("Заряд");
            } else if (dev.isDisconnected) {
                capText = QStringLiteral("Офлайн");
            } else if (dev.isSleeping) {
                capText = QStringLiteral("Спить");
            } else if (!dev.pollingText.isEmpty()) {
                QString shortHz = dev.pollingText;
                shortHz.replace(QStringLiteral(" Hz"), QString());
                capText = shortHz + QStringLiteral(" · ") + dev.activeTimeCompact;
            } else {
                capText = dev.activeTimeCompact;
            }

            p.save();
            p.setOpacity(p.opacity() * m_multiCaptionOpacity.current);
            p.setFont(capFont);
            p.setPen(dev.isCharging ? chargingText : m_fgSecondary.current);
            p.drawText(QRectF(slot.x() + 1.0, y, slot.width() - 2.0, capFm.height()),
                       Qt::AlignHCenter | Qt::AlignVCenter,
                       capFm.elidedText(capText, Qt::ElideRight, slot.width() - 2.0));
            p.restore();
        }
    }
}

void WidgetCanvasWindow::paintDeviceRing(QPainter &p,
                                         const QRectF &ringBox,
                                         const DeviceSnapshot &dev,
                                         const DeviceAnimState &st,
                                         double chargePhase,
                                         double chargeBreath) {
    const double w = ringBox.width();
    const double h = ringBox.height();
    const double cx = ringBox.center().x();
    const double cy = ringBox.center().y();
    const double strokeW = std::max(3.5, w * 0.074);
    const double r = (std::min(w, h) - strokeW) * 0.5 - 1.5;
    const double cg = st.chargeGlow.current;
    const double hl = st.hoverLevel.current;
    const bool isLight = m_themeEngine && m_themeEngine->isLight();
    const QColor baseTint = isLight ? QColor(20, 26, 34) : QColor(255, 255, 255);

    p.save();
    p.setOpacity(p.opacity() * st.opacity.current);

    const QRectF arcRect(cx - r, cy - r, r * 2.0, r * 2.0);

    if (dev.isWiredOnly) {
        const double fillAlpha = dev.isDisconnected ? 0.02 : (0.04 + 0.055 * hl);
        QColor fillCol = baseTint;
        fillCol.setAlphaF(fillAlpha);
        p.setPen(Qt::NoPen);
        p.setBrush(fillCol);
        const double innerR = r - strokeW * 0.35;
        p.drawEllipse(QPointF(cx, cy), innerR, innerR);

        QColor strokeCol;
        if (dev.isDisconnected) {
            strokeCol = baseTint;
            strokeCol.setAlphaF(0.16);
        } else {
            strokeCol = m_themeEngine ? m_themeEngine->ringWiredColor() : QColor(0xd9, 0xdd, 0xe3);
            strokeCol.setAlphaF((isLight ? 0.48 : 0.36) + 0.28 * hl);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(strokeCol, strokeW * 0.88));
        p.drawEllipse(QPointF(cx, cy), r, r);
    } else {
        // Hover inner tint for clickable battery devices
        if (hl > 0.01) {
            QColor hoverCol = baseTint;
            hoverCol.setAlphaF(0.045 * hl);
            p.setPen(Qt::NoPen);
            p.setBrush(hoverCol);
            const double innerR = r - strokeW * 0.4;
            p.drawEllipse(QPointF(cx, cy), innerR, innerR);
        }

        // 1. Subtle breathing inner aura while charging
        if (cg > 0.01) {
            const double auraR = r + strokeW * 0.65;
            const double auraAlpha = (0.10 + 0.09 * chargeBreath) * cg;
            QRadialGradient auraGrad(QPointF(cx, cy), auraR);
            auraGrad.setColorAt(0.00, QColor::fromRgbF(108 / 255.0, 204 / 255.0, 140 / 255.0, auraAlpha));
            auraGrad.setColorAt(0.68, QColor::fromRgbF(98 / 255.0, 184 / 255.0, 126 / 255.0, auraAlpha * 0.34));
            auraGrad.setColorAt(1.00, QColor::fromRgbF(98 / 255.0, 184 / 255.0, 126 / 255.0, 0.0));
            p.setPen(Qt::NoPen);
            p.setBrush(auraGrad);
            p.drawEllipse(QPointF(cx, cy), auraR, auraR);
        }

        // 2. Neutral glass track (sage-tinted when charging)
        QColor trackCol;
        if (cg > 0.01) {
            const int tr = isLight ? static_cast<int>(std::lround(30 + 18 * cg)) : static_cast<int>(std::lround(255 - 139 * cg));
            const int tg = isLight ? static_cast<int>(std::lround(36 + 108 * cg)) : static_cast<int>(std::lround(255 - 49 * cg));
            const int tb = isLight ? static_cast<int>(std::lround(44 + 44 * cg)) : static_cast<int>(std::lround(255 - 108 * cg));
            const double ta = (isLight ? 0.14 : 0.10) + 0.08 * cg;
            trackCol = QColor(tr, tg, tb);
            trackCol.setAlphaF(ta);
        } else {
            trackCol = m_themeEngine ? m_themeEngine->ringTrackColor() : QColor(255, 255, 255, 26);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(trackCol, strokeW));
        p.drawEllipse(QPointF(cx, cy), r, r);

        // 3. Active arc starting at 12 o'clock clockwise
        if (st.percent.current > 0.5) {
            const double pctFrac = std::clamp(st.percent.current / 100.0, 0.0, 1.0);
            const double sweepRad = 2.0 * kPi * pctFrac;
            const double startRad = -kPi * 0.5;
            const double endRad = startRad + sweepRad;

            QPen arcPen(st.ringColor.current, strokeW, Qt::SolidLine, Qt::RoundCap);
            p.setPen(arcPen);
            p.drawArc(arcRect, 90 * 16, static_cast<int>(std::lround(-360.0 * pctFrac * 16.0)));

            // 4. Flowing charge sheen gliding clockwise along filled arc
            if (cg > 0.01 && sweepRad > 0.08) {
                const double waveSpan = std::min(std::max(sweepRad * 0.45, 0.48), 1.35);
                const double travel = sweepRad + waveSpan;
                const double waveCenter = startRad - waveSpan * 0.5 + chargePhase * travel;
                constexpr int kSteps = 10;
                const double segStep = waveSpan / kSteps;

                QPen sheenPen(Qt::white, strokeW * 0.90, Qt::SolidLine, Qt::FlatCap);
                for (int i = 0; i < kSteps; ++i) {
                    const double a0 = waveCenter - waveSpan * 0.5 + i * segStep;
                    const double a1 = a0 + segStep + 0.025;
                    const double ca0 = std::max(startRad, a0);
                    const double ca1 = std::min(endRad, a1);
                    if (ca1 <= ca0) {
                        continue;
                    }
                    const double mid = (ca0 + ca1) * 0.5;
                    const double norm = (mid - waveCenter) / (waveSpan * 0.5);
                    if (norm < -1.0 || norm > 1.0) {
                        continue;
                    }
                    const double intensity = std::pow(std::cos(norm * kPi * 0.5), 1.55);
                    const double sheenAlpha = intensity * 0.56 * cg;
                    if (sheenAlpha < 0.015) {
                        continue;
                    }
                    QColor sheenCol(206, 248, 220);
                    sheenCol.setAlphaF(sheenAlpha);
                    sheenPen.setColor(sheenCol);
                    p.setPen(sheenPen);
                    const double qtStartDeg = -ca0 * (180.0 / kPi);
                    const double qtSpanDeg = -(ca1 - ca0) * (180.0 / kPi);
                    p.drawArc(arcRect,
                              static_cast<int>(std::lround(qtStartDeg * 16.0)),
                              static_cast<int>(std::lround(qtSpanDeg * 16.0)));
                }

                // 5. Soft breathing halo at growing tip
                if (st.percent.current < 99.5) {
                    const double tipX = cx + std::cos(endRad) * r;
                    const double tipY = cy + std::sin(endRad) * r;
                    const double tipR = strokeW * (1.25 + 0.35 * chargeBreath);
                    const double tipAlpha = (0.34 + 0.24 * chargeBreath) * cg;
                    QRadialGradient tipGrad(QPointF(tipX, tipY), tipR);
                    tipGrad.setColorAt(0.00, QColor::fromRgbF(196 / 255.0, 245 / 255.0, 212 / 255.0, tipAlpha));
                    tipGrad.setColorAt(0.55, QColor::fromRgbF(116 / 255.0, 206 / 255.0, 147 / 255.0, tipAlpha * 0.40));
                    tipGrad.setColorAt(1.00, QColor::fromRgbF(116 / 255.0, 206 / 255.0, 147 / 255.0, 0.0));
                    p.setPen(Qt::NoPen);
                    p.setBrush(tipGrad);
                    p.drawEllipse(QPointF(tipX, tipY), tipR, tipR);
                }
            }
        }
    }

    // Center tinted device icon
    const int iconSz = std::max(10, static_cast<int>(std::lround(w * 0.39)));
    const QString tintHex = m_themeEngine ? m_themeEngine->iconTintHex() : QStringLiteral("ffffff");
    const QPixmap iconPm = getTintedIconPixmap(dev.icon, tintHex, iconSz);
    if (!iconPm.isNull()) {
        p.save();
        p.setOpacity(p.opacity() * 0.90);
        p.drawPixmap(QRectF(cx - iconSz * 0.5, cy - iconSz * 0.5, iconSz, iconSz), iconPm, iconPm.rect());
        p.restore();
    }

    // Charging lightning badge in bottom-right corner
    const double boltOpacity = cg * (0.88 + 0.12 * chargeBreath);
    if (boltOpacity > 0.01) {
        const int boltSz = std::max(8, static_cast<int>(std::lround(w * 0.28)));
        const QPixmap boltPm = getBoltPixmap(boltSz);
        if (!boltPm.isNull()) {
            const double boltScale = st.boltScale.current * (1.0 + 0.06 * chargeBreath * cg);
            const QRectF boltRect(ringBox.right() - boltSz - 1.0, ringBox.bottom() - boltSz - 1.0, boltSz, boltSz);
            p.save();
            p.setOpacity(p.opacity() * boltOpacity);
            const QPointF bc = boltRect.center();
            p.translate(bc);
            p.scale(boltScale, boltScale);
            p.translate(-bc);
            p.drawPixmap(boltRect, boltPm, boltPm.rect());
            p.restore();
        }
    }

    p.restore();
}

void WidgetCanvasWindow::updateHoverTarget(const QPointF &pos) {
    m_lastHoverPos = pos;
    const bool insideCard = cardRectF().contains(pos);
    const qint64 now = m_clock.elapsed();

    if (insideCard != m_isHovered) {
        m_isHovered = insideCard;
        m_cardHover.animateTo(insideCard ? 1.0 : 0.0, now, 180);
        ensureAnimating();
    }

    if (insideCard && (!m_themeEngine || m_themeEngine->isLiquidGlass())) {
        const QRectF card = cardRectF();
        const double tx = std::clamp((pos.x() - card.center().x()) / std::max(1.0, card.width() * 0.5), -1.0, 1.0);
        const double ty = std::clamp((pos.y() - card.center().y()) / std::max(1.0, card.height() * 0.5), -1.0, 1.0);
        m_tiltX.animateTo(tx, now, 95);
        m_tiltY.animateTo(ty, now, 95);
        ensureAnimating();
    } else if (!insideCard) {
        m_tiltX.animateTo(0.0, now, 220);
        m_tiltY.animateTo(0.0, now, 220);
        ensureAnimating();
    }

    const int newIdx = insideCard ? hitTestDevice(pos) : -1;
    if (newIdx != m_hoveredIndex) {
        m_hoveredIndex = newIdx;
        for (int i = 0; i < m_devices.size() && i < static_cast<int>(m_deviceAnims.size()); ++i) {
            const double target = (i == m_hoveredIndex && m_devices[i].hasHubUrl) ? 1.0 : 0.0;
            m_deviceAnims[i].hoverLevel.animateTo(target, now, 160);
        }
        ensureAnimating();

        m_hoverTimer.stop();
        emit hoverTooltipHideRequested();
        if (m_hoveredIndex >= 0 && !m_dragging) {
            m_hoverTimer.start();
        }
    }

    const bool clickable = (m_hoveredIndex >= 0 && m_hoveredIndex < m_devices.size() && m_devices[m_hoveredIndex].hasHubUrl);
    setCursor(clickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void WidgetCanvasWindow::cancelPointerState() {
    const qint64 now = m_clock.elapsed();
    m_hoverTimer.stop();
    const bool wasDragging = m_dragging;
    m_dragging = false;
    m_pointerDown = false;
    m_pressedIndex = -1;
    m_pressScale.animateTo(1.0, now, 130);
    ensureAnimating();
    if (wasDragging) {
        emit dragEnded();
    }
}

void WidgetCanvasWindow::mousePressEvent(QMouseEvent *event) {
    m_hoverTimer.stop();
    emit hoverTooltipHideRequested();

    const QPointF pos = event->position();
    if (!cardRectF().contains(pos)) {
        return;
    }

    const int idx = hitTestDevice(pos);
    if (event->button() == Qt::RightButton) {
        const QString devId = (idx >= 0 && idx < m_devices.size()) ? m_devices[idx].deviceId : QString();
        emit contextMenuRequested(devId, pos.x(), pos.y());
        return;
    }

    if (event->button() == Qt::LeftButton) {
        const qint64 now = m_clock.elapsed();
        m_pressPos = pos;
        m_pointerDown = true;
        m_dragging = false;
        m_pressedIndex = idx;
        m_pressScale.animateTo(0.985, now, 130);

        if (idx < 0) {
            // Empty background drag starts immediately — skip ripple & freeze tilt so LUT stays hot
            m_dragging = true;
            m_rippleActive = false;
            m_tiltX.snap(m_tiltX.current);
            m_tiltY.snap(m_tiltY.current);
            emit dragStarted(pos.x(), pos.y());
        } else if (!m_themeEngine || m_themeEngine->isLiquidGlass()) {
            const QRectF card = cardRectF();
            m_rippleOriginNorm = QPointF(
                std::clamp((pos.x() - card.x()) / std::max(1.0, card.width()), 0.0, 1.0),
                std::clamp((pos.y() - card.y()) / std::max(1.0, card.height()), 0.0, 1.0));
            m_rippleStartMs = now;
            m_rippleActive = true;
        }
        ensureAnimating();
    }
}

void WidgetCanvasWindow::mouseMoveEvent(QMouseEvent *event) {
    const QPointF pos = event->position();
    if (!m_pointerDown) {
        updateHoverTarget(pos);
        return;
    }

    const double dx = pos.x() - m_pressPos.x();
    const double dy = pos.y() - m_pressPos.y();
    if (!m_dragging) {
        if (dx * dx + dy * dy >= 25.0) {
            m_dragging = true;
            m_rippleActive = false;
            m_tiltX.snap(m_tiltX.current);
            m_tiltY.snap(m_tiltY.current);
            m_cachedGlassKey.valid = false;
            m_hoverTimer.stop();
            emit hoverTooltipHideRequested();
            emit dragStarted(m_pressPos.x(), m_pressPos.y());
            emit dragMoved(dx, dy);
        }
    } else {
        emit dragMoved(dx, dy);
    }
}

void WidgetCanvasWindow::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) {
        return;
    }
    const bool wasDragging = m_dragging;
    const bool wasDown = m_pointerDown;
    const int idx = m_pressedIndex;

    m_dragging = false;
    m_pointerDown = false;
    m_pressedIndex = -1;
    m_pressScale.animateTo(1.0, m_clock.elapsed(), 130);
    ensureAnimating();

    if (wasDragging) {
        emit dragEnded();
    } else if (wasDown && idx >= 0 && idx < m_devices.size() && m_devices[idx].hasHubUrl) {
        emit deviceHubRequested(m_devices[idx].deviceId);
    }
}

bool WidgetCanvasWindow::event(QEvent *ev) {
    if (ev->type() == QEvent::UpdateRequest && m_compositorSyncPending) {
        m_compositorSyncPending = false;
        emit compositorFramePresented();
        if (!m_hasDirtyPaint) {
            return true;
        }
    }
    if (ev->type() == QEvent::Leave) {
        m_hoverTimer.stop();
        emit hoverTooltipHideRequested();
        const qint64 now = m_clock.elapsed();
        if (m_isHovered) {
            m_isHovered = false;
            m_cardHover.animateTo(0.0, now, 180);
            m_tiltX.animateTo(0.0, now, 240);
            m_tiltY.animateTo(0.0, now, 240);
            ensureAnimating();
        }
        if (m_hoveredIndex >= 0) {
            m_hoveredIndex = -1;
            for (auto &st : m_deviceAnims) {
                st.hoverLevel.animateTo(0.0, now, 160);
            }
            ensureAnimating();
        }
        setCursor(Qt::ArrowCursor);
    } else if (ev->type() == QEvent::FocusOut && m_pointerDown) {
        cancelPointerState();
    }
    return QRasterWindow::event(ev);
}

} // namespace bw
