#pragma once

#include "core/DeviceManager.h"
#include "core/ThemeEngine.h"

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QPixmap>
#include <QPointF>
#include <QRasterWindow>
#include <QRectF>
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

    void setCardOffset(int x, int y);
    void startAppearAnimation();

signals:
    void surfaceSizeChanged(int width, int height);
    void cardRectChanged(int width, int height);
    void framePainted();

    void dragStarted(double localX, double localY);
    void dragMoved(double dx, double dy);
    void dragEnded();
    void contextMenuRequested(const QString &deviceId, double localX, double localY);
    void hoverTooltipRequested(int index, double localX, double localY);
    void hoverTooltipHideRequested();
    void deviceHubRequested(const QString &deviceId);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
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

    QColor computeTargetRingColor(const DeviceSnapshot &dev) const;
    int hitTestDevice(const QPointF &pos) const;
    QRectF cardRectF() const;
    QRectF contentRectF() const;
    QRectF multiSlotRect(int index, int count) const;

    void paintGlassAndBorder(QPainter &p, const QRectF &card);
    void paintEmptyState(QPainter &p, const QRectF &content);
    void paintSingleDevice(QPainter &p, const QRectF &content, const DeviceSnapshot &dev, const DeviceAnimState &st);
    void paintMultiDevices(QPainter &p, const QRectF &content);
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

    // Pointer interaction state
    bool m_isHovered = false;
    int m_hoveredIndex = -1;
    bool m_pointerDown = false;
    bool m_dragging = false;
    int m_pressedIndex = -1;
    QPointF m_pressPos;
    QPointF m_lastHoverPos;

    // Compact icon cache (cleared on theme tint changes)
    QHash<QString, QPixmap> m_iconCache;
    QString m_cachedTintHex;
};

} // namespace bw
