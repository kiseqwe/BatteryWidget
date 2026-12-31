#include "ui/AddDeviceDialog.h"

#include "core/AutostartManager.h"
#include "core/LiquidGlassRenderer.h"
#include "core/ProfileRegistry.h"
#include "core/WebHubLauncher.h"
#include "providers/UsbWiredProvider.h"

#include <QColorDialog>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLinearGradient>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QStyle>
#include <QSvgRenderer>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace bw {

namespace {

QPixmap renderTintedSvg(const QString &iconName, const QColor &tint, int px) {
    QFile f(QStringLiteral(":/icons/%1.svg").arg(iconName));
    if (!f.open(QIODevice::ReadOnly)) {
        f.setFileName(QStringLiteral(":/icons/generic.svg"));
        if (!f.open(QIODevice::ReadOnly)) {
            return {};
        }
    }
    QString svg = QString::fromUtf8(f.readAll());
    svg.replace(QRegularExpression(QStringLiteral("#ffffff"), QRegularExpression::CaseInsensitiveOption),
                tint.name(QColor::HexRgb));
    if (tint.lightnessF() < 0.45f) {
        svg.replace(QRegularExpression(QStringLiteral("#5b6677"), QRegularExpression::CaseInsensitiveOption),
                    QStringLiteral("#e2e7ee"));
    }
    QImage img(px * 2, px * 2, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QSvgRenderer renderer(svg.toUtf8());
    if (renderer.isValid()) {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        renderer.render(&p, QRectF(0, 0, img.width(), img.height()));
    }
    img.setDevicePixelRatio(2.0);
    return QPixmap::fromImage(img);
}

QIcon iconForType(IconType type, bool darkInk = false) {
    if (!darkInk) {
        return QIcon(QStringLiteral(":/icons/%1.svg").arg(iconTypeToString(type)));
    }
    return QIcon(renderTintedSvg(iconTypeToString(type), QColor(0x1d, 0x23, 0x2b), 18));
}

QLabel *createDeviceIconBadge(IconType type, bool darkInk, QWidget *parent) {
    auto *badge = new QLabel(parent);
    badge->setObjectName(QStringLiteral("iconBadge"));
    badge->setFixedSize(36, 36);
    badge->setAlignment(Qt::AlignCenter);
    badge->setPixmap(renderTintedSvg(iconTypeToString(type),
                                     darkInk ? QColor(0x1d, 0x23, 0x2b) : QColor(0xff, 0xff, 0xff),
                                     18));
    return badge;
}

QIcon makeGradientDotIcon(const QColor &c1, const QColor &c2) {
    QImage img(28, 28, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    QLinearGradient g(2, 2, 26, 26);
    g.setColorAt(0.0, c1);
    g.setColorAt(1.0, c2);
    p.setBrush(g);
    p.setPen(QPen(QColor(255, 255, 255, 70), 1.5));
    p.drawEllipse(QRectF(2.5, 2.5, 23.0, 23.0));
    p.end();
    img.setDevicePixelRatio(2.0);
    return QIcon(QPixmap::fromImage(img));
}

QIcon makeSolidDotIcon(const QColor &c) {
    return makeGradientDotIcon(c, c);
}

class AppearancePreviewWidget : public QWidget {
public:
    explicit AppearancePreviewWidget(DeviceManager *deviceManager,
                                     ThemeEngine *engine,
                                     QWidget *parent = nullptr)
        : QWidget(parent), m_deviceManager(deviceManager), m_engine(engine) {
        setFixedHeight(124);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        m_clock.start();
        m_animTimer.setInterval(16);
        connect(&m_animTimer, &QTimer::timeout, this, [this]() {
            bool keep = false;
            if (m_rippleActive) {
                if (m_clock.elapsed() - m_rippleStartMs >= 420) {
                    m_rippleActive = false;
                } else {
                    keep = true;
                }
            }
            if (!keep) {
                m_animTimer.stop();
            }
            update();
        });

        auto onStateChanged = [this]() {
            syncPreviewHeight();
            update();
        };
        if (m_deviceManager) {
            connect(m_deviceManager, &DeviceManager::appearanceChanged, this, onStateChanged);
            connect(m_deviceManager, &DeviceManager::minimalModeChanged, this, onStateChanged);
            connect(m_deviceManager, &DeviceManager::lockPositionChanged, this, [this]() { update(); });
            connect(m_deviceManager, &QAbstractItemModel::dataChanged, this, [this]() { update(); });
            connect(m_deviceManager, &QAbstractItemModel::rowsInserted, this, onStateChanged);
            connect(m_deviceManager, &QAbstractItemModel::rowsRemoved, this, onStateChanged);
            connect(m_deviceManager, &QAbstractItemModel::modelReset, this, onStateChanged);
        }
        if (m_engine) {
            connect(m_engine, &ThemeEngine::themeChanged, this, onStateChanged);
        }
        syncPreviewHeight();
    }

protected:
    void mouseMoveEvent(QMouseEvent *event) override {
        const QRectF cardRect = previewCardRect();
        m_hovered = cardRect.contains(event->position());
        if (m_hovered && cardRect.width() > 1.0 && cardRect.height() > 1.0) {
            m_tiltNorm = QPointF(
                std::clamp((event->position().x() - cardRect.center().x()) / (cardRect.width() * 0.5), -1.0, 1.0),
                std::clamp((event->position().y() - cardRect.center().y()) / (cardRect.height() * 0.5), -1.0, 1.0));
        } else {
            m_tiltNorm = QPointF(0.0, 0.0);
        }
        update();
    }

    void leaveEvent(QEvent *) override {
        m_hovered = false;
        m_tiltNorm = QPointF(0.0, 0.0);
        update();
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && m_engine && m_engine->isLiquidGlass()) {
            const QRectF cardRect = previewCardRect();
            if (cardRect.contains(event->position()) && cardRect.width() > 1.0 && cardRect.height() > 1.0) {
                m_rippleOriginNorm = QPointF(
                    std::clamp((event->position().x() - cardRect.x()) / cardRect.width(), 0.0, 1.0),
                    std::clamp((event->position().y() - cardRect.y()) / cardRect.height(), 0.0, 1.0));
                m_rippleStartMs = m_clock.elapsed();
                m_rippleActive = true;
                if (!m_animTimer.isActive()) {
                    m_animTimer.start();
                }
                update();
            }
        }
        QWidget::mousePressEvent(event);
    }

    void paintEvent(QPaintEvent *) override {
        if (!m_engine) {
            return;
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QRectF outerRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath outerClip;
        outerClip.addRoundedRect(outerRect, 12, 12);
        p.save();
        p.setClipPath(outerClip);

        // Diagonal luminous showcase backdrop (rebuilt only when size/theme/accent changes)
        const QString bgKey = QStringLiteral("%1x%2|%3|%4|%5")
                                  .arg(width()).arg(height())
                                  .arg(m_engine->isLight() ? 1 : 0)
                                  .arg(m_engine->borderColor1().rgba())
                                  .arg(m_engine->borderColor2().rgba());
        if (bgKey != m_backdropKey || m_backdrop.isNull()) {
            m_backdrop = LiquidGlassRenderer::createPreviewBackdrop(
                size(), m_engine->isLight(), m_engine->borderColor1(), m_engine->borderColor2());
            m_backdropKey = bgKey;
        }
        p.drawImage(rect(), m_backdrop);

        const QList<PreviewDevice> devices = collectDevices();
        const PreviewMetrics metrics = computeMetrics(devices);
        const QRectF cardRect = metrics.cardRect;
        const double renderScale = metrics.renderScale;
        const bool isLiquid = m_engine->isLiquidGlass();
        const bool isLight = m_engine->isLight();
        const double baseRadius = isLiquid ? LiquidGlassRenderer::kLiquidRadius : LiquidGlassRenderer::kClassicRadius;
        const double scaledRadius = std::min({baseRadius * renderScale, cardRect.width() * 0.5, cardRect.height() * 0.5});

        if (isLiquid) {
            LiquidGlassParams gp;
            gp.dpr = std::max(1.0, devicePixelRatioF());
            gp.pixelSize = QSize(std::max(2, static_cast<int>(std::lround(cardRect.width() * gp.dpr))),
                                 std::max(2, static_cast<int>(std::lround(cardRect.height() * gp.dpr))));
            gp.cornerRadius = scaledRadius;
            gp.refraction = m_engine->refraction();
            gp.glassOpacity = m_engine->glassOpacity();
            gp.isLight = isLight;
            gp.surfaceColor = m_engine->surfaceColor();
            gp.borderColor1 = m_engine->borderColor1();
            gp.borderColor2 = m_engine->borderColor2();
            gp.neutralBorderColor = m_engine->neutralBorderColor();
            gp.borderWidth = m_engine->borderWidth() * std::clamp(renderScale, 0.85, 1.35);
            gp.borderOpacity = m_engine->borderGradientEnabled() ? m_engine->borderOpacity() : 0.0;
            gp.ambientOpacity = m_engine->borderGradientEnabled() ? m_engine->ambientTintOpacity() : 0.0;
            gp.hoverLevel = m_hovered ? 1.0 : 0.0;
            gp.tiltNorm = m_tiltNorm;
            if (m_rippleActive) {
                const double rawT = std::clamp(static_cast<double>(m_clock.elapsed() - m_rippleStartMs) / 420.0, 0.0, 1.0);
                const double u = 1.0 - rawT;
                gp.hasRipple = true;
                gp.rippleOriginNorm = m_rippleOriginNorm;
                gp.rippleProgress = 1.0 - u * u * u;
            }
            gp.backdrop = &m_backdrop;
            gp.screenCardRect = cardRect;
            gp.screenSize = QSizeF(width(), height());
            gp.fillMode = 0;

            const QImage refracted = (gp.refraction > 0.005)
                                         ? LiquidGlassRenderer::renderRefractedBody(gp)
                                         : QImage();
            LiquidGlassRenderer::paintGlassSurface(p, cardRect, gp, refracted.isNull() ? nullptr : &refracted);
        } else {
            QPainterPath cardPath;
            cardPath.addRoundedRect(cardRect, scaledRadius, scaledRadius);

            QColor surf = m_engine->surfaceColor();
            surf.setAlphaF(static_cast<float>(m_engine->glassOpacity()));
            p.fillPath(cardPath, surf);

            if (m_engine->borderGradientEnabled() && m_engine->ambientTintOpacity() > 0.002) {
                QLinearGradient wash(cardRect.topLeft(), cardRect.topRight());
                QColor w1 = m_engine->borderColor1();
                w1.setAlphaF(static_cast<float>(m_engine->ambientTintOpacity()));
                QColor w2 = m_engine->borderColor2();
                w2.setAlphaF(static_cast<float>(m_engine->ambientTintOpacity()));
                wash.setColorAt(0.0, w1);
                wash.setColorAt(1.0, w2);
                p.fillPath(cardPath, wash);
            }

            p.setPen(QPen(m_engine->neutralBorderColor(), 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawPath(cardPath);

            if (m_engine->borderGradientEnabled()) {
                QLinearGradient bGrad(cardRect.topLeft(), cardRect.bottomRight());
                QColor c1 = m_engine->borderColor1();
                c1.setAlphaF(static_cast<float>(m_engine->borderOpacity()));
                QColor c2 = m_engine->borderColor2();
                c2.setAlphaF(static_cast<float>(m_engine->borderOpacity()));
                bGrad.setColorAt(0.0, c1);
                bGrad.setColorAt(1.0, c2);
                const double bw = m_engine->borderWidth();
                QPen bPen(QBrush(bGrad), bw);
                bPen.setJoinStyle(Qt::RoundJoin);
                p.setPen(bPen);
                const double inset = bw * 0.5;
                p.drawRoundedRect(cardRect.adjusted(inset, inset, -inset, -inset),
                                  std::max(0.0, scaledRadius - inset),
                                  std::max(0.0, scaledRadius - inset));
            }
        }

        // Paint widget content in base logical coordinates scaled cleanly into cardRect
        const double pad = 2.0 * renderScale;
        const QRectF contentRect = cardRect.adjusted(pad, pad, -pad, -pad);
        QPainterPath contentClip;
        contentClip.addRoundedRect(contentRect, std::max(0.0, scaledRadius - pad), std::max(0.0, scaledRadius - pad));
        p.save();
        p.setClipPath(contentClip);
        p.translate(contentRect.topLeft());
        p.scale(renderScale, renderScale);

        const QRectF baseContent(0.0, 0.0, contentRect.width() / renderScale, contentRect.height() / renderScale);
        const bool minimal = isMinimalMode();
        const QString layout = currentLayoutMode();

        if (devices.size() == 1) {
            paintSinglePreview(p, baseContent, devices[0], minimal);
        } else if (!minimal && layout == QLatin1String("vertical")) {
            paintVerticalDetailedPreview(p, baseContent, devices);
        } else {
            paintMultiPreview(p, baseContent, devices, layout, minimal);
        }
        p.restore();

        // Subtle padlock badge on hover when widget position is locked
        if (m_hovered && m_deviceManager && m_deviceManager->lockPosition()) {
            const double sz = 20.0 * renderScale;
            const QRectF pill(cardRect.right() - sz - 7.0 * renderScale,
                              cardRect.top() + 7.0 * renderScale, sz, sz);
            p.save();
            p.setOpacity(0.88);
            p.setBrush(isLight ? QColor(255, 255, 255, 215) : QColor(12, 18, 28, 210));
            QColor rim = m_engine->borderGradientEnabled()
                             ? m_engine->borderColor1()
                             : (isLight ? QColor(20, 30, 45, 95) : QColor(255, 255, 255, 115));
            rim.setAlpha(155);
            p.setPen(QPen(rim, std::max(1.0, 1.1 * renderScale)));
            p.drawEllipse(pill);

            const QPointF c = pill.center();
            const double u = renderScale;
            const QColor iconCol = isLight ? QColor(28, 36, 48, 235) : QColor(240, 246, 252, 235);
            p.setPen(QPen(iconCol, std::max(1.0, 1.3 * u), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            QPainterPath shackle;
            shackle.moveTo(c.x() - 2.6 * u, c.y() - 0.5 * u);
            shackle.lineTo(c.x() - 2.6 * u, c.y() - 2.3 * u);
            shackle.arcTo(QRectF(c.x() - 2.6 * u, c.y() - 4.8 * u, 5.2 * u, 5.0 * u), 180.0, -180.0);
            shackle.lineTo(c.x() + 2.6 * u, c.y() - 0.5 * u);
            p.drawPath(shackle);
            p.setBrush(iconCol);
            p.setPen(Qt::NoPen);
            p.drawRoundedRect(QRectF(c.x() - 4.0 * u, c.y() - 0.6 * u, 8.0 * u, 5.4 * u), 1.5 * u, 1.5 * u);
            p.restore();
        }

        p.restore();

        p.setPen(QPen(isLight ? QColor(0xc8, 0xd0, 0xda) : QColor(0x2f, 0x34, 0x3a), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(outerRect, 12, 12);
    }

private:
    struct PreviewDevice {
        QString name;
        QString icon = QStringLiteral("generic");
        int batteryPercent = -1;
        bool hasBattery = false;
        bool isCharging = false;
        bool isSleeping = false;
        bool isDisconnected = false;
        bool isWiredOnly = false;
        QString hubHost;
        QString pollingText;
        QString dpiText;
        QString activeTimeCompact;
    };

    struct PreviewMetrics {
        QRectF cardRect;
        double renderScale = 1.0;
    };

    QString currentLayoutMode() const {
        if (!m_deviceManager) {
            return QStringLiteral("horizontal");
        }
        const QString m = m_deviceManager->appearance().layoutMode;
        if (m == QLatin1String("vertical") || m == QLatin1String("grid")) {
            return m;
        }
        return QStringLiteral("horizontal");
    }

    double currentUiScale() const {
        if (!m_deviceManager) {
            return 1.0;
        }
        return std::clamp(m_deviceManager->appearance().widgetScale, 0.80, 1.40);
    }

    bool isMinimalMode() const {
        return m_deviceManager && m_deviceManager->minimalMode();
    }

    QList<PreviewDevice> collectDevices() const {
        QList<PreviewDevice> list;
        if (m_deviceManager && m_deviceManager->rowCount() > 0) {
            const int count = m_deviceManager->rowCount();
            list.reserve(count);
            for (int i = 0; i < count; ++i) {
                const QModelIndex idx = m_deviceManager->index(i, 0);
                PreviewDevice d;
                d.name = m_deviceManager->data(idx, DeviceManager::NameRole).toString();
                d.icon = m_deviceManager->data(idx, DeviceManager::IconRole).toString();
                d.batteryPercent = m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt();
                d.hasBattery = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
                d.isCharging = m_deviceManager->data(idx, DeviceManager::IsChargingRole).toBool();
                d.isSleeping = m_deviceManager->data(idx, DeviceManager::IsSleepingRole).toBool();
                d.isDisconnected = m_deviceManager->data(idx, DeviceManager::IsDisconnectedRole).toBool();
                d.isWiredOnly = m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool();
                d.hubHost = m_deviceManager->data(idx, DeviceManager::HubHostRole).toString();
                d.pollingText = m_deviceManager->data(idx, DeviceManager::PollingTextRole).toString();
                d.dpiText = m_deviceManager->data(idx, DeviceManager::DpiTextRole).toString();
                d.activeTimeCompact = m_deviceManager->data(idx, DeviceManager::ActiveTimeCompactRole).toString();
                list.append(std::move(d));
            }
            return list;
        }

        // Fallback sample devices when user hasn't added any yet
        PreviewDevice d1;
        d1.name = QStringLiteral("Mouse");
        d1.icon = QStringLiteral("mouse");
        d1.batteryPercent = 95;
        d1.hasBattery = true;
        d1.isCharging = true;
        d1.pollingText = QStringLiteral("1000 Hz");
        d1.activeTimeCompact = QStringLiteral("2г 10хв");

        PreviewDevice d2;
        d2.name = QStringLiteral("Keyboard");
        d2.icon = QStringLiteral("keyboard");
        d2.isWiredOnly = true;

        PreviewDevice d3;
        d3.name = QStringLiteral("Webcam");
        d3.icon = QStringLiteral("webcam");
        d3.isWiredOnly = true;

        return {d1, d2, d3};
    }

    QSizeF baseCardSize(const QList<PreviewDevice> &devices) const {
        const int count = devices.size();
        const bool minimal = isMinimalMode();
        if (count <= 1) {
            return QSizeF(minimal ? 86.0 : 246.0, 92.0);
        }
        const QString layout = currentLayoutMode();
        if (layout == QLatin1String("vertical")) {
            return QSizeF(minimal ? 90.0 : 272.0,
                          minimal ? (count * 80.0 + 18.0) : (count * 60.0 + 18.0));
        }
        if (layout == QLatin1String("grid")) {
            const int rows = (count + 1) / 2;
            const double w = minimal ? 168.0 : 176.0;
            const double h = minimal ? (rows * 76.0 + std::max(0, rows - 1) * 6.0 + 20.0)
                                     : (rows * 88.0 + std::max(0, rows - 1) * 6.0 + 20.0);
            return QSizeF(w, h);
        }
        const double w = minimal ? std::max(164.0, count * 74.0 + 18.0)
                                 : std::max(170.0, count * 76.0 + 18.0);
        return QSizeF(w, minimal ? 94.0 : 104.0);
    }

    void syncPreviewHeight() {
        const QList<PreviewDevice> devices = collectDevices();
        const QSizeF base = baseCardSize(devices);
        const double desired = base.height() * currentUiScale() + 30.0;
        const int targetH = std::clamp(static_cast<int>(std::lround(desired)), 120, 240);
        if (minimumHeight() != targetH || maximumHeight() != targetH) {
            setFixedHeight(targetH);
        }
    }

    PreviewMetrics computeMetrics(const QList<PreviewDevice> &devices) const {
        const QSizeF base = baseCardSize(devices);
        const double uiScale = currentUiScale();
        const double availW = std::max(60.0, static_cast<double>(width()) - 32.0);
        const double availH = std::max(60.0, static_cast<double>(height()) - 24.0);
        const double fitW = availW / std::max(1.0, base.width());
        const double fitH = availH / std::max(1.0, base.height());
        const double renderScale = std::max(0.35, std::min({uiScale, fitW, fitH}));
        const double cardW = base.width() * renderScale;
        const double cardH = base.height() * renderScale;
        const QRectF cardRect((width() - cardW) * 0.5, (height() - cardH) * 0.5, cardW, cardH);
        return {cardRect, renderScale};
    }

    QRectF previewCardRect() const {
        return computeMetrics(collectDevices()).cardRect;
    }

    QColor ringColorFor(const PreviewDevice &dev) const {
        if (!dev.hasBattery) {
            return m_engine->ringTrackColor();
        }
        if (dev.isCharging) {
            return m_engine->chargingColor();
        }
        if (dev.batteryPercent > 30) {
            return m_engine->ringDefaultColor();
        }
        const bool light = m_engine->isLight();
        if (dev.batteryPercent > 15) {
            return light ? QColor(0xb4, 0x7a, 0x16) : QColor(0xc9, 0x9f, 0x45);
        }
        return light ? QColor(0xb8, 0x3b, 0x35) : QColor(0xcc, 0x5a, 0x54);
    }

    void paintPreviewRing(QPainter &p, const QRectF &ringBox, const PreviewDevice &dev) const {
        const double w = ringBox.width();
        const double h = ringBox.height();
        const double cx = ringBox.center().x();
        const double cy = ringBox.center().y();
        const double strokeW = std::max(3.5, w * 0.074);
        const double r = (std::min(w, h) - strokeW) * 0.5 - 1.5;
        const bool isLight = m_engine->isLight();
        const QColor baseTint = isLight ? QColor(20, 26, 34) : QColor(255, 255, 255);
        const double dimOpacity = dev.isDisconnected ? 0.45 : (dev.isSleeping ? 0.60 : 1.0);

        p.save();
        p.setOpacity(p.opacity() * dimOpacity);
        const QRectF arcRect(cx - r, cy - r, r * 2.0, r * 2.0);

        if (dev.isWiredOnly) {
            QColor fillCol = baseTint;
            fillCol.setAlphaF(dev.isDisconnected ? 0.02f : 0.04f);
            p.setPen(Qt::NoPen);
            p.setBrush(fillCol);
            const double innerR = r - strokeW * 0.35;
            p.drawEllipse(QPointF(cx, cy), innerR, innerR);

            QColor strokeCol = dev.isDisconnected ? baseTint : m_engine->ringWiredColor();
            strokeCol.setAlphaF(dev.isDisconnected ? 0.16f : (isLight ? 0.48f : 0.36f));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(strokeCol, strokeW * 0.88));
            p.drawEllipse(QPointF(cx, cy), r, r);
        } else {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(m_engine->ringTrackColor(), strokeW));
            p.drawEllipse(QPointF(cx, cy), r, r);

            if (dev.hasBattery && dev.batteryPercent > 0) {
                const double pctFrac = std::clamp(dev.batteryPercent / 100.0, 0.0, 1.0);
                QPen arcPen(ringColorFor(dev), strokeW, Qt::SolidLine, Qt::RoundCap);
                p.setPen(arcPen);
                p.drawArc(arcRect, 90 * 16, static_cast<int>(std::lround(-360.0 * pctFrac * 16.0)));
            }
        }

        const int iconSz = std::max(10, static_cast<int>(std::lround(w * 0.39)));
        const QColor iconTint(QStringLiteral("#") + m_engine->iconTintHex());
        const QPixmap pm = renderTintedSvg(dev.icon, iconTint, iconSz);
        if (!pm.isNull()) {
            p.save();
            p.setOpacity(p.opacity() * 0.90);
            p.drawPixmap(QRectF(cx - iconSz * 0.5, cy - iconSz * 0.5, iconSz, iconSz), pm, pm.rect());
            p.restore();
        }

        if (dev.isCharging) {
            const int boltSz = std::max(8, static_cast<int>(std::lround(w * 0.28)));
            QSvgRenderer boltRend(QStringLiteral(":/icons/bolt.svg"));
            if (boltRend.isValid()) {
                const QRectF boltRect(ringBox.right() - boltSz - 1.0, ringBox.bottom() - boltSz - 1.0, boltSz, boltSz);
                boltRend.render(&p, boltRect);
            }
        }
        p.restore();
    }

    QFont makePreviewFont(int px, QFont::Weight weight) const {
        QFont f = font();
        f.setPixelSize(px);
        f.setWeight(weight);
        return f;
    }

    void paintSinglePreview(QPainter &p, const QRectF &content, const PreviewDevice &dev, bool minimal) const {
        const QFont pctFont = makePreviewFont(minimal ? 12 : 11, QFont::Medium);
        const QFontMetricsF pctFm(pctFont);
        const double ringSz = 50.0;
        const double ringX = minimal ? std::round((content.width() - ringSz) * 0.5) : 12.0;
        const double totalRingH = ringSz + 4.0 + pctFm.height();
        const double ringY = content.y() + (content.height() - totalRingH) * 0.5;

        paintPreviewRing(p, QRectF(ringX, ringY, ringSz, ringSz), dev);

        QString pctText;
        if (dev.isWiredOnly) {
            pctText = dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB");
        } else {
            pctText = dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—");
        }
        p.setFont(pctFont);
        p.setPen(dev.isCharging ? m_engine->chargingTextColor()
                                : ((dev.isSleeping || dev.isDisconnected) ? m_engine->fgSecondary() : m_engine->fgPrimary()));
        p.drawText(QRectF(ringX - 6.0, ringY + ringSz + 4.0, ringSz + 12.0, pctFm.height()),
                   Qt::AlignHCenter | Qt::AlignVCenter, pctText);

        if (!minimal) {
            const double infoX = 76.0;
            const double infoW = std::max(40.0, content.width() - infoX - 10.0);
            const QFont nameFont = makePreviewFont(13, QFont::Medium);
            const QFont statusFont = makePreviewFont(11, QFont::Normal);
            const QFontMetricsF nameFm(nameFont);
            const QFontMetricsF statusFm(statusFont);

            const double totalH = nameFm.height() + 5.0 + statusFm.height();
            double y = content.y() + (content.height() - totalH) * 0.5;

            p.setFont(nameFont);
            p.setPen(m_engine->fgPrimary());
            p.drawText(QRectF(infoX, y, infoW, nameFm.height()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       nameFm.elidedText(dev.name, Qt::ElideRight, infoW));
            y += nameFm.height() + 5.0;

            QString statusText;
            if (dev.isWiredOnly) {
                statusText = dev.isDisconnected ? QStringLiteral("Відключено") : QStringLiteral("Підключено");
            } else if (dev.isCharging) {
                statusText = (dev.hasBattery && dev.batteryPercent >= 100) ? QStringLiteral("Заряджено") : QStringLiteral("Заряджається");
            } else if (dev.isDisconnected) {
                statusText = QStringLiteral("Відключено");
            } else if (dev.isSleeping) {
                statusText = QStringLiteral("Спить");
            } else {
                statusText = dev.activeTimeCompact.isEmpty() ? QStringLiteral("Активно") : (QStringLiteral("Активно: ") + dev.activeTimeCompact);
            }
            p.setFont(statusFont);
            p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgSecondary());
            p.drawText(QRectF(infoX, y, infoW, statusFm.height()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       statusFm.elidedText(statusText, Qt::ElideRight, infoW));
        }
    }

    void paintVerticalDetailedPreview(QPainter &p, const QRectF &content, const QList<PreviewDevice> &devices) const {
        const QFont nameFont = makePreviewFont(12, QFont::Medium);
        const QFont chipFont = makePreviewFont(9, QFont::Medium);
        const QFont subFont = makePreviewFont(10, QFont::Normal);
        const QFont pctFont = makePreviewFont(13, QFont::Bold);
        const QFontMetricsF nameFm(nameFont);
        const QFontMetricsF chipFm(chipFont);
        const QFontMetricsF subFm(subFont);
        const QFontMetricsF pctFm(pctFont);
        const bool isLiquid = m_engine->isLiquidGlass();
        const bool isLight = m_engine->isLight();

        const int count = devices.size();
        const double rowW = std::max(40.0, content.width() - 12.0);
        const double rowH = 56.0;
        const double sp = 4.0;
        const double totalH = count * rowH + std::max(0, count - 1) * sp;
        const double startX = content.x() + (content.width() - rowW) * 0.5;
        const double startY = content.y() + (content.height() - totalH) * 0.5;

        for (int i = 0; i < count; ++i) {
            const PreviewDevice &dev = devices[i];
            const QRectF row(startX, startY + i * (rowH + sp), rowW, rowH);

            const double ringSz = 42.0;
            const double ringX = row.x() + 8.0;
            const double ringY = row.y() + (row.height() - ringSz) * 0.5;
            paintPreviewRing(p, QRectF(ringX, ringY, ringSz, ringSz), dev);

            QString pctText;
            if (dev.isWiredOnly) {
                pctText = dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB");
            } else {
                pctText = dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—");
            }
            const double pctColW = std::max(38.0, pctFm.horizontalAdvance(pctText) + 4.0);
            const QRectF pctRect(row.right() - pctColW - 10.0, row.y(), pctColW, row.height());
            p.setFont(pctFont);
            p.setPen(dev.isCharging ? m_engine->chargingTextColor()
                                    : ((dev.isSleeping || dev.isDisconnected) ? m_engine->fgSecondary() : m_engine->fgPrimary()));
            p.drawText(pctRect, Qt::AlignRight | Qt::AlignVCenter, pctText);

            const double metaX = ringX + ringSz + 10.0;
            const double metaW = std::max(40.0, pctRect.left() - metaX - 8.0);
            const double subH = std::max(17.0, subFm.height());
            const double totalMetaH = nameFm.height() + 4.0 + subH;
            double my = row.y() + (row.height() - totalMetaH) * 0.5;

            p.setFont(nameFont);
            p.setPen((dev.isSleeping || dev.isDisconnected) ? m_engine->fgSecondary() : m_engine->fgPrimary());
            p.drawText(QRectF(metaX, my, metaW, nameFm.height()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       nameFm.elidedText(dev.name, Qt::ElideRight, metaW));
            my += nameFm.height() + 4.0;

            double sx = metaX;
            QString chipText;
            if (dev.isWiredOnly) {
                chipText = !dev.hubHost.isEmpty() ? dev.hubHost : QStringLiteral("USB");
            } else if (!dev.pollingText.isEmpty()) {
                chipText = dev.pollingText;
            } else if (!dev.dpiText.isEmpty()) {
                chipText = dev.dpiText;
            }
            if (!chipText.isEmpty()) {
                p.setFont(chipFont);
                const double maxChipW = std::min(metaW * 0.56, 84.0);
                const double chipW = std::min(maxChipW, chipFm.horizontalAdvance(chipText) + (isLiquid ? 12.0 : 10.0));
                const QRectF chipRect(sx, my + (subH - 17.0) * 0.5, chipW, 17.0);
                if (isLiquid) {
                    LiquidGlassRenderer::paintLiquidPill(p, chipRect, isLight, 0.0);
                } else {
                    p.setPen(QPen(m_engine->chipBorder(), 1.0));
                    p.setBrush(m_engine->chipBg());
                    p.drawRoundedRect(chipRect.adjusted(0.5, 0.5, -0.5, -0.5), 5.0, 5.0);
                }
                p.setPen(m_engine->fgMuted());
                p.drawText(chipRect, Qt::AlignCenter, chipFm.elidedText(chipText, Qt::ElideRight, chipW - 8.0));
                sx += chipW + 6.0;
            }

            QString subText;
            if (dev.isWiredOnly) {
                subText = dev.isDisconnected ? QStringLiteral("Офлайн") : QStringLiteral("Підключено");
            } else if (dev.isCharging) {
                subText = (dev.hasBattery && dev.batteryPercent >= 100) ? QStringLiteral("Заряджено") : QStringLiteral("Заряджається");
            } else if (dev.isDisconnected) {
                subText = QStringLiteral("Офлайн");
            } else if (dev.isSleeping) {
                subText = QStringLiteral("Спить");
            } else {
                subText = dev.activeTimeCompact;
            }
            const double subAvailW = std::max(8.0, (metaX + metaW) - sx);
            p.setFont(subFont);
            p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgSecondary());
            p.drawText(QRectF(sx, my, subAvailW, subH),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       subFm.elidedText(subText, Qt::ElideRight, subAvailW));
        }
    }

    void paintMultiPreview(QPainter &p,
                           const QRectF &content,
                           const QList<PreviewDevice> &devices,
                           const QString &layout,
                           bool minimal) const {
        const QFont pctFont = makePreviewFont(minimal ? 12 : 11, QFont::Medium);
        const QFont capFont = makePreviewFont(10, QFont::Normal);
        const QFontMetricsF pctFm(pctFont);
        const QFontMetricsF capFm(capFont);
        const int count = devices.size();
        const double ringSz = minimal ? 50.0 : 46.0;

        auto slotRectFor = [&](int index) -> QRectF {
            if (layout == QLatin1String("vertical")) {
                const double slotW = 72.0;
                const double slotH = 74.0;
                const double sp = 6.0;
                const double totalH = count * slotH + std::max(0, count - 1) * sp;
                const double startX = content.x() + (content.width() - slotW) * 0.5;
                const double startY = content.y() + (content.height() - totalH) * 0.5;
                return QRectF(startX, startY + index * (slotH + sp), slotW, slotH);
            }
            if (layout == QLatin1String("grid")) {
                const int rows = (count + 1) / 2;
                const int row = index / 2;
                const int col = index % 2;
                const int colsInRow = (row == rows - 1 && (count % 2 == 1)) ? 1 : 2;
                const double slotW = minimal ? 70.0 : 74.0;
                const double slotH = minimal ? 76.0 : 88.0;
                const double gapX = 8.0;
                const double gapY = 6.0;
                const double totalH = rows * slotH + std::max(0, rows - 1) * gapY;
                const double rowW = colsInRow * slotW + std::max(0, colsInRow - 1) * gapX;
                const double startX = content.x() + (content.width() - rowW) * 0.5;
                const double startY = content.y() + (content.height() - totalH) * 0.5;
                return QRectF(startX + col * (slotW + gapX), startY + row * (slotH + gapY), slotW, slotH);
            }
            const double slotW = 68.0;
            const double slotH = minimal ? 78.0 : 88.0;
            const double sp = minimal ? 6.0 : 8.0;
            const double totalW = count * slotW + std::max(0, count - 1) * sp;
            const double startX = content.x() + (content.width() - totalW) * 0.5;
            const double startY = content.y() + (content.height() - slotH) * 0.5;
            return QRectF(startX + index * (slotW + sp), startY, slotW, slotH);
        };

        for (int i = 0; i < count; ++i) {
            const PreviewDevice &dev = devices[i];
            const QRectF slot = slotRectFor(i);

            const double spacing = minimal ? 4.0 : 3.0;
            const double capH = minimal ? 0.0 : capFm.height();
            const double totalH = ringSz + spacing + pctFm.height() + (capH > 0.5 ? (spacing + capH) : 0.0);
            double y = slot.y() + (slot.height() - totalH) * 0.5;

            const double ringX = slot.x() + (slot.width() - ringSz) * 0.5;
            paintPreviewRing(p, QRectF(ringX, y, ringSz, ringSz), dev);
            y += ringSz + spacing;

            QString pctText;
            if (dev.isWiredOnly) {
                pctText = dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB");
            } else {
                pctText = dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—");
            }
            p.setFont(pctFont);
            p.setPen(dev.isCharging ? m_engine->chargingTextColor()
                                    : ((dev.isSleeping || dev.isDisconnected) ? m_engine->fgSecondary() : m_engine->fgPrimary()));
            p.drawText(QRectF(slot.x(), y, slot.width(), pctFm.height()), Qt::AlignHCenter | Qt::AlignVCenter, pctText);
            y += pctFm.height() + spacing;

            if (!minimal) {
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
                p.setFont(capFont);
                p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgSecondary());
                p.drawText(QRectF(slot.x() + 1.0, y, slot.width() - 2.0, capFm.height()),
                           Qt::AlignHCenter | Qt::AlignVCenter,
                           capFm.elidedText(capText, Qt::ElideRight, slot.width() - 2.0));
            }
        }
    }

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_engine = nullptr;
    QImage m_backdrop;
    QString m_backdropKey;
    bool m_hovered = false;
    QPointF m_tiltNorm;
    bool m_rippleActive = false;
    QPointF m_rippleOriginNorm = QPointF(0.5, 0.5);
    qint64 m_rippleStartMs = 0;
    QElapsedTimer m_clock;
    QTimer m_animTimer;
};

QLabel *createPill(const QString &text, const QString &variant, QWidget *parent) {
    auto *lbl = new QLabel(text, parent);
    lbl->setProperty("pillVariant", variant);
    lbl->setObjectName(QStringLiteral("pillBadge"));
    lbl->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    return lbl;
}

QComboBox *createIconCombo(IconType selected, bool darkInk, QWidget *parent) {
    auto *cb = new QComboBox(parent);
    cb->setIconSize(QSize(15, 15));
    cb->addItem(iconForType(IconType::Mouse, darkInk), QStringLiteral("Миша"), static_cast<int>(IconType::Mouse));
    cb->addItem(iconForType(IconType::Keyboard, darkInk), QStringLiteral("Клавіатура"), static_cast<int>(IconType::Keyboard));
    cb->addItem(iconForType(IconType::Headphones, darkInk), QStringLiteral("Навушники"), static_cast<int>(IconType::Headphones));
    cb->addItem(iconForType(IconType::Microphone, darkInk), QStringLiteral("Мікрофон"), static_cast<int>(IconType::Microphone));
    cb->addItem(iconForType(IconType::Webcam, darkInk), QStringLiteral("Вебкамера"), static_cast<int>(IconType::Webcam));
    cb->addItem(iconForType(IconType::Gamepad, darkInk), QStringLiteral("Геймпад"), static_cast<int>(IconType::Gamepad));
    cb->addItem(iconForType(IconType::Laptop, darkInk), QStringLiteral("Ноутбук"), static_cast<int>(IconType::Laptop));
    cb->addItem(iconForType(IconType::Generic, darkInk), QStringLiteral("Інше"), static_cast<int>(IconType::Generic));
    const int idx = cb->findData(static_cast<int>(selected));
    if (idx >= 0) {
        cb->setCurrentIndex(idx);
    }
    return cb;
}

QString slugifyId(const QString &name) {
    QString slug = name.trimmed().toLower();
    slug.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    slug.remove(QRegularExpression(QStringLiteral("^-+|-+$")));
    if (slug.isEmpty()) {
        slug = QStringLiteral("device");
    }
    return slug;
}

QString providerShortTag(const DeviceConfig &dc) {
    if (dc.provider == QLatin1String("usb_wired")) {
        if (dc.sourceId.compare(QLatin1String("manual"), Qt::CaseInsensitive) == 0) {
            return QStringLiteral("USB · вручну");
        }
        return QStringLiteral("USB · %1").arg(dc.sourceId);
    }
    if (dc.provider == QLatin1String("upower")) {
        return QStringLiteral("Bluetooth / UPower");
    }
    if (dc.provider == QLatin1String("logitech_hidpp")) {
        return dc.sourceId.startsWith(QLatin1String("g435:"))
                   ? QStringLiteral("Logitech G435")
                   : QStringLiteral("Logitech HID++");
    }
    if (dc.provider == QLatin1String("razer_hid")) {
        return QStringLiteral("Razer HID");
    }
    if (dc.provider == QLatin1String("hyperx_hid")) {
        return QStringLiteral("HyperX HID");
    }
    if (dc.provider == QLatin1String("steelseries_hid")) {
        return QStringLiteral("SteelSeries HID");
    }
    if (dc.provider == QLatin1String("corsair_hid")) {
        return QStringLiteral("Corsair HID");
    }
    if (dc.provider == QLatin1String("asus_rog_hid")) {
        return QStringLiteral("ASUS ROG HID");
    }
    if (dc.provider == QLatin1String("glorious_egg_hid")) {
        return QStringLiteral("Glorious / Endgame Gear");
    }
    if (dc.provider == QLatin1String("sony_hid")) {
        return QStringLiteral("Sony 2.4 GHz HID");
    }
    if (dc.provider == QLatin1String("aurora_hid")) {
        return QStringLiteral("Aurora / WLmouse");
    }
    if (dc.provider == QLatin1String("keychron_hid")) {
        return QStringLiteral("Keychron / Lemokey");
    }
    if (dc.provider == QLatin1String("rongyuan_hid")) {
        return QStringLiteral("Akko / MonsGeek");
    }
    if (dc.provider == QLatin1String("mchose_hid")) {
        return QStringLiteral("MCHOSE HID");
    }
    return QStringLiteral("Бездротовий HID");
}

QFrame *createDivider(QWidget *parent) {
    auto *line = new QFrame(parent);
    line->setObjectName(QStringLiteral("hairline"));
    line->setFrameShape(QFrame::HLine);
    line->setFixedHeight(1);
    return line;
}

struct AvailableItem {
    QString key;
    QString id;
    QString provider;
    QString sourceId;
    QString name;
    IconType icon = IconType::Generic;
    QString defaultHubUrl;
    QString badgeText;
    QString secondaryBadge;
    QString subtitle;
    bool isWireless = false;
    bool isUsbHid = false;
    bool alreadyAdded = false;
    bool permissionDenied = false;
    QString permissionHint;
};

} // namespace

AddDeviceDialog::AddDeviceDialog(DeviceManager *deviceManager,
                                 ThemeEngine *themeEngine,
                                 QWidget *parent)
    : QDialog(parent), m_deviceManager(deviceManager), m_themeEngine(themeEngine) {
    setWindowTitle(QStringLiteral("Налаштування — BatteryWidget"));
    setWindowIcon(QIcon(QStringLiteral(":/icons/app-icon-128.png")));
    setMinimumSize(680, 560);
    resize(760, 660);
    m_dialogIsLight = m_themeEngine && m_themeEngine->isLight();
    applyThemeStyle();

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ── Header Bar ──────────────────────────────────────────────────────────
    auto *headerBar = new QWidget(this);
    headerBar->setObjectName(QStringLiteral("headerBar"));
    auto *headerLayout = new QHBoxLayout(headerBar);
    headerLayout->setContentsMargins(20, 16, 20, 14);
    headerLayout->setSpacing(16);

    auto *titleCol = new QVBoxLayout();
    titleCol->setSpacing(2);
    auto *titleLbl = new QLabel(QStringLiteral("Налаштування BatteryWidget"), headerBar);
    titleLbl->setObjectName(QStringLiteral("dialogTitle"));
    auto *subLbl = new QLabel(QStringLiteral("Девайси, веб-хаби Chrome та оформлення віджета"), headerBar);
    subLbl->setObjectName(QStringLiteral("dialogSubtitle"));
    titleCol->addWidget(titleLbl);
    titleCol->addWidget(subLbl);
    headerLayout->addLayout(titleCol, 1);

    // Segmented top navigation
    auto *tabPill = new QFrame(headerBar);
    tabPill->setObjectName(QStringLiteral("tabContainer"));
    auto *tabRow = new QHBoxLayout(tabPill);
    tabRow->setContentsMargins(3, 3, 3, 3);
    tabRow->setSpacing(3);

    m_myDevicesTabBtn = new QPushButton(QStringLiteral("Девайси"), tabPill);
    m_myDevicesTabBtn->setObjectName(QStringLiteral("segTabBtn"));
    m_myDevicesTabBtn->setCheckable(true);
    m_myDevicesTabBtn->setCursor(Qt::PointingHandCursor);
    m_myDevicesTabBtn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);

    m_addDeviceTabBtn = new QPushButton(QStringLiteral("Додати"), tabPill);
    m_addDeviceTabBtn->setObjectName(QStringLiteral("segTabBtn"));
    m_addDeviceTabBtn->setCheckable(true);
    m_addDeviceTabBtn->setCursor(Qt::PointingHandCursor);
    m_addDeviceTabBtn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);

    m_appearanceTabBtn = new QPushButton(QStringLiteral("Вигляд"), tabPill);
    m_appearanceTabBtn->setObjectName(QStringLiteral("segTabBtn"));
    m_appearanceTabBtn->setCheckable(true);
    m_appearanceTabBtn->setCursor(Qt::PointingHandCursor);
    m_appearanceTabBtn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);

    m_profilesTabBtn = new QPushButton(QStringLiteral("Профілі"), tabPill);
    m_profilesTabBtn->setObjectName(QStringLiteral("segTabBtn"));
    m_profilesTabBtn->setCheckable(true);
    m_profilesTabBtn->setCursor(Qt::PointingHandCursor);
    m_profilesTabBtn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);

    auto *tabGroup = new QButtonGroup(this);
    tabGroup->setExclusive(true);
    tabGroup->addButton(m_myDevicesTabBtn, 0);
    tabGroup->addButton(m_addDeviceTabBtn, 1);
    tabGroup->addButton(m_appearanceTabBtn, 2);
    tabGroup->addButton(m_profilesTabBtn, 3);

    tabRow->addWidget(m_myDevicesTabBtn);
    tabRow->addWidget(m_addDeviceTabBtn);
    tabRow->addWidget(m_appearanceTabBtn);
    tabRow->addWidget(m_profilesTabBtn);
    headerLayout->addWidget(tabPill, 0, Qt::AlignVCenter);

    outer->addWidget(headerBar);
    outer->addWidget(createDivider(this));

    // ── Stacked Pages ───────────────────────────────────────────────────────
    m_stack = new QStackedWidget(this);

    // === PAGE 0: MY DEVICES ===
    auto *myPage = new QWidget(m_stack);
    auto *myPageLayout = new QVBoxLayout(myPage);
    myPageLayout->setContentsMargins(20, 16, 20, 12);
    myPageLayout->setSpacing(10);

    auto *myTopRow = new QHBoxLayout();
    auto *myHintLbl = new QLabel(
        QStringLiteral("Клік по девайсу на віджеті відкриє його веб-хаб у Chrome. Натисніть «Змінити», щоб оновити назву або URL."),
        myPage);
    myHintLbl->setObjectName(QStringLiteral("sectionHint"));
    myHintLbl->setWordWrap(true);
    auto *quickAddBtn = new QPushButton(QStringLiteral("+ Додати девайс"), myPage);
    quickAddBtn->setObjectName(QStringLiteral("primaryBtn"));
    quickAddBtn->setCursor(Qt::PointingHandCursor);
    connect(quickAddBtn, &QPushButton::clicked, this, [this]() { switchTab(1); });
    myTopRow->addWidget(myHintLbl, 1);
    myTopRow->addWidget(quickAddBtn, 0, Qt::AlignVCenter);
    myPageLayout->addLayout(myTopRow);

    m_trackedScroll = new QScrollArea(myPage);
    m_trackedScroll->setObjectName(QStringLiteral("cleanScroll"));
    m_trackedScroll->setWidgetResizable(true);
    m_trackedScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_trackedScroll->setFrameShape(QFrame::NoFrame);
    auto *trackedContainer = new QWidget(m_trackedScroll);
    trackedContainer->setObjectName(QStringLiteral("scrollContent"));
    m_trackedLayout = new QVBoxLayout(trackedContainer);
    m_trackedLayout->setContentsMargins(0, 2, 4, 2);
    m_trackedLayout->setSpacing(10);
    m_trackedLayout->setAlignment(Qt::AlignTop);
    m_trackedScroll->setWidget(trackedContainer);
    myPageLayout->addWidget(m_trackedScroll, 1);

    m_stack->addWidget(myPage);

    // === PAGE 1: ADD DEVICE (ALL WIRELESS + ALL USB/HID + COLLAPSIBLE MANUAL) ===
    auto *addPage = new QWidget(m_stack);
    auto *addPageLayout = new QVBoxLayout(addPage);
    addPageLayout->setContentsMargins(20, 16, 20, 12);
    addPageLayout->setSpacing(10);

    // Search + Rescan row
    auto *searchRow = new QHBoxLayout();
    searchRow->setSpacing(8);
    m_searchEdit = new QLineEdit(addPage);
    m_searchEdit->setPlaceholderText(QStringLiteral("Пошук пристрою за назвою, типом (USB/HID) або VID:PID…"));
    m_searchEdit->setClearButtonEnabled(true);
    auto *rescanBtn = new QPushButton(QStringLiteral("Оновити список"), addPage);
    rescanBtn->setObjectName(QStringLiteral("secondaryBtn"));
    rescanBtn->setCursor(Qt::PointingHandCursor);
    searchRow->addWidget(m_searchEdit, 1);
    searchRow->addWidget(rescanBtn);
    addPageLayout->addLayout(searchRow);

    // Filter chips row
    auto *filterRow = new QHBoxLayout();
    filterRow->setSpacing(6);
    m_filterAllBtn = new QPushButton(QStringLiteral("Усі пристрої"), addPage);
    m_filterWirelessBtn = new QPushButton(QStringLiteral("Бездротові"), addPage);
    m_filterUsbHidBtn = new QPushButton(QStringLiteral("Усі USB / HID"), addPage);
    for (QPushButton *b : {m_filterAllBtn, m_filterWirelessBtn, m_filterUsbHidBtn}) {
        b->setObjectName(QStringLiteral("filterChip"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
    }
    m_filterAllBtn->setChecked(true);
    auto *filterGroup = new QButtonGroup(this);
    filterGroup->setExclusive(true);
    filterGroup->addButton(m_filterAllBtn, static_cast<int>(DiscoverFilter::All));
    filterGroup->addButton(m_filterWirelessBtn, static_cast<int>(DiscoverFilter::Wireless));
    filterGroup->addButton(m_filterUsbHidBtn, static_cast<int>(DiscoverFilter::UsbHid));

    filterRow->addWidget(m_filterAllBtn);
    filterRow->addWidget(m_filterWirelessBtn);
    filterRow->addWidget(m_filterUsbHidBtn);
    filterRow->addStretch();
    addPageLayout->addLayout(filterRow);

    // Unified device list scroll
    m_availableScroll = new QScrollArea(addPage);
    m_availableScroll->setObjectName(QStringLiteral("cleanScroll"));
    m_availableScroll->setWidgetResizable(true);
    m_availableScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_availableScroll->setFrameShape(QFrame::NoFrame);
    auto *availContainer = new QWidget(m_availableScroll);
    availContainer->setObjectName(QStringLiteral("scrollContent"));
    m_availableLayout = new QVBoxLayout(availContainer);
    m_availableLayout->setContentsMargins(0, 2, 4, 2);
    m_availableLayout->setSpacing(8);
    m_availableLayout->setAlignment(Qt::AlignTop);
    m_availableScroll->setWidget(availContainer);
    addPageLayout->addWidget(m_availableScroll, 1);

    // Collapsible manual entry card (for offline / custom devices)
    auto *manualCard = new QFrame(addPage);
    manualCard->setObjectName(QStringLiteral("subtleCard"));
    auto *manualOuter = new QVBoxLayout(manualCard);
    manualOuter->setContentsMargins(12, 8, 12, 8);
    manualOuter->setSpacing(8);

    m_manualToggleBtn = new QPushButton(QStringLiteral("▸  Додати пристрій вручну (без USB/HID або власний VID:PID)"), manualCard);
    m_manualToggleBtn->setObjectName(QStringLiteral("collapseToggleBtn"));
    m_manualToggleBtn->setCheckable(true);
    m_manualToggleBtn->setCursor(Qt::PointingHandCursor);
    manualOuter->addWidget(m_manualToggleBtn);

    m_manualFormContainer = new QWidget(manualCard);
    m_manualFormContainer->setVisible(false);
    auto *mfLayout = new QVBoxLayout(m_manualFormContainer);
    mfLayout->setContentsMargins(0, 4, 0, 2);
    mfLayout->setSpacing(8);

    auto *mRow1 = new QHBoxLayout();
    mRow1->setSpacing(8);
    m_manualNameEdit = new QLineEdit(m_manualFormContainer);
    m_manualNameEdit->setPlaceholderText(QStringLiteral("Назва (напр. Magger 68HE)"));
    m_manualIconCombo = createIconCombo(IconType::Keyboard, m_dialogIsLight, m_manualFormContainer);
    m_manualVidPidEdit = new QLineEdit(m_manualFormContainer);
    m_manualVidPidEdit->setPlaceholderText(QStringLiteral("VID:PID (необов'язково)"));
    m_manualVidPidEdit->setMaximumWidth(175);
    mRow1->addWidget(m_manualNameEdit, 2);
    mRow1->addWidget(m_manualIconCombo, 1);
    mRow1->addWidget(m_manualVidPidEdit, 1);
    mfLayout->addLayout(mRow1);

    auto *mRow2 = new QHBoxLayout();
    mRow2->setSpacing(8);
    m_manualUrlEdit = new QLineEdit(m_manualFormContainer);
    m_manualUrlEdit->setPlaceholderText(QStringLiteral("URL веб-хабу (Chrome), напр. https://luminkey.club/"));
    auto *manualAddBtn = new QPushButton(QStringLiteral("Додати у віджет"), m_manualFormContainer);
    manualAddBtn->setObjectName(QStringLiteral("primaryBtn"));
    manualAddBtn->setCursor(Qt::PointingHandCursor);
    mRow2->addWidget(m_manualUrlEdit, 1);
    mRow2->addWidget(manualAddBtn);
    mfLayout->addLayout(mRow2);

    auto *manualStatusLbl = new QLabel(m_manualFormContainer);
    manualStatusLbl->setObjectName(QStringLiteral("warnText"));
    manualStatusLbl->setVisible(false);
    mfLayout->addWidget(manualStatusLbl);

    manualOuter->addWidget(m_manualFormContainer);
    addPageLayout->addWidget(manualCard);

    m_stack->addWidget(addPage);

    // === PAGE 2: APPEARANCE ===
    auto *appearPage = new QWidget(m_stack);
    buildAppearancePage(appearPage);
    m_stack->addWidget(appearPage);

    // === PAGE 3: USER PROFILES ===
    auto *profilesPage = new QWidget(m_stack);
    buildProfilesPage(profilesPage);
    m_stack->addWidget(profilesPage);

    outer->addWidget(m_stack, 1);

    // ── Footer Bar ──────────────────────────────────────────────────────────
    outer->addWidget(createDivider(this));
    auto *footerBar = new QWidget(this);
    footerBar->setObjectName(QStringLiteral("footerBar"));
    auto *footerLayout = new QHBoxLayout(footerBar);
    footerLayout->setContentsMargins(20, 12, 20, 14);
    footerLayout->setSpacing(10);

    m_autostartBtn = new QPushButton(footerBar);
    m_autostartBtn->setObjectName(QStringLiteral("filterChip"));
    m_autostartBtn->setCheckable(true);
    m_autostartBtn->setCursor(Qt::PointingHandCursor);
    m_autostartBtn->setToolTip(
        QStringLiteral("Автоматично запускати BatteryWidget при вході в систему (%1)")
            .arg(AutostartManager::autostartFilePath()));
    connect(m_autostartBtn, &QPushButton::toggled, this, [this](bool checked) {
        if (!AutostartManager::setEnabled(checked)) {
            syncAutostartButton();
            return;
        }
        m_autostartBtn->setText(checked ? QStringLiteral("Автозапуск: Увімк")
                                        : QStringLiteral("Автозапуск: Вимк"));
    });
    syncAutostartButton();

    m_updater = new AppUpdater(this);
    m_updateBtn = new QPushButton(QStringLiteral("Оновити програму"), footerBar);
    m_updateBtn->setObjectName(QStringLiteral("ghostBtn"));
    m_updateBtn->setCursor(Qt::PointingHandCursor);
    m_updateBtn->setToolTip(
        QStringLiteral("Перевірити та встановити оновлення з GitHub (поточна збірка: %1)")
            .arg(AppUpdater::currentCommit()));
    connect(m_updateBtn, &QPushButton::clicked, this, [this]() {
        if (m_updater && !m_updater->isRunning()) {
            m_updater->startUpdate();
        }
    });

    m_updateStatusLabel = new QLabel(footerBar);
    m_updateStatusLabel->setObjectName(QStringLiteral("dialogSubtitle"));
    m_updateStatusLabel->setVisible(false);
    m_updateStatusLabel->setMaximumWidth(280);

    connect(m_updater, &AppUpdater::stateChanged,
            this, [this](AppUpdater::State state, const QString &message) {
                const bool busy = m_updater && m_updater->isRunning();
                m_updateBtn->setEnabled(!busy);
                m_updateBtn->setText(busy ? QStringLiteral("Оновлення…")
                                          : QStringLiteral("Оновити програму"));
                m_updateStatusLabel->setText(message);
                m_updateStatusLabel->setToolTip(message);
                m_updateStatusLabel->setObjectName(
                    state == AppUpdater::State::Failed
                        ? QStringLiteral("warnText")
                        : QStringLiteral("dialogSubtitle"));
                m_updateStatusLabel->style()->unpolish(m_updateStatusLabel);
                m_updateStatusLabel->style()->polish(m_updateStatusLabel);
                m_updateStatusLabel->setVisible(!message.isEmpty());
            });

    auto *closeBtn = new QPushButton(QStringLiteral("Закрити"), footerBar);
    closeBtn->setObjectName(QStringLiteral("secondaryBtn"));
    closeBtn->setCursor(Qt::PointingHandCursor);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

    footerLayout->addWidget(m_autostartBtn);
    footerLayout->addWidget(m_updateBtn);
    footerLayout->addWidget(m_updateStatusLabel);
    footerLayout->addStretch();
    footerLayout->addWidget(closeBtn);
    outer->addWidget(footerBar);

    // ── Connections ─────────────────────────────────────────────────────────
    connect(tabGroup, &QButtonGroup::idClicked, this, &AddDeviceDialog::switchTab);
    connect(rescanBtn, &QPushButton::clicked, this, &AddDeviceDialog::refreshLists);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &) { populateAvailable(); });
    connect(filterGroup, &QButtonGroup::idClicked, this, [this](int id) {
        m_filter = static_cast<DiscoverFilter>(id);
        populateAvailable();
    });
    connect(m_manualToggleBtn, &QPushButton::toggled, this, [this](bool checked) {
        m_manualFormContainer->setVisible(checked);
        m_manualToggleBtn->setText(
            checked
                ? QStringLiteral("▾  Додати пристрій вручну (без USB/HID або власний VID:PID)")
                : QStringLiteral("▸  Додати пристрій вручну (без USB/HID або власний VID:PID)"));
    });

    connect(manualAddBtn, &QPushButton::clicked, this, [this, manualStatusLbl]() {
        manualStatusLbl->setVisible(false);
        const QString name = m_manualNameEdit->text().trimmed();
        if (name.isEmpty()) {
            manualStatusLbl->setText(QStringLiteral("Вкажіть назву пристрою."));
            manualStatusLbl->setVisible(true);
            return;
        }
        const QString rawUrl = m_manualUrlEdit->text().trimmed();
        QString normalizedUrl;
        if (!rawUrl.isEmpty()) {
            normalizedUrl = WebHubLauncher::normalizeHubUrl(rawUrl);
            if (normalizedUrl.isEmpty()) {
                manualStatusLbl->setText(QStringLiteral("Некоректний URL (використовуйте http:// або https://)."));
                manualStatusLbl->setVisible(true);
                return;
            }
        }
        const QString rawVidPid = m_manualVidPidEdit->text().trimmed();
        QString sourceId = QStringLiteral("manual");
        if (!rawVidPid.isEmpty()) {
            uint16_t vid = 0;
            uint16_t pid = 0;
            if (!UsbWiredProvider::parseVidPid(rawVidPid, vid, pid)) {
                manualStatusLbl->setText(QStringLiteral("Некоректний формат VID:PID (приклад: 19f5:fe24)."));
                manualStatusLbl->setVisible(true);
                return;
            }
            sourceId = UsbWiredProvider::formatVidPid(vid, pid);
        }

        QSet<QString> existingIds;
        for (const DeviceConfig &dc : m_deviceManager->trackedDevices()) {
            existingIds.insert(dc.id);
        }
        const QString baseId = (sourceId == QLatin1String("manual"))
                                   ? (QStringLiteral("wired:") + slugifyId(name))
                                   : (QStringLiteral("usb:") + sourceId);
        QString uniqueId = baseId;
        int suffix = 2;
        while (existingIds.contains(uniqueId)) {
            uniqueId = QStringLiteral("%1-%2").arg(baseId).arg(suffix++);
        }

        DeviceConfig cfg;
        cfg.id = uniqueId;
        cfg.provider = QStringLiteral("usb_wired");
        cfg.sourceId = sourceId;
        cfg.displayName = name;
        cfg.icon = static_cast<IconType>(m_manualIconCombo->currentData().toInt());
        cfg.hubUrl = normalizedUrl;

        if (m_deviceManager->addDevice(cfg)) {
            m_manualNameEdit->clear();
            m_manualVidPidEdit->clear();
            m_manualUrlEdit->clear();
            m_manualToggleBtn->setChecked(false);
            updateTabCounters();
            populateTracked();
            populateAvailable();
            switchTab(0);
        }
    });

    connect(m_deviceManager, &DeviceManager::discoveryReady,
            this, [this](const QList<DiscoveredDevice> &devices) {
                m_discoveryInFlight = false;
                m_lastDiscovered = devices;
                populateAvailable();
            });
    connect(m_deviceManager, &QAbstractItemModel::dataChanged,
            this, [this]() {
                if (isVisible() && m_editingDeviceId.isEmpty()) {
                    populateTracked();
                }
            });
    if (m_deviceManager) {
        connect(m_deviceManager, &DeviceManager::appearanceChanged, this, [this]() {
            syncAppearanceControls();
            updateProfileSnapshotSummary();
        });
        connect(m_deviceManager, &DeviceManager::lockPositionChanged, this, [this]() {
            syncAppearanceControls();
        });
        connect(m_deviceManager, &DeviceManager::trayIconConfigChanged, this, [this]() {
            syncAppearanceControls();
        });
        connect(m_deviceManager, &DeviceManager::countChanged, this, [this]() {
            syncAppearanceControls();
        });
        connect(m_deviceManager, &DeviceManager::autoSwitchProfilesChanged, this, [this]() {
            syncAutoSwitchButton();
        });
        connect(m_deviceManager, &DeviceManager::activeProfileChanged, this, [this]() {
            if (isVisible()) {
                populateProfiles();
            }
        });
        connect(m_deviceManager, &DeviceManager::minimalModeChanged, this, [this]() {
            updateProfileSnapshotSummary();
        });
    }
    if (m_themeEngine) {
        connect(m_themeEngine, &ThemeEngine::themeChanged, this, [this]() {
            const bool nowLight = m_themeEngine->isLight();
            if (nowLight != m_dialogIsLight) {
                m_dialogIsLight = nowLight;
                applyThemeStyle();
                populateTracked();
                populateAvailable();
                populateProfiles();
            }
            syncAppearanceControls();
            updateProfileSnapshotSummary();
            if (m_previewWidget) {
                m_previewWidget->update();
            }
        });
    }

    syncAppearanceControls();
    switchTab(0);
    refreshLists();
}

void AddDeviceDialog::openTab(int index) {
    switchTab(index);
}

void AddDeviceDialog::applyThemeStyle() {
    if (m_dialogIsLight) {
        setStyleSheet(QStringLiteral(R"(
            QDialog, QWidget {
                font-family: "JetBrainsMono Nerd Font", "JetBrains Mono", monospace;
            }
            QDialog {
                background-color: #f2f4f7;
                color: #1b2027;
                font-size: 12px;
            }
            QWidget#headerBar, QWidget#footerBar {
                background-color: #e9edf2;
            }
            QLabel#dialogTitle { color: #1b2027; font-size: 14px; font-weight: 600; }
            QLabel#dialogSubtitle, QLabel#sectionHint, QLabel#cardSubtitle { color: #57606a; font-size: 11px; }
            QLabel#fieldLabel { color: #424a53; font-size: 11px; }
            QLabel#cardTitle { color: #1b2027; font-size: 12px; font-weight: 600; }
            QLabel#warnText { color: #9a6700; font-size: 11px; }
            QFrame#hairline { background-color: #d0d7de; border: none; }
            QFrame#tabContainer {
                background-color: #dde3ea;
                border: 1px solid #c9d1da;
                border-radius: 8px;
            }
            QPushButton#segTabBtn {
                background-color: transparent;
                color: #4b5563;
                border: 1px solid transparent;
                border-radius: 6px;
                padding: 6px 10px;
                font-size: 12px;
                font-weight: 500;
            }
            QPushButton#segTabBtn:hover { color: #111827; }
            QPushButton#segTabBtn:checked {
                background-color: #ffffff;
                border: 1px solid #c2cbd5;
                color: #1b2027;
                font-weight: 600;
            }
            QPushButton#filterChip {
                background-color: #eef1f5;
                color: #424a53;
                border: 1px solid #cfd7e0;
                border-radius: 6px;
                padding: 5px 12px;
                font-size: 11px;
            }
            QPushButton#filterChip:hover { color: #1b2027; border-color: #9aa5b1; }
            QPushButton#filterChip:checked {
                background-color: #252a30;
                border-color: #252a30;
                color: #fcfcfc;
                font-weight: 600;
            }
            QScrollArea#cleanScroll, QWidget#scrollContent {
                background-color: transparent;
                border: none;
            }
            QFrame#deviceCard, QFrame#manualCard {
                background-color: #ffffff;
                border: 1px solid #d5dce4;
                border-radius: 10px;
            }
            QFrame#deviceCard:hover {
                border-color: #b4beca;
            }
            QLabel#iconBadge {
                background-color: #eef2f6;
                border: 1px solid #d5dce4;
                border-radius: 8px;
            }
            QLabel#pillBadge {
                border-radius: 5px;
                padding: 2px 7px;
                font-size: 10px;
                font-weight: 500;
            }
            QLabel#pillBadge[pillVariant="ok"], QLabel#pillBadge[pillVariant="positive"] {
                background-color: #e3f5ea;
                border: 1px solid #9ad3b0;
                color: #166534;
            }
            QLabel#pillBadge[pillVariant="neutral"] {
                background-color: #eef1f5;
                border: 1px solid #d0d7de;
                color: #424a53;
            }
            QLabel#pillBadge[pillVariant="warn"] {
                background-color: #fef3d6;
                border: 1px solid #e5c068;
                color: #8a5a00;
            }
            QLabel#pillBadge[pillVariant="muted"] {
                background-color: #f3f5f8;
                border: 1px solid #d8dee6;
                color: #6b7280;
            }
            QLineEdit, QComboBox {
                background-color: #f8fafc;
                color: #1b2027;
                border: 1px solid #c9d1da;
                border-radius: 6px;
                padding: 6px 9px;
                font-size: 12px;
                selection-background-color: #252a30;
                selection-color: #ffffff;
            }
            QLineEdit:focus, QComboBox:focus { border-color: #4b5563; background-color: #ffffff; }
            QComboBox::drop-down { border: none; width: 22px; }
            QComboBox::down-arrow { image: url(:/icons/chevron-down.svg); width: 10px; height: 10px; }
            QComboBox QAbstractItemView {
                background-color: #ffffff;
                color: #1b2027;
                border: 1px solid #c9d1da;
                selection-background-color: #e6ebf1;
                selection-color: #1b2027;
                outline: 0;
            }
            QPushButton#primaryBtn {
                background-color: #252a30;
                color: #fcfcfc;
                border: 1px solid #252a30;
                border-radius: 6px;
                padding: 6px 14px;
                font-size: 12px;
                font-weight: 600;
            }
            QPushButton#primaryBtn:hover { background-color: #363c44; }
            QPushButton#secondaryBtn {
                background-color: #f3f5f8;
                color: #1b2027;
                border: 1px solid #c9d1da;
                border-radius: 6px;
                padding: 6px 12px;
                font-size: 12px;
            }
            QPushButton#secondaryBtn:hover { background-color: #e6ebf1; border-color: #aeb8c4; }
            QPushButton#ghostBtn {
                background-color: transparent;
                color: #4b5563;
                border: 1px solid transparent;
                border-radius: 6px;
                padding: 6px 10px;
                font-size: 12px;
            }
            QPushButton#ghostBtn:hover { background-color: #e6ebf1; color: #1b2027; }
            QPushButton#dangerBtn {
                background-color: transparent;
                color: #c83a3a;
                border: 1px solid #e6b8b8;
                border-radius: 6px;
                padding: 6px 12px;
                font-size: 12px;
            }
            QPushButton#dangerBtn:hover { background-color: #fdeaea; border-color: #d97777; }
            QPushButton#collapseToggleBtn {
                background-color: transparent;
                color: #424a53;
                border: none;
                text-align: left;
                padding: 2px 0;
                font-size: 12px;
                font-weight: 500;
            }
            QPushButton#collapseToggleBtn:hover { color: #1b2027; }
            QPushButton#presetBtn {
                background-color: #f6f8fa;
                color: #24292f;
                border: 1px solid #d0d7de;
                border-radius: 7px;
                padding: 6px 10px;
                font-size: 11px;
                text-align: left;
            }
            QPushButton#presetBtn:hover { border-color: #8c959f; background-color: #eef2f6; }
            QPushButton#presetBtn:checked {
                background-color: #e5ebf2;
                border: 1.5px solid #252a30;
                font-weight: 600;
            }
            QSlider::groove:horizontal {
                height: 5px;
                background: #d5dce4;
                border-radius: 2px;
            }
            QSlider::sub-page:horizontal {
                background: #4b5563;
                border-radius: 2px;
            }
            QSlider::handle:horizontal {
                background: #252a30;
                border: 2px solid #ffffff;
                width: 12px;
                height: 12px;
                margin: -5px 0;
                border-radius: 6px;
            }
            QScrollBar:vertical { background: transparent; width: 7px; margin: 2px 0; }
            QScrollBar::handle:vertical { background: #c2cbd5; border-radius: 3px; min-height: 28px; }
            QScrollBar::handle:vertical:hover { background: #9aa5b1; }
            QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
            QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; height: 0px; }
            QScrollBar:horizontal { background: transparent; height: 7px; margin: 0 2px; }
            QScrollBar::handle:horizontal { background: #c2cbd5; border-radius: 3px; min-width: 28px; }
            QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
            QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; width: 0px; }
        )"));
        return;
    }

    // Unified with KDE Plasma Breeze Dark monochrome graphite palette (kdeglobals)
    setStyleSheet(QStringLiteral(R"(
        QDialog, QWidget {
            font-family: "JetBrainsMono Nerd Font", "JetBrains Mono", monospace;
        }
        QDialog {
            background-color: #202326;
            color: #fcfcfc;
            font-size: 12px;
        }
        QWidget#headerBar, QWidget#footerBar {
            background-color: #1b1e21;
        }
        QLabel#dialogTitle {
            color: #fcfcfc;
            font-size: 14px;
            font-weight: 600;
        }
        QLabel#dialogSubtitle {
            color: #9aa2aa;
            font-size: 11px;
        }
        QLabel#sectionHint {
            color: #9aa2aa;
            font-size: 11px;
        }
        QLabel#fieldLabel {
            color: #a1a9b1;
            font-size: 11px;
        }
        QLabel#cardTitle {
            color: #fcfcfc;
            font-size: 12px;
            font-weight: 600;
        }
        QLabel#cardSubtitle {
            color: #9aa2aa;
            font-size: 11px;
        }
        QLabel#warnText {
            color: #dfb660;
            font-size: 11px;
        }
        QFrame#hairline {
            background-color: #2e3237;
            border: none;
        }
        QFrame#tabContainer {
            background-color: #141618;
            border: 1px solid #2e3237;
            border-radius: 8px;
        }
        QPushButton#segTabBtn {
            background-color: transparent;
            color: #9aa2aa;
            border: 1px solid transparent;
            border-radius: 6px;
            padding: 6px 10px;
            font-size: 12px;
            font-weight: 500;
        }
        QPushButton#segTabBtn:hover {
            color: #e4e8ec;
        }
        QPushButton#segTabBtn:checked {
            background-color: #32363b;
            border: 1px solid #484d54;
            color: #fcfcfc;
            font-weight: 600;
        }
        QPushButton#filterChip {
            background-color: #1b1e21;
            color: #a1a9b1;
            border: 1px solid #30353b;
            border-radius: 6px;
            padding: 4px 12px;
            font-size: 12px;
        }
        QPushButton#filterChip:hover {
            color: #fcfcfc;
            border-color: #4a5058;
        }
        QPushButton#filterChip:checked {
            background-color: #3b3f45;
            border-color: #5b6068;
            color: #fcfcfc;
            font-weight: 600;
        }
        QScrollArea#cleanScroll, QWidget#scrollContent {
            background-color: transparent;
            border: none;
        }
        QFrame#deviceCard {
            background-color: #262a2e;
            border: 1px solid #33383e;
            border-radius: 10px;
        }
        QFrame#deviceCard:hover {
            border-color: #464c54;
        }
        QFrame#subtleCard {
            background-color: #1c1f22;
            border: 1px solid #2e3238;
            border-radius: 9px;
        }
        QLabel#iconBadge {
            background-color: #1c1f23;
            border: 1px solid #34393f;
            border-radius: 9px;
        }
        QLabel#pillBadge {
            border-radius: 5px;
            padding: 2px 7px;
            font-size: 11px;
            font-weight: 500;
        }
        QLabel#pillBadge[pillVariant="neutral"] {
            background-color: #1c1f23;
            border: 1px solid #34393f;
            color: #b4bcc4;
        }
        QLabel#pillBadge[pillVariant="positive"] {
            background-color: rgba(98, 184, 126, 0.14);
            border: 1px solid rgba(98, 184, 126, 0.34);
            color: #8ad3a2;
        }
        QLabel#pillBadge[pillVariant="warning"] {
            background-color: rgba(201, 159, 69, 0.14);
            border: 1px solid rgba(201, 159, 69, 0.34);
            color: #dfb660;
        }
        QLineEdit, QComboBox {
            background-color: #181a1d;
            color: #fcfcfc;
            border: 1px solid #353a40;
            border-radius: 7px;
            padding: 6px 10px;
            min-height: 18px;
            selection-background-color: #4e5154;
            selection-color: #fcfcfc;
        }
        QLineEdit:focus, QComboBox:focus {
            border-color: #686b6f;
        }
        QLineEdit::placeholder {
            color: #767f88;
        }
        QComboBox::drop-down {
            subcontrol-origin: padding;
            subcontrol-position: top right;
            border: none;
            width: 26px;
        }
        QComboBox::down-arrow {
            image: url(:/icons/chevron-down.svg);
            width: 11px;
            height: 11px;
        }
        QComboBox QAbstractItemView {
            background-color: #202326;
            color: #fcfcfc;
            border: 1px solid #3e434a;
            selection-background-color: #4e5154;
            selection-color: #fcfcfc;
            padding: 4px;
            outline: 0;
        }
        QPushButton#primaryBtn {
            background-color: #4e5154;
            color: #fcfcfc;
            border: 1px solid #686b6f;
            border-radius: 7px;
            padding: 6px 13px;
            font-weight: 600;
            font-size: 12px;
        }
        QPushButton#primaryBtn:hover {
            background-color: #5a5e62;
            border-color: #7c8086;
        }
        QPushButton#primaryBtn:pressed {
            background-color: #43464a;
        }
        QPushButton#primaryBtn:disabled {
            background-color: #292c30;
            border-color: #34383e;
            color: #707880;
        }
        QPushButton#secondaryBtn {
            background-color: #2c3035;
            color: #e4e8ec;
            border: 1px solid #3e434a;
            border-radius: 7px;
            padding: 6px 12px;
            font-size: 12px;
        }
        QPushButton#secondaryBtn:hover {
            background-color: #353a40;
            border-color: #525860;
            color: #fcfcfc;
        }
        QPushButton#secondaryBtn:pressed {
            background-color: #262a2e;
        }
        QPushButton#dangerBtn {
            background-color: #2c3035;
            color: #c8cfd6;
            border: 1px solid #3e434a;
            border-radius: 7px;
            padding: 6px 11px;
            font-size: 12px;
        }
        QPushButton#dangerBtn:hover {
            background-color: rgba(204, 90, 84, 0.22);
            border-color: #cc5a54;
            color: #ffb2ad;
        }
        QPushButton#ghostBtn {
            background-color: transparent;
            color: #a1a9b1;
            border: 1px solid transparent;
            border-radius: 6px;
            padding: 6px 10px;
            font-size: 12px;
        }
        QPushButton#ghostBtn:hover {
            background-color: rgba(255, 255, 255, 0.06);
            color: #fcfcfc;
        }
        QPushButton#collapseToggleBtn {
            background-color: transparent;
            color: #b4bcc4;
            border: none;
            text-align: left;
            padding: 2px 0;
            font-size: 12px;
            font-weight: 500;
        }
        QPushButton#collapseToggleBtn:hover {
            color: #fcfcfc;
        }
        QPushButton#presetBtn {
            background-color: #1c1f22;
            color: #d4dae0;
            border: 1px solid #32373d;
            border-radius: 7px;
            padding: 6px 10px;
            font-size: 11px;
            text-align: left;
        }
        QPushButton#presetBtn:hover {
            border-color: #555c66;
            background-color: #24282d;
            color: #fcfcfc;
        }
        QPushButton#presetBtn:checked {
            background-color: #2f343a;
            border: 1.5px solid #8a94a0;
            color: #fcfcfc;
            font-weight: 600;
        }
        QSlider::groove:horizontal {
            height: 5px;
            background: #141618;
            border: 1px solid #32373d;
            border-radius: 3px;
        }
        QSlider::sub-page:horizontal {
            background: #62b87e;
            border-radius: 3px;
        }
        QSlider::handle:horizontal {
            background: #e2e7ee;
            border: 2px solid #202326;
            width: 12px;
            height: 12px;
            margin: -5px 0;
            border-radius: 6px;
        }
        QScrollBar:vertical {
            background: transparent;
            width: 7px;
            margin: 2px 0;
        }
        QScrollBar::handle:vertical {
            background: #3d4249;
            border-radius: 3px;
            min-height: 28px;
        }
        QScrollBar::handle:vertical:hover {
            background: #555b64;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
            background: transparent;
            height: 0px;
        }
        QScrollBar:horizontal {
            background: transparent;
            height: 7px;
            margin: 0 2px;
        }
        QScrollBar::handle:horizontal {
            background: #3d4249;
            border-radius: 3px;
            min-width: 28px;
        }
        QScrollBar::handle:horizontal:hover {
            background: #555b64;
        }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
        QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
            background: transparent;
            width: 0px;
        }
    )"));
}

void AddDeviceDialog::switchTab(int index) {
    if (!m_stack) {
        return;
    }
    const int clamped = std::clamp(index, 0, 3);
    m_stack->setCurrentIndex(clamped);
    if (m_myDevicesTabBtn) m_myDevicesTabBtn->setChecked(clamped == 0);
    if (m_addDeviceTabBtn) m_addDeviceTabBtn->setChecked(clamped == 1);
    if (m_appearanceTabBtn) m_appearanceTabBtn->setChecked(clamped == 2);
    if (m_profilesTabBtn) m_profilesTabBtn->setChecked(clamped == 3);
    if (clamped == 2) {
        if (m_themeEngine) {
            m_themeEngine->ensureWallpaperLoaded();
        }
        syncAppearanceControls();
    } else if (clamped == 3) {
        updateProfileSnapshotSummary();
        populateProfiles();
    }
}

void AddDeviceDialog::updateTabCounters() {
    if (m_myDevicesTabBtn && m_deviceManager) {
        const int count = static_cast<int>(m_deviceManager->trackedDevices().size());
        m_myDevicesTabBtn->setText(QStringLiteral("Девайси (%1)").arg(count));
    }
    if (m_profilesTabBtn) {
        const int pCount = static_cast<int>(m_profileStore.listProfiles().size());
        m_profilesTabBtn->setText(pCount > 0 ? QStringLiteral("Профілі (%1)").arg(pCount)
                                             : QStringLiteral("Профілі"));
    }
}

void AddDeviceDialog::clearLayout(QLayout *layout) {
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }
}

void AddDeviceDialog::syncAutostartButton() {
    if (!m_autostartBtn) {
        return;
    }
    const bool enabled = AutostartManager::isEnabled();
    QSignalBlocker blocker(m_autostartBtn);
    m_autostartBtn->setChecked(enabled);
    m_autostartBtn->setText(enabled ? QStringLiteral("Автозапуск: Увімк")
                                    : QStringLiteral("Автозапуск: Вимк"));
}

void AddDeviceDialog::refreshLists() {
    syncAutostartButton();
    m_discoveryInFlight = true;
    m_lastHardware = m_deviceManager ? m_deviceManager->enumerateAllUsbAndHid() : QList<SystemHardwareDevice>{};
    updateTabCounters();
    populateTracked();
    populateAvailable();
    updateProfileSnapshotSummary();
    populateProfiles();
    if (m_deviceManager) {
        m_deviceManager->requestDiscovery();
    }
}

void AddDeviceDialog::populateTracked() {
    clearLayout(m_trackedLayout);
    updateTabCounters();

    const QList<DeviceConfig> tracked = m_deviceManager->trackedDevices();
    if (tracked.isEmpty()) {
        auto *emptyCard = new QFrame(this);
        emptyCard->setObjectName(QStringLiteral("subtleCard"));
        auto *ev = new QVBoxLayout(emptyCard);
        ev->setContentsMargins(24, 28, 24, 28);
        ev->setSpacing(10);
        ev->setAlignment(Qt::AlignCenter);

        auto *title = new QLabel(QStringLiteral("На віджеті ще немає девайсів"), emptyCard);
        title->setObjectName(QStringLiteral("cardTitle"));
        title->setAlignment(Qt::AlignCenter);
        auto *sub = new QLabel(
            QStringLiteral("Додайте бездротову мишку, гарнітуру або провідну USB-клавіатуру зі швидким переходом у веб-хаб."),
            emptyCard);
        sub->setObjectName(QStringLiteral("cardSubtitle"));
        sub->setWordWrap(true);
        sub->setAlignment(Qt::AlignCenter);
        auto *cta = new QPushButton(QStringLiteral("Перейти до додавання"), emptyCard);
        cta->setObjectName(QStringLiteral("primaryBtn"));
        cta->setCursor(Qt::PointingHandCursor);
        connect(cta, &QPushButton::clicked, this, [this]() { switchTab(1); });

        ev->addWidget(title);
        ev->addWidget(sub);
        ev->addWidget(cta, 0, Qt::AlignCenter);
        m_trackedLayout->addWidget(emptyCard);
        return;
    }

    for (int i = 0; i < tracked.size(); ++i) {
        const DeviceConfig &dc = tracked[i];
        const bool isEditing = (m_editingDeviceId == dc.id);
        const bool wiredOnly = isWiredOnlyProvider(dc.provider);

        const QModelIndex modelIdx = m_deviceManager->index(i);
        const bool hasBattery = m_deviceManager->data(modelIdx, DeviceManager::HasBatteryRole).toBool();
        const int battPct = m_deviceManager->data(modelIdx, DeviceManager::BatteryPercentRole).toInt();
        const QString stateLabel = m_deviceManager->data(modelIdx, DeviceManager::StateLabelRole).toString();
        const bool isDisconnected = m_deviceManager->data(modelIdx, DeviceManager::IsDisconnectedRole).toBool();

        auto *card = new QFrame(this);
        card->setObjectName(QStringLiteral("deviceCard"));
        auto *cardVBox = new QVBoxLayout(card);
        cardVBox->setContentsMargins(14, 12, 14, 12);
        cardVBox->setSpacing(10);

        // Top summary row
        auto *topRow = new QHBoxLayout();
        topRow->setSpacing(12);

        topRow->addWidget(createDeviceIconBadge(dc.icon, m_dialogIsLight, card), 0, Qt::AlignVCenter);

        auto *infoCol = new QVBoxLayout();
        infoCol->setSpacing(4);

        auto *nameRow = new QHBoxLayout();
        nameRow->setSpacing(6);
        auto *nameLbl = new QLabel(dc.displayName, card);
        nameLbl->setObjectName(QStringLiteral("cardTitle"));
        nameLbl->setMinimumWidth(0);
        nameRow->addWidget(nameLbl, 0);
        if (!wiredOnly && hasBattery) {
            const QString battText = QStringLiteral("%1% · %2").arg(battPct).arg(stateLabel);
            nameRow->addWidget(createPill(
                battText,
                isDisconnected ? QStringLiteral("neutral") : QStringLiteral("positive"),
                card));
        } else if (!stateLabel.isEmpty()) {
            nameRow->addWidget(createPill(
                stateLabel,
                isDisconnected ? QStringLiteral("neutral") : QStringLiteral("positive"),
                card));
        }
        nameRow->addStretch();
        infoCol->addLayout(nameRow);

        const QString host = WebHubLauncher::shortHostLabel(dc.hubUrl);
        QStringList metaParts;
        metaParts.append(providerShortTag(dc));
        if (!host.isEmpty()) {
            metaParts.append(QStringLiteral("Хаб: %1").arg(host));
        }
        auto *subLbl = new QLabel(metaParts.join(QStringLiteral("  ·  ")), card);
        subLbl->setObjectName(QStringLiteral("cardSubtitle"));
        infoCol->addWidget(subLbl);

        topRow->addLayout(infoCol, 1);

        // Right actions
        const QString devId = dc.id;
        if (!dc.hubUrl.isEmpty()) {
            auto *hubBtn = new QPushButton(QStringLiteral("Хаб"), card);
            hubBtn->setObjectName(QStringLiteral("secondaryBtn"));
            hubBtn->setToolTip(QStringLiteral("Відкрити %1 у Chrome").arg(dc.hubUrl));
            hubBtn->setCursor(Qt::PointingHandCursor);
            connect(hubBtn, &QPushButton::clicked, this, [this, devId]() {
                m_deviceManager->openDeviceHub(devId);
            });
            topRow->addWidget(hubBtn, 0, Qt::AlignVCenter);
        }

        auto *editBtn = new QPushButton(
            isEditing ? QStringLiteral("Згорнути") : QStringLiteral("Змінити"), card);
        editBtn->setObjectName(QStringLiteral("secondaryBtn"));
        editBtn->setCursor(Qt::PointingHandCursor);
        connect(editBtn, &QPushButton::clicked, this, [this, devId, isEditing]() {
            m_editingDeviceId = isEditing ? QString() : devId;
            populateTracked();
        });
        topRow->addWidget(editBtn, 0, Qt::AlignVCenter);

        auto *removeBtn = new QPushButton(QStringLiteral("Видалити"), card);
        removeBtn->setObjectName(QStringLiteral("dangerBtn"));
        removeBtn->setCursor(Qt::PointingHandCursor);
        connect(removeBtn, &QPushButton::clicked, this, [this, devId]() {
            if (m_editingDeviceId == devId) {
                m_editingDeviceId.clear();
            }
            if (m_deviceManager->removeDevice(devId)) {
                updateTabCounters();
                populateTracked();
                populateAvailable();
            }
        });
        topRow->addWidget(removeBtn, 0, Qt::AlignVCenter);

        cardVBox->addLayout(topRow);

        // Expandable inline editor
        if (isEditing) {
            cardVBox->addWidget(createDivider(card));

            auto *formGrid = new QGridLayout();
            formGrid->setHorizontalSpacing(10);
            formGrid->setVerticalSpacing(8);

            auto *lblName = new QLabel(QStringLiteral("Назва"), card);
            lblName->setObjectName(QStringLiteral("fieldLabel"));
            auto *nameEdit = new QLineEdit(dc.displayName, card);

            auto *lblIcon = new QLabel(QStringLiteral("Іконка"), card);
            lblIcon->setObjectName(QStringLiteral("fieldLabel"));
            auto *iconCombo = createIconCombo(dc.icon, m_dialogIsLight, card);

            auto *lblHub = new QLabel(QStringLiteral("Веб-хаб (Chrome)"), card);
            lblHub->setObjectName(QStringLiteral("fieldLabel"));
            auto *hubEdit = new QLineEdit(dc.hubUrl, card);
            hubEdit->setPlaceholderText(QStringLiteral("https://... — клік по девайсу відкриє у Chrome"));

            formGrid->addWidget(lblName, 0, 0);
            formGrid->addWidget(lblIcon, 0, 1);
            formGrid->addWidget(nameEdit, 1, 0);
            formGrid->addWidget(iconCombo, 1, 1);
            formGrid->addWidget(lblHub, 2, 0, 1, 2);
            formGrid->addWidget(hubEdit, 3, 0, 1, 2);
            formGrid->setColumnStretch(0, 2);
            formGrid->setColumnStretch(1, 1);
            cardVBox->addLayout(formGrid);

            auto *errLbl = new QLabel(card);
            errLbl->setObjectName(QStringLiteral("warnText"));
            errLbl->setVisible(false);
            cardVBox->addWidget(errLbl);

            auto *actionRow = new QHBoxLayout();
            actionRow->setSpacing(8);
            if (!wiredOnly) {
                auto *resetBtn = new QPushButton(QStringLiteral("Скинути цикл розряду"), card);
                resetBtn->setObjectName(QStringLiteral("ghostBtn"));
                resetBtn->setCursor(Qt::PointingHandCursor);
                connect(resetBtn, &QPushButton::clicked, this, [this, devId]() {
                    m_deviceManager->resetDeviceCycle(devId);
                });
                actionRow->addWidget(resetBtn);
            }
            actionRow->addStretch();

            auto *cancelBtn = new QPushButton(QStringLiteral("Скасувати"), card);
            cancelBtn->setObjectName(QStringLiteral("secondaryBtn"));
            cancelBtn->setCursor(Qt::PointingHandCursor);
            connect(cancelBtn, &QPushButton::clicked, this, [this]() {
                m_editingDeviceId.clear();
                populateTracked();
            });

            auto *saveBtn = new QPushButton(QStringLiteral("Зберегти"), card);
            saveBtn->setObjectName(QStringLiteral("primaryBtn"));
            saveBtn->setCursor(Qt::PointingHandCursor);
            connect(saveBtn, &QPushButton::clicked, this, [this, devId, nameEdit, iconCombo, hubEdit, errLbl]() {
                errLbl->setVisible(false);
                if (nameEdit->text().trimmed().isEmpty()) {
                    errLbl->setText(QStringLiteral("Назва не може бути порожньою."));
                    errLbl->setVisible(true);
                    return;
                }
                const QString rawUrl = hubEdit->text().trimmed();
                QString normalizedUrl;
                if (!rawUrl.isEmpty()) {
                    normalizedUrl = WebHubLauncher::normalizeHubUrl(rawUrl);
                    if (normalizedUrl.isEmpty()) {
                        errLbl->setText(QStringLiteral("Некоректний URL (використовуйте http:// або https://)."));
                        errLbl->setVisible(true);
                        return;
                    }
                }
                if (m_deviceManager->updateDeviceMeta(
                        devId,
                        nameEdit->text(),
                        static_cast<IconType>(iconCombo->currentData().toInt()),
                        normalizedUrl,
                        true)) {
                    m_editingDeviceId.clear();
                    populateTracked();
                }
            });

            actionRow->addWidget(cancelBtn);
            actionRow->addWidget(saveBtn);
            cardVBox->addLayout(actionRow);
        }

        m_trackedLayout->addWidget(card);
        if (isEditing && m_trackedScroll) {
            QPointer<QFrame> cardPtr(card);
            QTimer::singleShot(25, this, [this, cardPtr]() {
                if (m_trackedScroll && cardPtr) {
                    if (QWidget *w = m_trackedScroll->widget()) {
                        w->adjustSize();
                    }
                    m_trackedScroll->ensureWidgetVisible(cardPtr, 0, 16);
                }
            });
        }
    }
}

void AddDeviceDialog::populateAvailable() {
    clearLayout(m_availableLayout);

    const QList<DeviceConfig> tracked = m_deviceManager->trackedDevices();
    QSet<QString> trackedIds;
    QSet<QString> trackedUsbSources;
    for (const DeviceConfig &dc : tracked) {
        trackedIds.insert(dc.id);
        if (dc.provider == QLatin1String("usb_wired") &&
            dc.sourceId.compare(QLatin1String("manual"), Qt::CaseInsensitive) != 0) {
            trackedUsbSources.insert(dc.sourceId.toLower());
        }
    }

    QList<AvailableItem> items;
    QSet<QString> wirelessClaimedNames;

    // 1. Wireless devices (compx_17b, hid_template, upower)
    for (const DiscoveredDevice &dev : m_lastDiscovered) {
        if (dev.provider == QLatin1String("usb_wired")) {
            continue; // Covered cleanly by the complete USB/HID enumeration below
        }
        AvailableItem item;
        item.key = QStringLiteral("wireless:") + dev.id;
        item.id = dev.id;
        item.provider = dev.provider;
        item.sourceId = dev.sourceId;
        item.name = dev.defaultName;
        item.icon = dev.icon;
        item.defaultHubUrl = dev.defaultHubUrl;
        if (dev.provider == QLatin1String("upower")) {
            item.badgeText = QStringLiteral("Bluetooth / UPower");
        } else if (dev.provider == QLatin1String("win_power")) {
            item.badgeText = QStringLiteral("Bluetooth / Windows");
        } else if (dev.provider == QLatin1String("logitech_hidpp")) {
            item.badgeText = dev.sourceId.startsWith(QLatin1String("g435:"))
                                 ? QStringLiteral("Logitech G435")
                                 : QStringLiteral("Logitech HID++");
        } else if (dev.provider == QLatin1String("razer_hid")) {
            item.badgeText = QStringLiteral("Razer HID");
        } else if (dev.provider == QLatin1String("hyperx_hid")) {
            item.badgeText = QStringLiteral("HyperX HID");
        } else if (dev.provider == QLatin1String("steelseries_hid")) {
            item.badgeText = QStringLiteral("SteelSeries HID");
        } else if (dev.provider == QLatin1String("corsair_hid")) {
            item.badgeText = QStringLiteral("Corsair HID");
        } else if (dev.provider == QLatin1String("asus_rog_hid")) {
            item.badgeText = QStringLiteral("ASUS ROG HID");
        } else if (dev.provider == QLatin1String("glorious_egg_hid")) {
            item.badgeText = QStringLiteral("Glorious / Endgame Gear");
        } else if (dev.provider == QLatin1String("sony_hid")) {
            item.badgeText = QStringLiteral("Sony 2.4 GHz HID");
        } else if (dev.provider == QLatin1String("aurora_hid")) {
            item.badgeText = QStringLiteral("Aurora / WLmouse");
        } else if (dev.provider == QLatin1String("keychron_hid")) {
            item.badgeText = QStringLiteral("Keychron / Lemokey");
        } else if (dev.provider == QLatin1String("rongyuan_hid")) {
            item.badgeText = QStringLiteral("Akko / MonsGeek");
        } else if (dev.provider == QLatin1String("mchose_hid")) {
            item.badgeText = QStringLiteral("MCHOSE HID");
        } else {
            item.badgeText = QStringLiteral("Бездротовий HID");
        }
        if (dev.batteryPercent.has_value()) {
            item.secondaryBadge = QStringLiteral("%1%").arg(*dev.batteryPercent);
        }
        const QString host = WebHubLauncher::shortHostLabel(dev.defaultHubUrl);
        item.subtitle = !host.isEmpty()
                            ? QStringLiteral("Профіль %1 · хаб %2").arg(dev.provider, host)
                            : QStringLiteral("Профіль %1").arg(dev.provider);
        item.isWireless = true;
        item.alreadyAdded = trackedIds.contains(dev.id);
        item.permissionDenied = dev.permissionDenied;
        item.permissionHint = dev.permissionHint;
        items.append(item);
        wirelessClaimedNames.insert(dev.defaultName.toLower());
    }

    // 2. Complete USB & HID system devices (no manual VID:PID needed!)
    for (const SystemHardwareDevice &hw : m_lastHardware) {
        // Avoid duplicating a wireless mouse receiver in "All" tab if already listed with battery profile
        const bool isDuplicateWireless =
            (m_filter == DiscoverFilter::All) && wirelessClaimedNames.contains(hw.displayName.toLower());
        if (isDuplicateWireless) {
            continue;
        }

        AvailableItem item;
        item.key = QStringLiteral("usbhid:") + hw.vidPid;
        item.id = QStringLiteral("usb:") + hw.vidPid;
        item.provider = QStringLiteral("usb_wired");
        item.sourceId = hw.vidPid;
        item.name = hw.displayName;
        item.icon = hw.suggestedIcon;
        item.defaultHubUrl = hw.defaultHubUrl;
        item.badgeText = hw.busLabel;
        item.secondaryBadge = hw.vidPid;

        QStringList subParts;
        if (!hw.detailLabel.isEmpty()) {
            subParts.append(hw.detailLabel);
        }
        const QString host = WebHubLauncher::shortHostLabel(hw.defaultHubUrl);
        if (!host.isEmpty()) {
            subParts.append(QStringLiteral("хаб %1").arg(host));
        }
        item.subtitle = subParts.isEmpty()
                            ? QStringLiteral("Живий контроль підключення за USB/HID")
                            : subParts.join(QStringLiteral(" · "));
        item.isUsbHid = true;
        item.alreadyAdded = trackedIds.contains(item.id) || trackedUsbSources.contains(hw.vidPid.toLower());
        items.append(item);
    }

    // Filter by category and search text
    const QString query = m_searchEdit ? m_searchEdit->text().trimmed().toLower() : QString();
    QList<AvailableItem> visible;
    for (const AvailableItem &item : items) {
        if (m_filter == DiscoverFilter::Wireless && !item.isWireless) {
            continue;
        }
        if (m_filter == DiscoverFilter::UsbHid && !item.isUsbHid) {
            continue;
        }
        if (!query.isEmpty()) {
            const QString hay =
                (item.name + QLatin1Char(' ') + item.sourceId + QLatin1Char(' ') +
                 item.badgeText + QLatin1Char(' ') + item.subtitle)
                    .toLower();
            if (!hay.contains(query)) {
                continue;
            }
        }
        visible.append(item);
    }

    if (m_discoveryInFlight && visible.isEmpty()) {
        auto *loadingLbl = new QLabel(QStringLiteral("Сканування бездротових та USB/HID пристроїв…"), this);
        loadingLbl->setObjectName(QStringLiteral("sectionHint"));
        loadingLbl->setContentsMargins(6, 12, 6, 12);
        m_availableLayout->addWidget(loadingLbl);
        return;
    }

    if (visible.isEmpty()) {
        auto *emptyCard = new QFrame(this);
        emptyCard->setObjectName(QStringLiteral("subtleCard"));
        auto *ev = new QVBoxLayout(emptyCard);
        ev->setContentsMargins(20, 20, 20, 20);
        auto *lbl = new QLabel(
            query.isEmpty()
                ? QStringLiteral("У цій категорії пристроїв не знайдено. Натисніть «Оновити список» або додайте пристрій вручну нижче.")
                : QStringLiteral("За запитом «%1» нічого не знайдено.").arg(m_searchEdit->text().trimmed()),
            emptyCard);
        lbl->setObjectName(QStringLiteral("cardSubtitle"));
        lbl->setWordWrap(true);
        ev->addWidget(lbl);
        m_availableLayout->addWidget(emptyCard);
        return;
    }

    for (const AvailableItem &item : visible) {
        const bool isConfiguring = (m_configuringAvailableKey == item.key) && !item.alreadyAdded;

        auto *card = new QFrame(this);
        card->setObjectName(QStringLiteral("deviceCard"));
        auto *cardVBox = new QVBoxLayout(card);
        cardVBox->setContentsMargins(14, 10, 14, 10);
        cardVBox->setSpacing(9);

        auto *topRow = new QHBoxLayout();
        topRow->setSpacing(12);
        topRow->addWidget(createDeviceIconBadge(item.icon, m_dialogIsLight, card), 0, Qt::AlignVCenter);

        auto *infoCol = new QVBoxLayout();
        infoCol->setSpacing(3);

        auto *nameRow = new QHBoxLayout();
        nameRow->setSpacing(7);
        auto *nameLbl = new QLabel(item.name, card);
        nameLbl->setObjectName(QStringLiteral("cardTitle"));
        nameRow->addWidget(nameLbl);
        nameRow->addWidget(createPill(item.badgeText, QStringLiteral("neutral"), card));
        if (!item.secondaryBadge.isEmpty()) {
            nameRow->addWidget(createPill(
                item.secondaryBadge,
                item.isWireless ? QStringLiteral("positive") : QStringLiteral("neutral"),
                card));
        }
        nameRow->addStretch();
        infoCol->addLayout(nameRow);

        auto *subLbl = new QLabel(item.subtitle, card);
        subLbl->setObjectName(QStringLiteral("cardSubtitle"));
        infoCol->addWidget(subLbl);

        topRow->addLayout(infoCol, 1);

        if (item.alreadyAdded) {
            topRow->addWidget(createPill(QStringLiteral("Додано"), QStringLiteral("positive"), card),
                              0, Qt::AlignVCenter);
        } else if (item.permissionDenied) {
#ifdef Q_OS_WIN
            topRow->addWidget(createPill(QStringLiteral("Немає доступу"), QStringLiteral("warning"), card),
                              0, Qt::AlignVCenter);
#else
            topRow->addWidget(createPill(QStringLiteral("Потрібен udev"), QStringLiteral("warning"), card),
                              0, Qt::AlignVCenter);
#endif
        } else {
            auto *addBtn = new QPushButton(
                isConfiguring ? QStringLiteral("Скасувати") : QStringLiteral("Додати"), card);
            addBtn->setObjectName(isConfiguring ? QStringLiteral("secondaryBtn") : QStringLiteral("primaryBtn"));
            addBtn->setCursor(Qt::PointingHandCursor);
            const QString itemKey = item.key;
            connect(addBtn, &QPushButton::clicked, this, [this, itemKey, isConfiguring]() {
                m_configuringAvailableKey = isConfiguring ? QString() : itemKey;
                populateAvailable();
            });
            topRow->addWidget(addBtn, 0, Qt::AlignVCenter);
        }

        cardVBox->addLayout(topRow);

        if (item.permissionDenied && !item.permissionHint.isEmpty()) {
            auto *warn = new QLabel(
#ifdef Q_OS_WIN
                item.permissionHint,
#else
                QStringLiteral("Немає прав доступу до /dev/hidraw. Додайте udev-правило:\n%1")
                    .arg(item.permissionHint),
#endif
                card);
            warn->setObjectName(QStringLiteral("warnText"));
            warn->setWordWrap(true);
            warn->setTextInteractionFlags(Qt::TextSelectableByMouse);
            cardVBox->addWidget(warn);
        }

        // Inline setup drawer when clicking "Додати" on an available device
        if (isConfiguring) {
            cardVBox->addWidget(createDivider(card));

            auto *formGrid = new QGridLayout();
            formGrid->setHorizontalSpacing(10);
            formGrid->setVerticalSpacing(8);

            auto *lblName = new QLabel(QStringLiteral("Назва на віджеті"), card);
            lblName->setObjectName(QStringLiteral("fieldLabel"));
            auto *nameEdit = new QLineEdit(item.name, card);

            auto *lblIcon = new QLabel(QStringLiteral("Іконка"), card);
            lblIcon->setObjectName(QStringLiteral("fieldLabel"));
            auto *iconCombo = createIconCombo(item.icon, m_dialogIsLight, card);

            auto *lblHub = new QLabel(QStringLiteral("Веб-хаб (Chrome, необов'язково)"), card);
            lblHub->setObjectName(QStringLiteral("fieldLabel"));
            auto *hubEdit = new QLineEdit(item.defaultHubUrl, card);
            hubEdit->setPlaceholderText(QStringLiteral("https://... — відкриватиметься у Chrome при кліку"));

            formGrid->addWidget(lblName, 0, 0);
            formGrid->addWidget(lblIcon, 0, 1);
            formGrid->addWidget(nameEdit, 1, 0);
            formGrid->addWidget(iconCombo, 1, 1);
            formGrid->addWidget(lblHub, 2, 0, 1, 2);
            formGrid->addWidget(hubEdit, 3, 0, 1, 2);
            formGrid->setColumnStretch(0, 2);
            formGrid->setColumnStretch(1, 1);
            cardVBox->addLayout(formGrid);

            auto *errLbl = new QLabel(card);
            errLbl->setObjectName(QStringLiteral("warnText"));
            errLbl->setVisible(false);
            cardVBox->addWidget(errLbl);

            auto *confirmRow = new QHBoxLayout();
            confirmRow->addStretch();
            auto *confirmBtn = new QPushButton(QStringLiteral("Додати у віджет"), card);
            confirmBtn->setObjectName(QStringLiteral("primaryBtn"));
            confirmBtn->setCursor(Qt::PointingHandCursor);
            connect(confirmBtn, &QPushButton::clicked, this, [this, item, nameEdit, iconCombo, hubEdit, errLbl]() {
                errLbl->setVisible(false);
                const QString rawUrl = hubEdit->text().trimmed();
                QString normalizedUrl;
                if (!rawUrl.isEmpty()) {
                    normalizedUrl = WebHubLauncher::normalizeHubUrl(rawUrl);
                    if (normalizedUrl.isEmpty()) {
                        errLbl->setText(QStringLiteral("Некоректний URL (використовуйте http:// або https://)."));
                        errLbl->setVisible(true);
                        return;
                    }
                }
                DeviceConfig cfg;
                cfg.id = item.id;
                cfg.provider = item.provider;
                cfg.sourceId = item.sourceId;
                cfg.displayName = nameEdit->text().trimmed().isEmpty() ? item.name : nameEdit->text().trimmed();
                cfg.icon = static_cast<IconType>(iconCombo->currentData().toInt());
                cfg.hubUrl = normalizedUrl;

                if (m_deviceManager->addDevice(cfg)) {
                    m_configuringAvailableKey.clear();
                    updateTabCounters();
                    populateTracked();
                    populateAvailable();
                }
            });
            confirmRow->addWidget(confirmBtn);
            cardVBox->addLayout(confirmRow);
        }

        m_availableLayout->addWidget(card);
        if (isConfiguring && m_availableScroll) {
            QPointer<QFrame> cardPtr(card);
            QTimer::singleShot(25, this, [this, cardPtr]() {
                if (m_availableScroll && cardPtr) {
                    if (QWidget *w = m_availableScroll->widget()) {
                        w->adjustSize();
                    }
                    m_availableScroll->ensureWidgetVisible(cardPtr, 0, 16);
                }
            });
        }
    }
}

void AddDeviceDialog::buildAppearancePage(QWidget *parent) {
    auto *pageOuter = new QVBoxLayout(parent);
    pageOuter->setContentsMargins(20, 14, 20, 12);
    pageOuter->setSpacing(0);

    auto *scroll = new QScrollArea(parent);
    scroll->setObjectName(QStringLiteral("cleanScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFrameShape(QFrame::NoFrame);

    auto *container = new QWidget(scroll);
    container->setObjectName(QStringLiteral("scrollContent"));
    auto *vbox = new QVBoxLayout(container);
    vbox->setContentsMargins(0, 2, 4, 4);
    vbox->setSpacing(10);
    vbox->setAlignment(Qt::AlignTop);

    // 1. Live preview strip
    m_previewWidget = new AppearancePreviewWidget(m_deviceManager, m_themeEngine, container);
    vbox->addWidget(m_previewWidget);

    // 2. Glass material card (Liquid Glass vs Classic + Refraction + Density)
    auto *glassCard = new QFrame(container);
    glassCard->setObjectName(QStringLiteral("deviceCard"));
    auto *glassVBox = new QVBoxLayout(glassCard);
    glassVBox->setContentsMargins(14, 10, 14, 11);
    glassVBox->setSpacing(9);

    auto *glassHdrRow = new QHBoxLayout();
    glassHdrRow->setSpacing(8);
    auto *glassTitle = new QLabel(QStringLiteral("Матеріал скла"), glassCard);
    glassTitle->setObjectName(QStringLiteral("cardTitle"));
    glassHdrRow->addWidget(glassTitle);
    glassHdrRow->addStretch();

    const QList<QPair<QString, QString>> glassStyles = {
        {QStringLiteral("liquid"),  QStringLiteral("Liquid Glass")},
        {QStringLiteral("classic"), QStringLiteral("Класичне")},
    };
    for (const auto &[key, label] : glassStyles) {
        auto *btn = new QPushButton(label, glassCard);
        btn->setObjectName(QStringLiteral("filterChip"));
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, key]() {
            AppearanceConfig cfg = m_deviceManager->appearance();
            cfg.glassStyle = key;
            updateAppearance(cfg);
        });
        m_glassStyleButtons.insert(key, btn);
        glassHdrRow->addWidget(btn);
    }
    glassVBox->addLayout(glassHdrRow);

    // Refraction slider row (active in Liquid Glass mode)
    m_refractionRowWidget = new QWidget(glassCard);
    auto *refrLay = new QHBoxLayout(m_refractionRowWidget);
    refrLay->setContentsMargins(0, 0, 0, 0);
    refrLay->setSpacing(12);

    auto *refrTitle = new QLabel(QStringLiteral("Заломлення"), m_refractionRowWidget);
    refrTitle->setObjectName(QStringLiteral("fieldLabel"));
    refrTitle->setFixedWidth(104);
    m_refractionSlider = new QSlider(Qt::Horizontal, m_refractionRowWidget);
    m_refractionSlider->setRange(0, 100);
    m_refractionSlider->setSingleStep(5);
    m_refractionSlider->setPageStep(10);
    m_refractionSlider->setCursor(Qt::PointingHandCursor);
    m_refractionValueLabel = createPill(QStringLiteral("65%"), QStringLiteral("neutral"), m_refractionRowWidget);
    m_refractionValueLabel->setMinimumWidth(42);
    m_refractionValueLabel->setAlignment(Qt::AlignCenter);

    connect(m_refractionSlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_syncingAppearance) {
            return;
        }
        if (m_refractionValueLabel) {
            m_refractionValueLabel->setText(QStringLiteral("%1%").arg(val));
        }
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.refraction = val / 100.0;
        updateAppearance(cfg);
    });

    refrLay->addWidget(refrTitle);
    refrLay->addWidget(m_refractionSlider, 1);
    refrLay->addWidget(m_refractionValueLabel);
    glassVBox->addWidget(m_refractionRowWidget);

    // Glass opacity slider row
    auto *opLay = new QHBoxLayout();
    opLay->setSpacing(12);
    auto *opTitle = new QLabel(QStringLiteral("Щільність скла"), glassCard);
    opTitle->setObjectName(QStringLiteral("fieldLabel"));
    opTitle->setFixedWidth(104);
    m_opacitySlider = new QSlider(Qt::Horizontal, glassCard);
    m_opacitySlider->setRange(15, 90);
    m_opacitySlider->setSingleStep(2);
    m_opacitySlider->setPageStep(5);
    m_opacitySlider->setCursor(Qt::PointingHandCursor);
    m_opacityValueLabel = createPill(QStringLiteral("60%"), QStringLiteral("neutral"), glassCard);
    m_opacityValueLabel->setMinimumWidth(42);
    m_opacityValueLabel->setAlignment(Qt::AlignCenter);

    connect(m_opacitySlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_syncingAppearance) {
            return;
        }
        if (m_opacityValueLabel) {
            m_opacityValueLabel->setText(QStringLiteral("%1%").arg(val));
        }
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.glassOpacity = val / 100.0;
        updateAppearance(cfg);
    });

    opLay->addWidget(opTitle);
    opLay->addWidget(m_opacitySlider, 1);
    opLay->addWidget(m_opacityValueLabel);
    glassVBox->addLayout(opLay);
    vbox->addWidget(glassCard);

    // 2b. Layout, scale & position lock card
    auto *layoutCard = new QFrame(container);
    layoutCard->setObjectName(QStringLiteral("deviceCard"));
    auto *layoutVBox = new QVBoxLayout(layoutCard);
    layoutVBox->setContentsMargins(14, 10, 14, 11);
    layoutVBox->setSpacing(9);

    auto *layoutHdrRow = new QHBoxLayout();
    layoutHdrRow->setSpacing(6);
    auto *layoutTitle = new QLabel(QStringLiteral("Макет і розмір"), layoutCard);
    layoutTitle->setObjectName(QStringLiteral("cardTitle"));
    layoutHdrRow->addWidget(layoutTitle);
    layoutHdrRow->addStretch();

    const QList<QPair<QString, QString>> layoutModes = {
        {QStringLiteral("horizontal"), QStringLiteral("Горизонтальний")},
        {QStringLiteral("vertical"),   QStringLiteral("Вертикальний")},
        {QStringLiteral("grid"),       QStringLiteral("Сітка 2×N")},
    };
    for (const auto &[key, label] : layoutModes) {
        auto *btn = new QPushButton(label, layoutCard);
        btn->setObjectName(QStringLiteral("filterChip"));
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, key]() {
            AppearanceConfig cfg = m_deviceManager->appearance();
            cfg.layoutMode = key;
            updateAppearance(cfg);
        });
        m_layoutModeButtons.insert(key, btn);
        layoutHdrRow->addWidget(btn);
    }
    layoutVBox->addLayout(layoutHdrRow);

    auto *scaleLay = new QHBoxLayout();
    scaleLay->setSpacing(12);
    auto *scaleTitle = new QLabel(QStringLiteral("Масштаб"), layoutCard);
    scaleTitle->setObjectName(QStringLiteral("fieldLabel"));
    scaleTitle->setFixedWidth(104);
    m_scaleSlider = new QSlider(Qt::Horizontal, layoutCard);
    m_scaleSlider->setRange(80, 140);
    m_scaleSlider->setSingleStep(5);
    m_scaleSlider->setPageStep(10);
    m_scaleSlider->setCursor(Qt::PointingHandCursor);
    m_scaleValueLabel = createPill(QStringLiteral("100%"), QStringLiteral("neutral"), layoutCard);
    m_scaleValueLabel->setMinimumWidth(46);
    m_scaleValueLabel->setAlignment(Qt::AlignCenter);

    connect(m_scaleSlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_syncingAppearance) {
            return;
        }
        if (m_scaleValueLabel) {
            m_scaleValueLabel->setText(QStringLiteral("%1%").arg(val));
        }
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.widgetScale = val / 100.0;
        updateAppearance(cfg);
    });

    scaleLay->addWidget(scaleTitle);
    scaleLay->addWidget(m_scaleSlider, 1);
    scaleLay->addWidget(m_scaleValueLabel);
    layoutVBox->addLayout(scaleLay);

    auto *lockLay = new QHBoxLayout();
    lockLay->setSpacing(10);
    auto *lockTitle = new QLabel(QStringLiteral("Позиція віджета"), layoutCard);
    lockTitle->setObjectName(QStringLiteral("fieldLabel"));
    auto *lockHint = new QLabel(QStringLiteral("Кліки по веб-хабах лишаються активними"), layoutCard);
    lockHint->setObjectName(QStringLiteral("cardSubtitle"));
    m_lockPositionBtn = new QPushButton(QStringLiteral("Вільно перетягується"), layoutCard);
    m_lockPositionBtn->setObjectName(QStringLiteral("filterChip"));
    m_lockPositionBtn->setCheckable(true);
    m_lockPositionBtn->setCursor(Qt::PointingHandCursor);
    connect(m_lockPositionBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (m_syncingAppearance || !m_deviceManager) {
            return;
        }
        m_deviceManager->setLockPosition(checked);
    });
    lockLay->addWidget(lockTitle);
    lockLay->addWidget(lockHint, 1);
    lockLay->addWidget(m_lockPositionBtn);
    layoutVBox->addLayout(lockLay);
    vbox->addWidget(layoutCard);

    // 2c. System tray live % indicator card
    auto *trayCard = new QFrame(container);
    trayCard->setObjectName(QStringLiteral("deviceCard"));
    auto *trayVBox = new QVBoxLayout(trayCard);
    trayVBox->setContentsMargins(14, 10, 14, 11);
    trayVBox->setSpacing(9);

    auto *trayHdrRow = new QHBoxLayout();
    trayHdrRow->setSpacing(6);
    auto *trayTitle = new QLabel(QStringLiteral("Іконка в треї"), trayCard);
    trayTitle->setObjectName(QStringLiteral("cardTitle"));
    trayHdrRow->addWidget(trayTitle);
    trayHdrRow->addStretch();

    const QList<QPair<QString, QString>> trayModes = {
        {QStringLiteral("default"), QStringLiteral("Стандартна")},
        {QStringLiteral("lowest"),  QStringLiteral("Найменший заряд")},
        {QStringLiteral("device"),  QStringLiteral("Обраний девайс")},
    };
    for (const auto &[key, label] : trayModes) {
        auto *btn = new QPushButton(label, trayCard);
        btn->setObjectName(QStringLiteral("filterChip"));
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, key]() {
            if (!m_deviceManager || m_syncingAppearance) {
                return;
            }
            QString devId = m_deviceManager->trayDeviceId();
            if (key == QLatin1String("device") && devId.isEmpty() && m_trayDeviceCombo && m_trayDeviceCombo->count() > 0) {
                devId = m_trayDeviceCombo->currentData().toString();
            }
            m_deviceManager->setTrayIconConfig(key, devId);
            syncAppearanceControls();
        });
        m_trayIconModeButtons.insert(key, btn);
        trayHdrRow->addWidget(btn);
    }
    trayVBox->addLayout(trayHdrRow);

    m_trayDeviceRow = new QWidget(trayCard);
    auto *trayDevLay = new QHBoxLayout(m_trayDeviceRow);
    trayDevLay->setContentsMargins(0, 0, 0, 0);
    trayDevLay->setSpacing(10);
    auto *trayDevLbl = new QLabel(QStringLiteral("Показувати заряд"), m_trayDeviceRow);
    trayDevLbl->setObjectName(QStringLiteral("fieldLabel"));
    m_trayDeviceCombo = new QComboBox(m_trayDeviceRow);
    m_trayDeviceCombo->setCursor(Qt::PointingHandCursor);
    connect(m_trayDeviceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_syncingAppearance || !m_deviceManager || index < 0) {
            return;
        }
        const QString devId = m_trayDeviceCombo->itemData(index).toString();
        if (!devId.isEmpty()) {
            m_deviceManager->setTrayIconConfig(QStringLiteral("device"), devId);
        }
    });
    trayDevLay->addWidget(trayDevLbl);
    trayDevLay->addWidget(m_trayDeviceCombo, 1);
    trayVBox->addWidget(m_trayDeviceRow);

    auto *trayHint = new QLabel(
        QStringLiteral("Кільце з відсотком заряду в системному треї · колір залежить від рівня й зарядки"),
        trayCard);
    trayHint->setObjectName(QStringLiteral("cardSubtitle"));
    trayHint->setWordWrap(true);
    trayVBox->addWidget(trayHint);

    vbox->addWidget(trayCard);

    // 3. Theme card (System / Wallpaper / Dark / Light)
    auto *themeCard = new QFrame(container);
    themeCard->setObjectName(QStringLiteral("deviceCard"));
    auto *themeLay = new QVBoxLayout(themeCard);
    themeLay->setContentsMargins(14, 10, 14, 10);
    themeLay->setSpacing(7);

    auto *themeHdrRow = new QHBoxLayout();
    auto *themeTitle = new QLabel(QStringLiteral("Тема оформлення"), themeCard);
    themeTitle->setObjectName(QStringLiteral("cardTitle"));
    auto *refreshEnvBtn = new QPushButton(QStringLiteral("Оновити зі шпалер / системи"), themeCard);
    refreshEnvBtn->setObjectName(QStringLiteral("ghostBtn"));
    refreshEnvBtn->setCursor(Qt::PointingHandCursor);
    connect(refreshEnvBtn, &QPushButton::clicked, this, [this]() {
        if (m_themeEngine) {
            m_themeEngine->refreshFromEnvironment();
        }
    });
    themeHdrRow->addWidget(themeTitle);
    themeHdrRow->addStretch();
    themeHdrRow->addWidget(refreshEnvBtn);
    themeLay->addLayout(themeHdrRow);

    auto *themeBtnRow = new QHBoxLayout();
    themeBtnRow->setSpacing(6);
    const QList<QPair<QString, QString>> themeChoices = {
        {QStringLiteral("system"),    QStringLiteral("Система")},
        {QStringLiteral("wallpaper"), QStringLiteral("Під шпалери")},
        {QStringLiteral("dark"),      QStringLiteral("Темна")},
        {QStringLiteral("light"),     QStringLiteral("Світла")},
    };
    for (const auto &[key, label] : themeChoices) {
        auto *btn = new QPushButton(label, themeCard);
        btn->setObjectName(QStringLiteral("filterChip"));
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, key]() {
            AppearanceConfig cfg = m_deviceManager->appearance();
            cfg.themeMode = key;
            if (key == QLatin1String("wallpaper") && cfg.gradientSource == QLatin1String("preset")) {
                cfg.gradientSource = QStringLiteral("wallpaper");
            }
            updateAppearance(cfg);
        });
        m_themeButtons.insert(key, btn);
        themeBtnRow->addWidget(btn);
    }
    themeBtnRow->addStretch();
    themeLay->addLayout(themeBtnRow);

    m_themeStatusLabel = new QLabel(themeCard);
    m_themeStatusLabel->setObjectName(QStringLiteral("cardSubtitle"));
    m_themeStatusLabel->setWordWrap(true);
    themeLay->addWidget(m_themeStatusLabel);
    vbox->addWidget(themeCard);

    // 4. Gradient border card
    auto *borderCard = new QFrame(container);
    borderCard->setObjectName(QStringLiteral("deviceCard"));
    auto *borderLay = new QVBoxLayout(borderCard);
    borderLay->setContentsMargins(14, 10, 14, 10);
    borderLay->setSpacing(8);

    auto *borderTitle = new QLabel(QStringLiteral("Градієнтна обводка"), borderCard);
    borderTitle->setObjectName(QStringLiteral("cardTitle"));
    borderLay->addWidget(borderTitle);

    // Intensity row
    auto *styleRow = new QHBoxLayout();
    styleRow->setSpacing(6);
    auto *styleLbl = new QLabel(QStringLiteral("Стиль:"), borderCard);
    styleLbl->setObjectName(QStringLiteral("fieldLabel"));
    styleLbl->setFixedWidth(68);
    styleRow->addWidget(styleLbl);
    const QList<QPair<QString, QString>> borderStyles = {
        {QStringLiteral("off"),    QStringLiteral("Вимкнено")},
        {QStringLiteral("subtle"), QStringLiteral("Тонка")},
        {QStringLiteral("vivid"),  QStringLiteral("Яскрава")},
    };
    for (const auto &[key, label] : borderStyles) {
        auto *btn = new QPushButton(label, borderCard);
        btn->setObjectName(QStringLiteral("filterChip"));
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, key]() {
            AppearanceConfig cfg = m_deviceManager->appearance();
            cfg.borderStyle = key;
            updateAppearance(cfg);
        });
        m_borderStyleButtons.insert(key, btn);
        styleRow->addWidget(btn);
    }
    styleRow->addStretch();
    borderLay->addLayout(styleRow);

    // Source row
    auto *srcRow = new QHBoxLayout();
    srcRow->setSpacing(6);
    auto *srcLbl = new QLabel(QStringLiteral("Колір:"), borderCard);
    srcLbl->setObjectName(QStringLiteral("fieldLabel"));
    srcLbl->setFixedWidth(68);
    srcRow->addWidget(srcLbl);
    const QList<QPair<QString, QString>> gradSources = {
        {QStringLiteral("preset"),    QStringLiteral("Пресет")},
        {QStringLiteral("wallpaper"), QStringLiteral("Зі шпалер")},
        {QStringLiteral("system"),    QStringLiteral("Система")},
        {QStringLiteral("custom"),    QStringLiteral("Свої")},
    };
    for (const auto &[key, label] : gradSources) {
        auto *btn = new QPushButton(label, borderCard);
        btn->setObjectName(QStringLiteral("filterChip"));
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, key]() {
            AppearanceConfig cfg = m_deviceManager->appearance();
            cfg.gradientSource = key;
            if (cfg.borderStyle == QLatin1String("off")) {
                cfg.borderStyle = QStringLiteral("subtle");
            }
            updateAppearance(cfg);
        });
        m_gradientSourceButtons.insert(key, btn);
        srcRow->addWidget(btn);
    }
    srcRow->addStretch();
    borderLay->addLayout(srcRow);

    // Preset swatches grid
    m_presetSection = new QWidget(borderCard);
    auto *presetGrid = new QGridLayout(m_presetSection);
    presetGrid->setContentsMargins(0, 2, 0, 0);
    presetGrid->setHorizontalSpacing(8);
    presetGrid->setVerticalSpacing(8);
    const QList<GradientPresetInfo> presets = ThemeEngine::presets();
    for (int i = 0; i < presets.size(); ++i) {
        const auto &pr = presets[i];
        auto *btn = new QPushButton(pr.label, m_presetSection);
        btn->setObjectName(QStringLiteral("presetBtn"));
        btn->setCheckable(true);
        btn->setIcon(makeGradientDotIcon(pr.color1, pr.color2));
        btn->setIconSize(QSize(14, 14));
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, id = pr.id]() {
            AppearanceConfig cfg = m_deviceManager->appearance();
            cfg.gradientSource = QStringLiteral("preset");
            cfg.gradientPreset = id;
            if (cfg.borderStyle == QLatin1String("off")) {
                cfg.borderStyle = QStringLiteral("subtle");
            }
            updateAppearance(cfg);
        });
        m_presetButtons.insert(pr.id, btn);
        presetGrid->addWidget(btn, i / 4, i % 4);
    }
    borderLay->addWidget(m_presetSection);

    // Custom color pickers
    m_customColorSection = new QWidget(borderCard);
    auto *customRow = new QHBoxLayout(m_customColorSection);
    customRow->setContentsMargins(0, 2, 0, 0);
    customRow->setSpacing(10);
    m_customColor1Btn = new QPushButton(m_customColorSection);
    m_customColor1Btn->setObjectName(QStringLiteral("secondaryBtn"));
    m_customColor1Btn->setIconSize(QSize(14, 14));
    m_customColor1Btn->setCursor(Qt::PointingHandCursor);
    connect(m_customColor1Btn, &QPushButton::clicked, this, [this]() {
        AppearanceConfig cfg = m_deviceManager->appearance();
        const QColor chosen = QColorDialog::getColor(QColor(cfg.customColor1), this, QStringLiteral("Колір 1 градієнта"));
        if (chosen.isValid()) {
            cfg.customColor1 = chosen.name(QColor::HexRgb).toLower();
            cfg.gradientSource = QStringLiteral("custom");
            updateAppearance(cfg);
        }
    });

    m_customColor2Btn = new QPushButton(m_customColorSection);
    m_customColor2Btn->setObjectName(QStringLiteral("secondaryBtn"));
    m_customColor2Btn->setIconSize(QSize(14, 14));
    m_customColor2Btn->setCursor(Qt::PointingHandCursor);
    connect(m_customColor2Btn, &QPushButton::clicked, this, [this]() {
        AppearanceConfig cfg = m_deviceManager->appearance();
        const QColor chosen = QColorDialog::getColor(QColor(cfg.customColor2), this, QStringLiteral("Колір 2 градієнта"));
        if (chosen.isValid()) {
            cfg.customColor2 = chosen.name(QColor::HexRgb).toLower();
            cfg.gradientSource = QStringLiteral("custom");
            updateAppearance(cfg);
        }
    });
    customRow->addWidget(m_customColor1Btn);
    customRow->addWidget(m_customColor2Btn);
    customRow->addStretch();
    borderLay->addWidget(m_customColorSection);

    // Wallpaper extracted colors preview row
    m_wallpaperInfoSection = new QWidget(borderCard);
    auto *wpRow = new QHBoxLayout(m_wallpaperInfoSection);
    wpRow->setContentsMargins(0, 2, 0, 0);
    wpRow->setSpacing(8);
    m_wallpaperSwatch1 = new QLabel(m_wallpaperInfoSection);
    m_wallpaperSwatch1->setFixedSize(16, 16);
    m_wallpaperSwatch2 = new QLabel(m_wallpaperInfoSection);
    m_wallpaperSwatch2->setFixedSize(16, 16);
    m_wallpaperMetaLabel = new QLabel(m_wallpaperInfoSection);
    m_wallpaperMetaLabel->setObjectName(QStringLiteral("cardSubtitle"));
    m_wallpaperMetaLabel->setWordWrap(true);
    wpRow->addWidget(m_wallpaperSwatch1);
    wpRow->addWidget(m_wallpaperSwatch2);
    wpRow->addWidget(m_wallpaperMetaLabel, 1);
    borderLay->addWidget(m_wallpaperInfoSection);

    vbox->addWidget(borderCard);

    scroll->setWidget(container);
    pageOuter->addWidget(scroll, 1);
}

void AddDeviceDialog::updateAppearance(const AppearanceConfig &cfg) {
    if (!m_deviceManager) {
        return;
    }
    m_deviceManager->setAppearance(cfg);
    if (m_themeEngine) {
        m_themeEngine->setAppearance(cfg);
    }
    syncAppearanceControls();
    if (m_previewWidget) {
        m_previewWidget->update();
    }
}

void AddDeviceDialog::syncAppearanceControls() {
    if (!m_deviceManager) {
        return;
    }
    m_syncingAppearance = true;
    const AppearanceConfig cfg = m_deviceManager->appearance();

    for (auto it = m_themeButtons.begin(); it != m_themeButtons.end(); ++it) {
        it.value()->setChecked(it.key() == cfg.themeMode);
    }
    for (auto it = m_glassStyleButtons.begin(); it != m_glassStyleButtons.end(); ++it) {
        it.value()->setChecked(it.key() == cfg.glassStyle);
    }
    for (auto it = m_layoutModeButtons.begin(); it != m_layoutModeButtons.end(); ++it) {
        it.value()->setChecked(it.key() == cfg.layoutMode);
    }
    for (auto it = m_borderStyleButtons.begin(); it != m_borderStyleButtons.end(); ++it) {
        it.value()->setChecked(it.key() == cfg.borderStyle);
    }
    for (auto it = m_gradientSourceButtons.begin(); it != m_gradientSourceButtons.end(); ++it) {
        it.value()->setChecked(it.key() == cfg.gradientSource);
    }
    for (auto it = m_presetButtons.begin(); it != m_presetButtons.end(); ++it) {
        it.value()->setChecked(it.key() == cfg.gradientPreset);
    }

    const bool borderOn = (cfg.borderStyle != QLatin1String("off"));
    if (m_presetSection) {
        m_presetSection->setVisible(borderOn && cfg.gradientSource == QLatin1String("preset"));
    }
    if (m_customColorSection) {
        m_customColorSection->setVisible(borderOn && cfg.gradientSource == QLatin1String("custom"));
    }
    if (m_wallpaperInfoSection) {
        const bool showWp = borderOn && (cfg.gradientSource == QLatin1String("wallpaper") ||
                                         cfg.gradientSource == QLatin1String("system"));
        m_wallpaperInfoSection->setVisible(showWp);
    }

    if (m_customColor1Btn) {
        m_customColor1Btn->setText(QStringLiteral("Колір 1 · %1").arg(cfg.customColor1.toUpper()));
        m_customColor1Btn->setIcon(makeSolidDotIcon(QColor(cfg.customColor1)));
    }
    if (m_customColor2Btn) {
        m_customColor2Btn->setText(QStringLiteral("Колір 2 · %1").arg(cfg.customColor2.toUpper()));
        m_customColor2Btn->setIcon(makeSolidDotIcon(QColor(cfg.customColor2)));
    }

    if (m_themeEngine) {
        const QString modeText = m_themeEngine->isLight() ? QStringLiteral("Світла") : QStringLiteral("Темна");
        if (m_themeStatusLabel) {
            if (cfg.themeMode == QLatin1String("wallpaper")) {
                if (m_themeEngine->hasWallpaper()) {
                    m_themeStatusLabel->setText(
                        QStringLiteral("Шпалери: %1 → підібрано: %2 тема")
                            .arg(m_themeEngine->wallpaperFileName(), modeText.toLower()));
                } else if (m_themeEngine->isLiveWallpaper()) {
                    m_themeStatusLabel->setText(
                        QStringLiteral("Живі шпалери (%1) — використано системну тему (%2)")
                            .arg(m_themeEngine->wallpaperFileName(), modeText.toLower()));
                } else {
                    m_themeStatusLabel->setText(
                        QStringLiteral("Шпалери не знайдено — використано системну тему (%1)").arg(modeText.toLower()));
                }
            } else if (cfg.themeMode == QLatin1String("system")) {
#ifdef Q_OS_WIN
                m_themeStatusLabel->setText(
                    QStringLiteral("Автоматично підлаштовується під Windows · зараз: %1").arg(modeText.toLower()));
#else
                m_themeStatusLabel->setText(
                    QStringLiteral("Автоматично підлаштовується під KDE · зараз: %1").arg(modeText.toLower()));
#endif
            } else {
                m_themeStatusLabel->setText(
                    QStringLiteral("Зафіксовано: %1 тема (незалежно від системи й шпалер)").arg(modeText.toLower()));
            }
        }

        if (m_wallpaperSwatch1 && m_wallpaperSwatch2 && m_wallpaperMetaLabel) {
            const bool isSys = (cfg.gradientSource == QLatin1String("system"));
            const QColor c1 = isSys ? m_themeEngine->systemAccent1() : m_themeEngine->wallpaperColor1();
            const QColor c2 = isSys ? m_themeEngine->systemAccent2() : m_themeEngine->wallpaperColor2();
            const QString dotStyle = QStringLiteral("border-radius: 8px; border: 1px solid rgba(128,128,128,90); background-color: %1;");
            m_wallpaperSwatch1->setStyleSheet(dotStyle.arg(c1.name(QColor::HexRgb)));
            m_wallpaperSwatch2->setStyleSheet(dotStyle.arg(c2.name(QColor::HexRgb)));
            if (isSys) {
#ifdef Q_OS_WIN
                m_wallpaperMetaLabel->setText(
                    QStringLiteral("Системний акцент Windows: %1 → %2")
                        .arg(c1.name(QColor::HexRgb).toUpper(), c2.name(QColor::HexRgb).toUpper()));
#else
                m_wallpaperMetaLabel->setText(
                    QStringLiteral("Системний акцент KDE: %1 → %2")
                        .arg(c1.name(QColor::HexRgb).toUpper(), c2.name(QColor::HexRgb).toUpper()));
#endif
            } else if (m_themeEngine->hasWallpaper()) {
                m_wallpaperMetaLabel->setText(
                    QStringLiteral("Із шпалер (%1): %2 → %3")
                        .arg(m_themeEngine->wallpaperFileName(),
                             c1.name(QColor::HexRgb).toUpper(),
                             c2.name(QColor::HexRgb).toUpper()));
            } else if (m_themeEngine->isLiveWallpaper()) {
                m_wallpaperMetaLabel->setText(
                    QStringLiteral("Живі шпалери (%1): скло прозоре поверх анімації")
                        .arg(m_themeEngine->wallpaperFileName()));
            } else {
                m_wallpaperMetaLabel->setText(QStringLiteral("Не вдалося прочитати фото робочого столу"));
            }
        }
    }

    const bool isLiquid = (cfg.glassStyle == QLatin1String("liquid"));
    if (m_refractionRowWidget) {
        m_refractionRowWidget->setVisible(isLiquid);
    }
    const int refrPct = std::clamp(static_cast<int>(std::lround(cfg.refraction * 100.0)), 0, 100);
    if (m_refractionSlider) {
        m_refractionSlider->setValue(refrPct);
    }
    if (m_refractionValueLabel) {
        m_refractionValueLabel->setText(QStringLiteral("%1%").arg(refrPct));
    }

    const int pct = std::clamp(static_cast<int>(std::lround(cfg.glassOpacity * 100.0)), 15, 90);
    if (m_opacitySlider) {
        m_opacitySlider->setValue(pct);
    }
    if (m_opacityValueLabel) {
        m_opacityValueLabel->setText(QStringLiteral("%1%").arg(pct));
    }

    const int scalePct = std::clamp(static_cast<int>(std::lround(cfg.widgetScale * 100.0)), 80, 140);
    if (m_scaleSlider) {
        m_scaleSlider->setValue(scalePct);
    }
    if (m_scaleValueLabel) {
        m_scaleValueLabel->setText(QStringLiteral("%1%").arg(scalePct));
    }
    if (m_lockPositionBtn) {
        const bool locked = m_deviceManager->lockPosition();
        m_lockPositionBtn->setChecked(locked);
        m_lockPositionBtn->setText(locked ? QStringLiteral("Заблоковано") : QStringLiteral("Вільно перетягується"));
    }

    const QString trayMode = m_deviceManager->trayIconMode();
    const QString trayDevId = m_deviceManager->trayDeviceId();
    for (auto it = m_trayIconModeButtons.begin(); it != m_trayIconModeButtons.end(); ++it) {
        it.value()->setChecked(it.key() == trayMode);
    }
    if (m_trayDeviceCombo) {
        m_trayDeviceCombo->clear();
        int selectedIdx = 0;
        const int count = m_deviceManager->rowCount();
        for (int i = 0; i < count; ++i) {
            const QModelIndex idx = m_deviceManager->index(i, 0);
            if (m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool()) {
                continue;
            }
            const QString id = m_deviceManager->data(idx, DeviceManager::IdRole).toString();
            const QString name = m_deviceManager->data(idx, DeviceManager::NameRole).toString();
            const QString iconName = m_deviceManager->data(idx, DeviceManager::IconRole).toString();
            const bool hasBat = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
            const int pct = m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt();
            const QString label = hasBat ? QStringLiteral("%1 (%2%)").arg(name).arg(pct) : name;
            m_trayDeviceCombo->addItem(iconForType(iconTypeFromString(iconName), m_dialogIsLight), label, id);
            if (id == trayDevId) {
                selectedIdx = m_trayDeviceCombo->count() - 1;
            }
        }
        if (m_trayDeviceCombo->count() > 0) {
            m_trayDeviceCombo->setCurrentIndex(selectedIdx);
            m_trayDeviceCombo->setEnabled(true);
        } else {
            m_trayDeviceCombo->addItem(QStringLiteral("Немає бездротових девайсів"), QString());
            m_trayDeviceCombo->setEnabled(false);
        }
    }
    if (m_trayDeviceRow) {
        m_trayDeviceRow->setVisible(trayMode == QLatin1String("device"));
    }

    m_syncingAppearance = false;
}

namespace {

QString themeModeLabel(const QString &mode) {
    if (mode == QLatin1String("wallpaper")) return QStringLiteral("Під шпалери");
    if (mode == QLatin1String("dark"))      return QStringLiteral("Темна");
    if (mode == QLatin1String("light"))     return QStringLiteral("Світла");
    return QStringLiteral("Система");
}

QString layoutModeLabel(const QString &mode) {
    if (mode == QLatin1String("vertical")) return QStringLiteral("Вертикальний");
    if (mode == QLatin1String("grid"))     return QStringLiteral("Сітка 2×N");
    return QStringLiteral("Горизонтальний");
}

QString borderSummaryLabel(const AppearanceConfig &ap) {
    if (ap.borderStyle == QLatin1String("off")) {
        return QStringLiteral("Обводка: Вимк");
    }
    if (ap.gradientSource == QLatin1String("wallpaper")) {
        return QStringLiteral("Обводка: Шпалери");
    }
    if (ap.gradientSource == QLatin1String("system")) {
        return QStringLiteral("Обводка: Система");
    }
    if (ap.gradientSource == QLatin1String("custom")) {
        return QStringLiteral("Обводка: Своя");
    }
    const GradientPresetInfo preset = ThemeEngine::findPreset(ap.gradientPreset);
    return QStringLiteral("Обводка: %1").arg(preset.label);
}

QString providerShortLabel(const QString &provider) {
    if (isWiredOnlyProvider(provider))           return QStringLiteral("USB");
    if (provider == QLatin1String("upower"))     return QStringLiteral("Bluetooth");
    return QStringLiteral("HID");
}

} // namespace

void AddDeviceDialog::buildProfilesPage(QWidget *parent) {
    auto *lay = new QVBoxLayout(parent);
    lay->setContentsMargins(20, 16, 20, 12);
    lay->setSpacing(12);

    // Top description + Open folder button
    auto *topRow = new QHBoxLayout();
    auto *hintLbl = new QLabel(
        QStringLiteral("Зберігайте різні набори девайсів разом із режимом і темою (наприклад «Дім», «Робота», «Ігровий») та перемикайтесь в один клік."),
        parent);
    hintLbl->setObjectName(QStringLiteral("sectionHint"));
    hintLbl->setWordWrap(true);

    auto *openDirBtn = new QPushButton(QStringLiteral("Папка…"), parent);
    openDirBtn->setObjectName(QStringLiteral("ghostBtn"));
    openDirBtn->setCursor(Qt::PointingHandCursor);
    openDirBtn->setToolTip(m_profileStore.dirPath());
    connect(openDirBtn, &QPushButton::clicked, this, [this]() {
        QDir().mkpath(m_profileStore.dirPath());
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_profileStore.dirPath()));
    });

    topRow->addWidget(hintLbl, 1);
    topRow->addWidget(openDirBtn, 0, Qt::AlignVCenter);
    lay->addLayout(topRow);

    // Global auto-switch bar
    auto *autoCard = new QFrame(parent);
    autoCard->setObjectName(QStringLiteral("deviceCard"));
    auto *autoLay = new QHBoxLayout(autoCard);
    autoLay->setContentsMargins(14, 10, 14, 10);
    autoLay->setSpacing(10);

    auto *autoTextCol = new QVBoxLayout();
    autoTextCol->setSpacing(2);
    auto *autoTitle = new QLabel(QStringLiteral("Автоперемикання профілів"), autoCard);
    autoTitle->setObjectName(QStringLiteral("cardTitle"));
    auto *autoSub = new QLabel(
        QStringLiteral("Автоматично перемикає профіль за підключеними USB/HID пристроями або моніторами зі сповіщенням у треї"),
        autoCard);
    autoSub->setObjectName(QStringLiteral("cardSubtitle"));
    autoSub->setWordWrap(true);
    autoTextCol->addWidget(autoTitle);
    autoTextCol->addWidget(autoSub);

    m_autoSwitchProfilesBtn = new QPushButton(autoCard);
    m_autoSwitchProfilesBtn->setObjectName(QStringLiteral("filterChip"));
    m_autoSwitchProfilesBtn->setCheckable(true);
    m_autoSwitchProfilesBtn->setCursor(Qt::PointingHandCursor);
    connect(m_autoSwitchProfilesBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (m_deviceManager) {
            m_deviceManager->setAutoSwitchProfiles(checked);
            syncAutoSwitchButton();
        }
    });

    autoLay->addLayout(autoTextCol, 1);
    autoLay->addWidget(m_autoSwitchProfilesBtn, 0, Qt::AlignVCenter);
    lay->addWidget(autoCard);
    syncAutoSwitchButton();

    // Save current state card
    auto *saveCard = new QFrame(parent);
    saveCard->setObjectName(QStringLiteral("subtleCard"));
    auto *saveLay = new QVBoxLayout(saveCard);
    saveLay->setContentsMargins(16, 14, 16, 14);
    saveLay->setSpacing(9);

    auto *saveTitle = new QLabel(QStringLiteral("Зберегти поточну конфігурацію як профіль"), saveCard);
    saveTitle->setObjectName(QStringLiteral("cardTitle"));
    saveLay->addWidget(saveTitle);

    m_profileSnapshotSummary = new QLabel(saveCard);
    m_profileSnapshotSummary->setObjectName(QStringLiteral("cardSubtitle"));
    m_profileSnapshotSummary->setWordWrap(true);
    saveLay->addWidget(m_profileSnapshotSummary);

    auto *formRow = new QHBoxLayout();
    formRow->setSpacing(8);
    m_profileNameEdit = new QLineEdit(saveCard);
    m_profileNameEdit->setPlaceholderText(QStringLiteral("Назва профілю (напр. Дім, Робота, Ігровий)"));
    m_profileNameEdit->setMaxLength(48);

    auto *saveBtn = new QPushButton(QStringLiteral("Зберегти профіль"), saveCard);
    saveBtn->setObjectName(QStringLiteral("primaryBtn"));
    saveBtn->setCursor(Qt::PointingHandCursor);

    auto handleSave = [this]() {
        if (!m_deviceManager || !m_profileNameEdit) {
            return;
        }
        const QString name = m_profileNameEdit->text().trimmed();
        if (name.isEmpty()) {
            showProfileStatus(QStringLiteral("Введіть назву профілю перед збереженням."), true);
            m_profileNameEdit->setFocus();
            return;
        }
        const auto saved = m_profileStore.saveProfile(name, m_deviceManager->currentConfig());
        if (!saved.has_value()) {
            showProfileStatus(QStringLiteral("Не вдалося зберегти профіль у файл."), true);
            return;
        }
        m_profileNameEdit->clear();
        m_deviceManager->notifyProfilesChanged();
        updateTabCounters();
        populateProfiles();
        showProfileStatus(QStringLiteral("Профіль «%1» збережено (%2 дев.).")
                              .arg(saved->name)
                              .arg(saved->devices.size()));
    };
    connect(saveBtn, &QPushButton::clicked, this, handleSave);
    connect(m_profileNameEdit, &QLineEdit::returnPressed, this, handleSave);

    formRow->addWidget(m_profileNameEdit, 1);
    formRow->addWidget(saveBtn);
    saveLay->addLayout(formRow);

    m_profileStatusLabel = new QLabel(saveCard);
    m_profileStatusLabel->setObjectName(QStringLiteral("dialogSubtitle"));
    m_profileStatusLabel->setVisible(false);
    m_profileStatusLabel->setWordWrap(true);
    saveLay->addWidget(m_profileStatusLabel);

    lay->addWidget(saveCard);

    // Saved profiles list
    m_profilesScroll = new QScrollArea(parent);
    m_profilesScroll->setWidgetResizable(true);
    m_profilesScroll->setFrameShape(QFrame::NoFrame);
    auto *listContainer = new QWidget(m_profilesScroll);
    m_profilesLayout = new QVBoxLayout(listContainer);
    m_profilesLayout->setContentsMargins(0, 0, 4, 0);
    m_profilesLayout->setSpacing(10);
    m_profilesScroll->setWidget(listContainer);
    lay->addWidget(m_profilesScroll, 1);

    updateProfileSnapshotSummary();
    populateProfiles();
}

void AddDeviceDialog::syncAutoSwitchButton() {
    if (!m_autoSwitchProfilesBtn || !m_deviceManager) {
        return;
    }
    const bool enabled = m_deviceManager->autoSwitchProfiles();
    m_autoSwitchProfilesBtn->setChecked(enabled);
    m_autoSwitchProfilesBtn->setText(enabled ? QStringLiteral("Увімкнено") : QStringLiteral("Вимкнено"));
}

void AddDeviceDialog::showProfileStatus(const QString &text, bool isError) {
    if (!m_profileStatusLabel) {
        return;
    }
    m_profileStatusLabel->setObjectName(isError ? QStringLiteral("warnText") : QStringLiteral("dialogSubtitle"));
    m_profileStatusLabel->style()->unpolish(m_profileStatusLabel);
    m_profileStatusLabel->style()->polish(m_profileStatusLabel);
    m_profileStatusLabel->setText(text);
    m_profileStatusLabel->setVisible(!text.isEmpty());
}

void AddDeviceDialog::updateProfileSnapshotSummary() {
    if (!m_profileSnapshotSummary || !m_deviceManager) {
        return;
    }
    const AppConfig cfg = m_deviceManager->currentConfig();
    QStringList devNames;
    for (const DeviceConfig &dc : cfg.devices) {
        devNames.append(dc.displayName);
    }
    const QString devsPart = devNames.isEmpty()
                                 ? QStringLiteral("0 девайсів")
                                 : QStringLiteral("%1 дев. (%2)").arg(devNames.size()).arg(devNames.join(QStringLiteral(", ")));
    const QString modePart = cfg.minimalMode ? QStringLiteral("Мінімалізм") : QStringLiteral("Детальний");
    const int scalePct = std::clamp(static_cast<int>(std::lround(cfg.appearance.widgetScale * 100.0)), 80, 140);
    m_profileSnapshotSummary->setText(
        QStringLiteral("Зараз запишеться: %1 · %2 · %3 (%4%) · Тема: %5 · %6")
            .arg(devsPart, modePart, layoutModeLabel(cfg.appearance.layoutMode))
            .arg(scalePct)
            .arg(themeModeLabel(cfg.appearance.themeMode), borderSummaryLabel(cfg.appearance)));
}

void AddDeviceDialog::populateProfiles() {
    if (!m_profilesLayout) {
        return;
    }
    clearLayout(m_profilesLayout);
    updateTabCounters();

    const QList<UserConfigProfile> profiles = m_profileStore.listProfiles();
    if (profiles.isEmpty()) {
        auto *emptyCard = new QFrame(this);
        emptyCard->setObjectName(QStringLiteral("subtleCard"));
        emptyCard->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        auto *ev = new QVBoxLayout(emptyCard);
        ev->setContentsMargins(24, 24, 24, 24);
        ev->setSpacing(8);

        auto *title = new QLabel(QStringLiteral("Ще немає збережених профілів"), emptyCard);
        title->setObjectName(QStringLiteral("cardTitle"));
        title->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
        title->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

        auto *sub = new QLabel(
            QStringLiteral("Введіть назву вище та натисніть «Зберегти профіль», щоб зберегти поточні девайси й оформлення віджета."),
            emptyCard);
        sub->setObjectName(QStringLiteral("cardSubtitle"));
        sub->setWordWrap(true);
        sub->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
        sub->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

        ev->addWidget(title);
        ev->addWidget(sub);
        m_profilesLayout->addWidget(emptyCard);
        m_profilesLayout->addStretch();
        return;
    }

    const QColor iconTint = m_dialogIsLight ? QColor(0x1d, 0x23, 0x2b) : QColor(0xe6, 0xeb, 0xf2);
    const QString activeId = m_deviceManager ? m_deviceManager->activeProfileId() : QString();

    for (const UserConfigProfile &prof : profiles) {
        auto *card = new QFrame(this);
        card->setObjectName(QStringLiteral("deviceCard"));
        auto *cv = new QVBoxLayout(card);
        cv->setContentsMargins(16, 13, 16, 13);
        cv->setSpacing(10);

        // Header row: title + badges + action buttons
        auto *hdr = new QHBoxLayout();
        hdr->setSpacing(6);

        auto *leftCol = new QVBoxLayout();
        leftCol->setSpacing(5);

        auto *titleRow = new QHBoxLayout();
        titleRow->setSpacing(8);
        auto *nameLbl = new QLabel(prof.name, card);
        nameLbl->setObjectName(QStringLiteral("cardTitle"));
        titleRow->addWidget(nameLbl);

        if (!activeId.isEmpty() && prof.id == activeId) {
            titleRow->addWidget(createPill(QStringLiteral("Активний"), QStringLiteral("positive"), card));
        }
        if (prof.autoSwitch.isDefaultFallback) {
            titleRow->addWidget(createPill(QStringLiteral("За замовчуванням"), QStringLiteral("neutral"), card));
        }
        if (prof.autoSwitch.enabled && prof.autoSwitch.hasTriggers()) {
            QStringList parts;
            for (const QString &m : prof.autoSwitch.monitors) {
                parts.append(m);
            }
            for (const QString &vp : prof.autoSwitch.usbVidPids) {
                parts.append(QStringLiteral("USB ") + vp);
            }
            const QString modeSep = (prof.autoSwitch.matchMode == QLatin1String("all"))
                                        ? QStringLiteral(" + ")
                                        : QStringLiteral(" / ");
            QString summary = parts.mid(0, 2).join(modeSep);
            if (parts.size() > 2) {
                summary += QStringLiteral(" +%1").arg(parts.size() - 2);
            }
            titleRow->addWidget(createPill(QStringLiteral("Авто: %1").arg(summary), QStringLiteral("positive"), card));
        }

        if (!prof.updatedAtIso.isEmpty()) {
            const QDateTime dt = QDateTime::fromString(prof.updatedAtIso, Qt::ISODate).toLocalTime();
            if (dt.isValid()) {
                auto *timeLbl = new QLabel(dt.toString(QStringLiteral("dd.MM HH:mm")), card);
                timeLbl->setObjectName(QStringLiteral("cardSubtitle"));
                titleRow->addWidget(timeLbl);
            }
        }
        titleRow->addStretch();
        leftCol->addLayout(titleRow);

        auto *badgeRow = new QHBoxLayout();
        badgeRow->setSpacing(6);
        auto addBadge = [&](const QString &txt) {
            auto *b = new QLabel(txt, card);
            b->setObjectName(QStringLiteral("metaBadge"));
            badgeRow->addWidget(b);
        };
        addBadge(prof.minimalMode ? QStringLiteral("Мінімалізм") : QStringLiteral("Детальний"));
        const int profScalePct = std::clamp(static_cast<int>(std::lround(prof.appearance.widgetScale * 100.0)), 80, 140);
        addBadge(QStringLiteral("%1 · %2%").arg(layoutModeLabel(prof.appearance.layoutMode)).arg(profScalePct));
        addBadge(QStringLiteral("Тема: %1").arg(themeModeLabel(prof.appearance.themeMode)));
        addBadge(borderSummaryLabel(prof.appearance));
        badgeRow->addStretch();
        leftCol->addLayout(badgeRow);

        hdr->addLayout(leftCol, 1);

        auto *applyBtn = new QPushButton(QStringLiteral("Застосувати"), card);
        applyBtn->setObjectName(QStringLiteral("primaryBtn"));
        applyBtn->setCursor(Qt::PointingHandCursor);
        connect(applyBtn, &QPushButton::clicked, this, [this, prof]() {
            if (!m_deviceManager) {
                return;
            }
            m_deviceManager->applyUserProfile(prof, /*manual=*/true);
            updateTabCounters();
            populateTracked();
            populateAvailable();
            syncAppearanceControls();
            updateProfileSnapshotSummary();
            populateProfiles();
            showProfileStatus(QStringLiteral("Профіль «%1» застосовано.").arg(prof.name));
        });

        const bool editingTriggers = (m_editingTriggersProfileId == prof.id);
        auto *triggersBtn = new QPushButton(QStringLiteral("Тригери"), card);
        triggersBtn->setObjectName(QStringLiteral("filterChip"));
        triggersBtn->setCheckable(true);
        triggersBtn->setChecked(editingTriggers);
        triggersBtn->setCursor(Qt::PointingHandCursor);
        triggersBtn->setToolTip(QStringLiteral("Налаштувати автоперемикання за USB-пристроями та моніторами"));
        connect(triggersBtn, &QPushButton::clicked, this, [this, id = prof.id]() {
            m_editingTriggersProfileId = (m_editingTriggersProfileId == id) ? QString() : id;
            populateProfiles();
        });

        auto *overwriteBtn = new QPushButton(QStringLiteral("Оновити"), card);
        overwriteBtn->setObjectName(QStringLiteral("secondaryBtn"));
        overwriteBtn->setCursor(Qt::PointingHandCursor);
        overwriteBtn->setToolTip(QStringLiteral("Перезаписати цей профіль поточними девайсами й виглядом віджета (тригери зберігаються)"));
        connect(overwriteBtn, &QPushButton::clicked, this, [this, prof]() {
            if (!m_deviceManager) {
                return;
            }
            const auto updated = m_profileStore.saveProfile(prof.name, m_deviceManager->currentConfig(), prof.id);
            if (!updated.has_value()) {
                showProfileStatus(QStringLiteral("Не вдалося оновити профіль."), true);
                return;
            }
            m_deviceManager->notifyProfilesChanged();
            populateProfiles();
            showProfileStatus(QStringLiteral("Профіль «%1» оновлено (%2 дев.).")
                                  .arg(updated->name)
                                  .arg(updated->devices.size()));
        });

        auto *deleteBtn = new QPushButton(QStringLiteral("Видалити"), card);
        deleteBtn->setObjectName(QStringLiteral("dangerBtn"));
        deleteBtn->setCursor(Qt::PointingHandCursor);
        connect(deleteBtn, &QPushButton::clicked, this, [this, prof]() {
            const auto reply = QMessageBox::question(
                this,
                QStringLiteral("Видалити профіль"),
                QStringLiteral("Видалити збережений профіль «%1»?").arg(prof.name),
                QMessageBox::Yes | QMessageBox::No,
                QMessageBox::No);
            if (reply != QMessageBox::Yes) {
                return;
            }
            if (!m_profileStore.deleteProfile(prof.id)) {
                showProfileStatus(QStringLiteral("Не вдалося видалити профіль «%1».").arg(prof.name), true);
                return;
            }
            if (m_editingTriggersProfileId == prof.id) {
                m_editingTriggersProfileId.clear();
            }
            if (m_deviceManager) {
                m_deviceManager->notifyProfilesChanged();
            }
            updateTabCounters();
            populateProfiles();
            showProfileStatus(QStringLiteral("Профіль «%1» видалено.").arg(prof.name));
        });

        hdr->addWidget(applyBtn, 0, Qt::AlignVCenter);
        hdr->addWidget(triggersBtn, 0, Qt::AlignVCenter);
        hdr->addWidget(overwriteBtn, 0, Qt::AlignVCenter);
        hdr->addWidget(deleteBtn, 0, Qt::AlignVCenter);
        cv->addLayout(hdr);

        // Inline auto-switch trigger editor when expanded
        if (editingTriggers) {
            auto *trigBox = new QFrame(card);
            trigBox->setObjectName(QStringLiteral("subtleCard"));
            auto *trigLay = new QVBoxLayout(trigBox);
            trigLay->setContentsMargins(12, 10, 12, 10);
            trigLay->setSpacing(9);

            // Row 1: enable auto-switch + default fallback toggles
            auto *flagsRow = new QHBoxLayout();
            flagsRow->setSpacing(6);
            auto *enableRuleBtn = new QPushButton(QStringLiteral("Автоперемикання активне"), trigBox);
            enableRuleBtn->setObjectName(QStringLiteral("filterChip"));
            enableRuleBtn->setCheckable(true);
            enableRuleBtn->setChecked(prof.autoSwitch.hasTriggers() ? prof.autoSwitch.enabled : true);
            enableRuleBtn->setCursor(Qt::PointingHandCursor);

            auto *fallbackBtn = new QPushButton(QStringLiteral("Профіль за замовчуванням (fallback)"), trigBox);
            fallbackBtn->setObjectName(QStringLiteral("filterChip"));
            fallbackBtn->setCheckable(true);
            fallbackBtn->setChecked(prof.autoSwitch.isDefaultFallback);
            fallbackBtn->setCursor(Qt::PointingHandCursor);
            fallbackBtn->setToolTip(QStringLiteral("Повертатися на цей профіль, якщо жоден інший тригер не підійшов"));

            flagsRow->addWidget(enableRuleBtn);
            flagsRow->addWidget(fallbackBtn);
            flagsRow->addStretch();
            trigLay->addLayout(flagsRow);

            // Row 2: match mode (ANY / ALL)
            auto *modeRow = new QHBoxLayout();
            modeRow->setSpacing(6);
            auto *modeLbl = new QLabel(QStringLiteral("Умова:"), trigBox);
            modeLbl->setObjectName(QStringLiteral("fieldLabel"));
            auto *anyBtn = new QPushButton(QStringLiteral("Будь-яка умова (АБО)"), trigBox);
            anyBtn->setObjectName(QStringLiteral("filterChip"));
            anyBtn->setCheckable(true);
            anyBtn->setCursor(Qt::PointingHandCursor);
            auto *allBtn = new QPushButton(QStringLiteral("Усі умови разом (І)"), trigBox);
            allBtn->setObjectName(QStringLiteral("filterChip"));
            allBtn->setCheckable(true);
            allBtn->setCursor(Qt::PointingHandCursor);
            auto *modeGrp = new QButtonGroup(trigBox);
            modeGrp->setExclusive(true);
            modeGrp->addButton(anyBtn);
            modeGrp->addButton(allBtn);
            const bool isAll = (prof.autoSwitch.matchMode == QLatin1String("all"));
            anyBtn->setChecked(!isAll);
            allBtn->setChecked(isAll);
            modeRow->addWidget(modeLbl);
            modeRow->addWidget(anyBtn);
            modeRow->addWidget(allBtn);
            modeRow->addStretch();
            trigLay->addLayout(modeRow);

            // Row 3: Connected monitors (+ any saved offline monitors)
            auto *monHdr = new QLabel(QStringLiteral("Монітори (оберіть потрібні):"), trigBox);
            monHdr->setObjectName(QStringLiteral("fieldLabel"));
            trigLay->addWidget(monHdr);

            auto *monRow = new QHBoxLayout();
            monRow->setSpacing(6);
            QSet<QString> savedMonitors(prof.autoSwitch.monitors.begin(), prof.autoSwitch.monitors.end());
            QSet<QString> seenMonitors;
            auto monButtons = std::make_shared<QList<QPair<QString, QPushButton *>>>();

            for (QScreen *scr : QGuiApplication::screens()) {
                if (!scr || scr->name().trimmed().isEmpty()) {
                    continue;
                }
                const QString mName = scr->name().trimmed();
                if (seenMonitors.contains(mName)) {
                    continue;
                }
                seenMonitors.insert(mName);
                const QSize res = scr->size();
                auto *mb = new QPushButton(QStringLiteral("%1 (%2×%3)").arg(mName).arg(res.width()).arg(res.height()), trigBox);
                mb->setObjectName(QStringLiteral("filterChip"));
                mb->setCheckable(true);
                mb->setChecked(savedMonitors.contains(mName));
                mb->setCursor(Qt::PointingHandCursor);
                monButtons->append({mName, mb});
                monRow->addWidget(mb);
            }
            for (const QString &mName : prof.autoSwitch.monitors) {
                if (seenMonitors.contains(mName)) {
                    continue;
                }
                seenMonitors.insert(mName);
                auto *mb = new QPushButton(QStringLiteral("%1 (відкл.)").arg(mName), trigBox);
                mb->setObjectName(QStringLiteral("filterChip"));
                mb->setCheckable(true);
                mb->setChecked(true);
                mb->setCursor(Qt::PointingHandCursor);
                monButtons->append({mName, mb});
                monRow->addWidget(mb);
            }
            monRow->addStretch();
            trigLay->addLayout(monRow);

            // Row 4: Connected USB / HID devices (+ any saved offline VID:PIDs)
            auto *usbHdr = new QLabel(QStringLiteral("USB / HID пристрої (оберіть тригери):"), trigBox);
            usbHdr->setObjectName(QStringLiteral("fieldLabel"));
            trigLay->addWidget(usbHdr);

            auto *usbGrid = new QGridLayout();
            usbGrid->setSpacing(6);
            QSet<QString> savedUsb(prof.autoSwitch.usbVidPids.begin(), prof.autoSwitch.usbVidPids.end());
            QSet<QString> seenUsb;
            auto usbButtons = std::make_shared<QList<QPair<QString, QPushButton *>>>();

            auto addUsbChip = [&](const QString &vidPid, const QString &label, bool checked) {
                const int idx = usbButtons->size();
                auto *ub = new QPushButton(label, trigBox);
                ub->setObjectName(QStringLiteral("filterChip"));
                ub->setCheckable(true);
                ub->setChecked(checked);
                ub->setCursor(Qt::PointingHandCursor);
                ub->setToolTip(QStringLiteral("VID:PID %1").arg(vidPid));
                usbButtons->append({vidPid, ub});
                usbGrid->addWidget(ub, idx / 2, idx % 2);
            };

            if (m_deviceManager) {
                for (const SystemHardwareDevice &hw : m_deviceManager->enumerateAllUsbAndHid()) {
                    const QString vp = hw.vidPid.trimmed().toLower();
                    if (vp.isEmpty() || seenUsb.contains(vp)) {
                        continue;
                    }
                    seenUsb.insert(vp);
                    QString shortName = hw.displayName.trimmed();
                    if (shortName.size() > 26) {
                        shortName = shortName.left(25) + QStringLiteral("…");
                    }
                    addUsbChip(vp, QStringLiteral("%1 · %2").arg(shortName, vp), savedUsb.contains(vp));
                }
            }
            for (const QString &vp : prof.autoSwitch.usbVidPids) {
                const QString clean = vp.trimmed().toLower();
                if (clean.isEmpty() || seenUsb.contains(clean)) {
                    continue;
                }
                seenUsb.insert(clean);
                addUsbChip(clean, QStringLiteral("USB %1 (відкл.)").arg(clean), true);
            }
            if (usbButtons->isEmpty()) {
                auto *noUsb = new QLabel(QStringLiteral("Підключених USB/HID пристроїв не знайдено"), trigBox);
                noUsb->setObjectName(QStringLiteral("cardSubtitle"));
                usbGrid->addWidget(noUsb, 0, 0);
            }
            trigLay->addLayout(usbGrid);

            // Row 5: Save / Cancel buttons
            auto *actRow = new QHBoxLayout();
            actRow->setSpacing(8);
            actRow->addStretch();
            auto *cancelTrigBtn = new QPushButton(QStringLiteral("Скасувати"), trigBox);
            cancelTrigBtn->setObjectName(QStringLiteral("secondaryBtn"));
            cancelTrigBtn->setCursor(Qt::PointingHandCursor);
            connect(cancelTrigBtn, &QPushButton::clicked, this, [this]() {
                m_editingTriggersProfileId.clear();
                populateProfiles();
            });

            auto *saveTrigBtn = new QPushButton(QStringLiteral("Зберегти тригери"), trigBox);
            saveTrigBtn->setObjectName(QStringLiteral("primaryBtn"));
            saveTrigBtn->setCursor(Qt::PointingHandCursor);
            connect(saveTrigBtn, &QPushButton::clicked, this,
                    [this, profId = prof.id, profName = prof.name,
                     enableRuleBtn, fallbackBtn, allBtn, monButtons, usbButtons]() {
                        ProfileAutoSwitchRule rule;
                        rule.enabled = enableRuleBtn->isChecked();
                        rule.isDefaultFallback = fallbackBtn->isChecked();
                        rule.matchMode = allBtn->isChecked() ? QStringLiteral("all") : QStringLiteral("any");
                        for (const auto &[mName, btn] : *monButtons) {
                            if (btn->isChecked()) {
                                rule.monitors.append(mName);
                            }
                        }
                        for (const auto &[vp, btn] : *usbButtons) {
                            if (btn->isChecked()) {
                                rule.usbVidPids.append(vp);
                            }
                        }
                        if (!rule.hasTriggers()) {
                            rule.enabled = false;
                        }
                        if (!m_profileStore.updateAutoSwitchRule(profId, rule)) {
                            showProfileStatus(QStringLiteral("Не вдалося зберегти тригери для «%1».").arg(profName), true);
                            return;
                        }
                        m_editingTriggersProfileId.clear();
                        if (m_deviceManager) {
                            m_deviceManager->notifyProfilesChanged();
                        }
                        populateProfiles();
                        showProfileStatus(QStringLiteral("Тригери для «%1» збережено.").arg(profName));
                    });

            actRow->addWidget(cancelTrigBtn);
            actRow->addWidget(saveTrigBtn);
            trigLay->addLayout(actRow);

            cv->addWidget(trigBox);
        }

        // Saved devices breakdown inside the profile
        auto *devBox = new QFrame(card);
        devBox->setObjectName(QStringLiteral("subtleCard"));
        auto *devLay = new QVBoxLayout(devBox);
        devLay->setContentsMargins(12, 8, 12, 8);
        devLay->setSpacing(5);

        auto *devHdr = new QLabel(
            prof.devices.isEmpty()
                ? QStringLiteral("Збережені девайси: немає (порожній віджет)")
                : QStringLiteral("Збережені девайси (%1):").arg(prof.devices.size()),
            devBox);
        devHdr->setObjectName(QStringLiteral("cardSubtitle"));
        devLay->addWidget(devHdr);

        for (const DeviceConfig &dc : prof.devices) {
            auto *dRow = new QHBoxLayout();
            dRow->setSpacing(7);

            auto *ico = new QLabel(devBox);
            ico->setFixedSize(16, 16);
            ico->setPixmap(renderTintedSvg(iconTypeToString(dc.icon), iconTint, 14));
            dRow->addWidget(ico);

            auto *dName = new QLabel(dc.displayName, devBox);
            dName->setObjectName(QStringLiteral("sectionHint"));
            dRow->addWidget(dName);

            auto *dType = new QLabel(providerShortLabel(dc.provider), devBox);
            dType->setObjectName(QStringLiteral("metaBadge"));
            dRow->addWidget(dType);

            const QString host = WebHubLauncher::shortHostLabel(dc.hubUrl);
            if (!host.isEmpty()) {
                auto *dHub = new QLabel(host, devBox);
                dHub->setObjectName(QStringLiteral("cardSubtitle"));
                dRow->addWidget(dHub);
            }
            dRow->addStretch();
            devLay->addLayout(dRow);
        }

        cv->addWidget(devBox);
        m_profilesLayout->addWidget(card);
    }

    m_profilesLayout->addStretch();
}

} // namespace bw
