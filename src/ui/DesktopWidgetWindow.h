#pragma once

#include "core/DeviceManager.h"

#include <QLabel>
#include <QObject>
#include <QQuickView>
#include <QString>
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
    Q_INVOKABLE void showContextMenu(const QString &deviceId, double localX, double localY);
    Q_INVOKABLE void showHoverTooltip(int index, double localX, double localY);
    Q_INVOKABLE void hideHoverTooltip();

signals:
    void addDeviceRequested();

private:
    void applyPositionAndMargins();
    void updateBlurMask();
    QScreen *resolveTargetScreen() const;
    QRect targetScreenGeometry() const;

    DeviceManager *m_deviceManager = nullptr;
    std::unique_ptr<QQuickView> m_view;
    std::unique_ptr<QLabel> m_tooltip;

    int m_x = 24;
    int m_y = 24;
    int m_width = 258;
    int m_height = 102;
    QString m_screenName;
    bool m_hasSavedPos = false;
    bool m_layerConfigured = false;
    bool m_awaitingFrameSwap = false;
};

} // namespace bw
