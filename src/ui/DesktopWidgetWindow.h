#pragma once

#include "core/DeviceManager.h"
#include "core/ThemeEngine.h"

#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QObject>
#include <QPropertyAnimation>
#include <QQuickView>
#include <QSize>
#include <QString>
#include <QWidget>
#include <QWindow>
#include <memory>

namespace bw {

class DesktopWidgetWindow : public QObject {
    Q_OBJECT
    Q_PROPERTY(int cardOffsetX READ cardOffsetX NOTIFY cardOffsetChanged)
    Q_PROPERTY(int cardOffsetY READ cardOffsetY NOTIFY cardOffsetChanged)
public:
    explicit DesktopWidgetWindow(DeviceManager *deviceManager,
                                 ThemeEngine *themeEngine,
                                 QObject *parent = nullptr);
    ~DesktopWidgetWindow() override;

    void show();
    void close();

    int cardOffsetX() const { return m_cardOffsetX; }
    int cardOffsetY() const { return m_cardOffsetY; }

    Q_INVOKABLE void beginDrag(double localX, double localY);
    Q_INVOKABLE void dragBy(double dx, double dy);
    Q_INVOKABLE void endDrag();
    Q_INVOKABLE void updateSurfaceSize(int w, int h);
    Q_INVOKABLE void updateCardRect(int w, int h);
    Q_INVOKABLE void showContextMenu(const QString &deviceId, double localX, double localY);
    Q_INVOKABLE void showHoverTooltip(int index, double localX, double localY);
    Q_INVOKABLE void hideHoverTooltip();
    Q_INVOKABLE void openDeviceHub(const QString &deviceId);

signals:
    void addDeviceRequested();
    void appearanceRequested();
    void cardOffsetChanged();

private:
    void applyTooltipTheme();
    void applyPositionAndMargins();
    void updateBlurAndInputMask(bool force = false);
    void setupWorkareaProbe();
    void updateWorkareaFromProbe();
    QScreen *resolveTargetScreen() const;
    QRect targetScreenGeometry() const;
    QSize targetWorkareaSize() const;

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_themeEngine = nullptr;
    std::unique_ptr<QQuickView> m_view;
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
    bool m_hasSavedPos = false;
    bool m_layerConfigured = false;
    bool m_awaitingFrameSwap = false;
    bool m_tooltipHiding = false;
};

} // namespace bw
