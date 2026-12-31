#pragma once

#include "core/DeviceManager.h"
#include "core/LiquidGlassRenderer.h"
#include "core/ThemeEngine.h"

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QPointF>
#include <QRasterWindow>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QTimer>
#include <vector>

namespace bw {

class WidgetCanvasWindow : public QRasterWindow {
    Q_OBJECT
public:
    WidgetCanvasWindow(DeviceManager *deviceManager,
                       ThemeEngine *themeEngine,
                       QWindow *parent = nullptr);

    int targetWidth() const;
    int targetHeight() const;
    int surfaceWidth() const;
    int surfaceHeight() const;
    QSize minimumCardSize() const;
    double uiScale() const;
    QString layoutMode() const;
    bool isLocked() const;
    bool hasCustomSize() const;

    void setCardOffset(int x, int y);
    void setScreenBackdropGeometry(const QRect &screenCardRect, const QSize &screenSize);
    void setInteractiveResizeSize(const QSize &size);
    void clearInteractiveResizeSize();
    void syncAnimationInterval();
    void requestCompositorSync();
    void startAppearAnimation();

signals:
    void surfaceSizeChanged(int width, int height);
    void cardRectChanged(int width, int height);
    void framePainted();
    void compositorFramePresented();

    void dragStarted(double localX, double localY);
    void dragMoved(double dx, double dy);
    void dragEnded();
    void resizeStarted(Qt::Edges edges, const QPointF &globalPos);
    void resizeMoved(const QPointF &globalPos);
    void resizeEnded();
    void resetAutoSizeRequested();
    void contextMenuRequested(const QString &deviceId, double localX, double localY);
    void hoverTooltipRequested(int index, double localX, double localY);
    void hoverTooltipHideRequested();
    void deviceHubRequested(const QString &deviceId);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    bool event(QEvent *ev) override;

private:
    struct AnimDouble {
        double from = 0.0;
        double to = 0.0;
        double current = 0.0;
        qint64 startMs = 0;
        int durationMs = 0;
        bool active = false;

        void snap(double v) {
            from = to = current = v;
            active = false;
        }
        void animateTo(double target, qint64 nowMs, int durMs);
        bool tick(qint64 nowMs);
    };

    struct AnimColor {
        QColor from;
        QColor to;
        QColor current;
        qint64 startMs = 0;
        int durationMs = 0;
        bool active = false;

        void snap(const QColor &c) {
            from = to = current = c;
            active = false;
        }
        void animateTo(const QColor &target, qint64 nowMs, int durMs);
        bool tick(qint64 nowMs);
    };

    struct DeviceAnimState {
        QString deviceId;
        AnimDouble percent;
        AnimColor ringColor;
        AnimDouble ringSize;
        AnimDouble opacity;
        AnimDouble chargeGlow;
        AnimDouble boltScale;
        AnimDouble hoverLevel;
        bool initialized = false;
    };

    struct DeviceSnapshot {
        QString deviceId;
        QString name;
        QString icon;
        int batteryPercent = 0;
        bool hasBattery = false;
        bool isCharging = false;
        bool isSleeping = false;
        bool isDisconnected = false;
        bool isWiredOnly = false;
        bool hasHubUrl = false;
        QString hubHost;
        QString pollingText;
        QString dpiText;
        QString activeTimeCompact;
    };

    void syncFromModel(bool animate);
    void syncFromTheme(bool animate);
    void ensureAnimating();
    void onAnimTick();
    void updateHoverTarget(const QPointF &pos);
    void cancelPointerState();

    int baseTargetWidth() const;
    int baseTargetHeight() const;
    int baseSurfaceWidth() const;
    int baseSurfaceHeight() const;
    bool isVerticalDetailed() const;
    QColor computeTargetRingColor(const DeviceSnapshot &dev) const;
    int hitTestDevice(const QPointF &pos) const;
    QRectF cardRectF() const;
    QRectF contentRectF() const;
    QRectF baseContentRectF() const;
    QRectF multiSlotRect(int index, int count, const QRectF &baseContent) const;
    QRectF verticalRowRect(int index, int count, const QRectF &baseContent) const;

    void paintGlassAndBorder(QPainter &p, const QRectF &card);
    void paintClassicGlassAndBorder(QPainter &p, const QRectF &card);
    void ensureLiquidBackdropCache(const QRectF &card, const LiquidGlassParams &params);
    double currentCardRadius() const;
    void paintEmptyState(QPainter &p, const QRectF &content);
    void paintSingleDevice(QPainter &p, const QRectF &content, const DeviceSnapshot &dev, const DeviceAnimState &st);
    void paintMultiDevices(QPainter &p, const QRectF &content);
    void paintVerticalDetailedRows(QPainter &p, const QRectF &content);
    void paintLockBadge(QPainter &p, const QRectF &card);
    void paintResizeAffordance(QPainter &p, const QRectF &card);
    void paintDeviceRing(QPainter &p,
                         const QRectF &ringBox,
                         const DeviceSnapshot &dev,
                         const DeviceAnimState &st,
                         double chargePhase,
                         double chargeBreath);

    QPixmap getTintedIconPixmap(const QString &iconName, const QString &tintHex, int logicalSize);
    QPixmap getBoltPixmap(int logicalSize);

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_themeEngine = nullptr;

    QElapsedTimer m_clock;
    QTimer m_animTimer;
    QTimer m_hoverTimer;

    QList<DeviceSnapshot> m_devices;
    std::vector<DeviceAnimState> m_deviceAnims;

    int m_cardOffsetX = 0;
    int m_cardOffsetY = 0;
    int m_lastEmittedSurfaceW = 0;
    int m_lastEmittedSurfaceH = 0;
    int m_lastEmittedCardW = 0;
    int m_lastEmittedCardH = 0;

    // Card & layout animations
    AnimDouble m_cardW;
    AnimDouble m_cardH;
    AnimDouble m_appearOpacity;
    AnimDouble m_appearScale;
    AnimDouble m_pressScale;
    AnimDouble m_cardHover;
    AnimDouble m_singleRingX;
    AnimDouble m_singleInfoX;
    AnimDouble m_singleInfoOpacity;
    AnimDouble m_emptyOpacity;
    AnimDouble m_multiSpacing;
    AnimDouble m_multiSlotH;
    AnimDouble m_multiCaptionOpacity;

    // Theme animations
    AnimColor m_animSurface;
    AnimColor m_animBorder1;
    AnimColor m_animBorder2;
    AnimColor m_fgPrimary;
    AnimColor m_fgSecondary;
    AnimColor m_fgMuted;
    AnimDouble m_borderOpacity;
    AnimDouble m_ambientOpacity;
    AnimDouble m_refraction;
    AnimDouble m_cornerRadius;
    AnimDouble m_tiltX;
    AnimDouble m_tiltY;

    // Interactive Liquid Glass click ripple
    bool m_rippleActive = false;
    QPointF m_rippleOriginNorm = QPointF(0.5, 0.5);
    qint64 m_rippleStartMs = 0;

    // Screen backdrop geometry & refracted body cache
    struct LiquidCacheKey {
        bool valid = false;
        int pw = 0;
        int ph = 0;
        int dprQ = 0;
        int cardX = 0;
        int cardY = 0;
        int cardW = 0;
        int cardH = 0;
        int scrW = 0;
        int scrH = 0;
        quint64 wpRev = 0;
        int refrQ = 0;
        int opQ = 0;
        QRgb surfaceRgba = 0;
        bool isLight = false;
        int tiltXQ = 0;
        int tiltYQ = 0;
        int rippleQ = -1;
        int hoverQ = 0;
        int radiusQ = 0;

        bool operator==(const LiquidCacheKey &o) const = default;
    };

    QRect m_screenCardRect;
    QSize m_screenSize;
    QImage m_cachedGlassBody;
    LiquidCacheKey m_cachedGlassKey;
    LiquidLensField m_lensField;
    bool m_compositorSyncPending = false;
    bool m_hasDirtyPaint = false;

    // Pointer interaction state
    bool m_isHovered = false;
    int m_hoveredIndex = -1;
    bool m_pointerDown = false;
    bool m_dragging = false;
    bool m_resizing = false;
    Qt::Edges m_hoveredResizeEdges;
    Qt::Edges m_activeResizeEdges;
    AnimDouble m_resizeHoverGlow;
    QSize m_interactiveResizeSize;
    int m_pressedIndex = -1;
    QPointF m_pressPos;
    QPointF m_lastHoverPos;

    // Compact icon cache (cleared on theme tint changes)
    QHash<QString, QPixmap> m_iconCache;
    QString m_cachedTintHex;
};

} // namespace bw
