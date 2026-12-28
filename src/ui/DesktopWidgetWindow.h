#pragma once

#include "core/DeviceManager.h"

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
public:
    explicit DesktopWidgetWindow(DeviceManager *deviceManager, QObject *parent = nullptr);
    ~DesktopWidgetWindow() override;

    void show();
    void close();

    Q_INVOKABLE void beginDrag(double localX, double localY);
    Q_INVOKABLE void dragBy(double dx, double dy);
    Q_INVOKABLE void endDrag();
    Q_INVOKABLE void updateContentSize(int w, int h);
    Q_INVOKABLE void updateBlurRect(int w, int h);
    Q_INVOKABLE void showContextMenu(const QString &deviceId, double localX, double localY);
    Q_INVOKABLE void showHoverTooltip(int index, double localX, double localY);
    Q_INVOKABLE void hideHoverTooltip();

signals:
    void addDeviceRequested();

private:
    void applyPositionAndMargins();
    void updateBlurMask(bool force = false);
    void setupWorkareaProbe();
    void updateWorkareaFromProbe();
    QScreen *resolveTargetScreen() const;
    QRect targetScreenGeometry() const;
    QSize targetWorkareaSize() const;

    DeviceManager *m_deviceManager = nullptr;
    std::unique_ptr<QQuickView> m_view;
    std::unique_ptr<QWidget> m_tooltipContainer;
    QLabel *m_tooltipLabel = nullptr;
    QGraphicsOpacityEffect *m_tooltipOpacity = nullptr;
    QPropertyAnimation *m_tooltipFadeAnim = nullptr;
    std::unique_ptr<QWindow> m_workareaProbe;

    int m_x = 24;
    int m_y = 24;
    int m_width = 246;
    int m_height = 92;
    int m_blurWidth = 246;
    int m_blurHeight = 92;
    QSize m_appliedBlurSize;
    QSize m_workareaSize;
    QString m_screenName;
    bool m_hasSavedPos = false;
    bool m_layerConfigured = false;
    bool m_awaitingFrameSwap = false;
    bool m_tooltipHiding = false;
};

} // namespace bw
