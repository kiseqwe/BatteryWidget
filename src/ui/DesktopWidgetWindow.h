#pragma once

#include "core/DeviceManager.h"
#include "core/ThemeEngine.h"
#include "ui/WidgetCanvasWindow.h"

#include <QElapsedTimer>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QPropertyAnimation>
#include <QScreen>
#include <QSize>
#include <QString>
#include <QWidget>
#include <QWindow>
#include <memory>

#ifdef Q_OS_WIN
#include <QTimer>
class QAbstractNativeEventFilter;
#endif

namespace bw {

class DesktopWidgetWindow : public QObject {
    Q_OBJECT
public:
    explicit DesktopWidgetWindow(DeviceManager *deviceManager,
                                 ThemeEngine *themeEngine,
                                 QObject *parent = nullptr);
    ~DesktopWidgetWindow() override;

    void show();
    void close();
    void setVisibleByUser(bool visible);
    bool isWidgetVisible() const;

    void beginDrag(double localX, double localY);
    void dragBy(double dx, double dy);
    void endDrag();
    void beginResize(Qt::Edges edges, const QPointF &globalPos);
    void resizeTo(const QPointF &globalPos);
    void endResize();
    void updateSurfaceSize(int w, int h);
    void updateCardRect(int w, int h);
    void showContextMenu(const QString &deviceId, double localX, double localY);
    void showHoverTooltip(int index, double localX, double localY);
    void hideHoverTooltip();
    void openDeviceHub(const QString &deviceId);

signals:
    void addDeviceRequested();
    void appearanceRequested();
    void profilesRequested();
    void settingsRequested(int sectionIndex);
    void hideWidgetRequested();

private:
    void ensureTooltipCreated();
    void applyTooltipTheme();
    void applyPositionAndMargins();
    void updateBlurAndInputMask(bool force = false);
    void setupWorkareaProbe();
    void updateWorkareaFromProbe();
    void applyTargetScreen(const QString &preferredScreenName, bool userRequested = false);
    QScreen *resolveTargetScreen() const;
    QRect targetScreenGeometry() const;
    QSize targetWorkareaSize() const;

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_themeEngine = nullptr;
    std::unique_ptr<WidgetCanvasWindow> m_view;
    std::unique_ptr<QWidget> m_tooltipContainer;
    QLabel *m_tooltipLabel = nullptr;
    QGraphicsOpacityEffect *m_tooltipOpacity = nullptr;
    QPropertyAnimation *m_tooltipFadeAnim = nullptr;
    std::unique_ptr<QWindow> m_workareaProbe;

    int m_x = 24;
    int m_y = 24;
    int m_surfaceWidth = 246;
    int m_surfaceHeight = 92;
    int m_cardWidth = 246;
    int m_cardHeight = 92;
    int m_cardOffsetX = 0;
    int m_cardOffsetY = 0;
    QRect m_appliedCardRect;
    QSize m_workareaSize;
    QString m_screenName;
    QPointer<QScreen> m_activeScreen;
    bool m_hasSavedPos = false;
    bool m_layerConfigured = false;
    bool m_isDragging = false;
    bool m_isResizing = false;
    Qt::Edges m_resizeEdges;
    QRect m_resizeStartRect;
    QPoint m_resizeStartGlobalPos;
    bool m_awaitingFrameSwap = false;
    bool m_tooltipHiding = false;
    QElapsedTimer m_dragThrottle;
#ifdef Q_OS_WIN
    void pinToDesktopLayer();
    std::unique_ptr<QAbstractNativeEventFilter> m_winEventFilter;
    QTimer m_winZOrderWatchdog;
    QPoint m_dragStartGlobalPos;
    QPoint m_dragStartGlobalCardPos;
#endif
};

} // namespace bw
