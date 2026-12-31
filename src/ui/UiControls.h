#pragma once

#include "core/DeviceManager.h"
#include "core/LiquidGlassRenderer.h"
#include "core/ThemeEngine.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QColor>
#include <QElapsedTimer>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QMap>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QString>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWidget>

namespace bw {

// Crisp SVG tint helper (2x HiDPI crisp rendering)
QPixmap renderTintedSvgIcon(const QString &iconName, const QColor &tint, int logicalPx);
QIcon makeTintedSvgQIcon(const QString &iconName, const QColor &tint, int logicalPx = 16);
QIcon makeGradientDotIcon(const QColor &c1, const QColor &c2);
QIcon makeSolidDotIcon(const QColor &c);

// Animated pill toggle switch (38x22) with hover, focus-ring, pressed, and disabled states
class ToggleSwitch : public QAbstractButton {
    Q_OBJECT
public:
    explicit ToggleSwitch(QWidget *parent = nullptr);

    QSize sizeHint() const override { return QSize(40, 22); }
    QSize minimumSizeHint() const override { return sizeHint(); }

    void setLightTheme(bool light);
    void setAccentColor(const QColor &accent);
    void setCheckedInstant(bool checked);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void nextCheckState() override;

private:
    void animateKnob(bool checked);

    bool m_isLight = false;
    bool m_hovered = false;
    QColor m_accent = QColor(0x10, 0xb9, 0x81);
    double m_knobPos = 0.0;
    QVariantAnimation m_anim;
};

// Clean sidebar rail button with tinted leading vector SVG icon, label, and optional mono count badge
class SidebarNavButton : public QPushButton {
    Q_OBJECT
public:
    SidebarNavButton(const QString &iconName, const QString &label, QWidget *parent = nullptr);

    void setBadgeCount(int count);
    void applyTheme(bool isLight, const QColor &accent);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QString m_iconName;
    QString m_label;
    int m_badgeCount = -1;
    bool m_isLight = false;
    bool m_hovered = false;
    QColor m_accent = QColor(0x34, 0xd3, 0x99);
};

// Unified horizontal pill segmented control for 2-4 mutually exclusive options
class SegmentedControl : public QFrame {
    Q_OBJECT
public:
    explicit SegmentedControl(QWidget *parent = nullptr);

    void addOption(const QString &id, const QString &label);
    void setCurrentId(const QString &id, bool emitSignal = false);
    QString currentId() const { return m_currentId; }
    void setOptionsEnabled(bool enabled);

signals:
    void selectionChanged(const QString &id);

private:
    QHBoxLayout *m_layout = nullptr;
    QButtonGroup *m_group = nullptr;
    QMap<QString, QPushButton *> m_buttons;
    QString m_currentId;
};

// Consistent elevated settings card (12px radius, hairline border, clean header + body layout)
class SettingCard : public QFrame {
    Q_OBJECT
public:
    explicit SettingCard(const QString &title = {},
                         const QString &subtitle = {},
                         QWidget *parent = nullptr);

    QVBoxLayout *bodyLayout() const { return m_bodyLayout; }
    QHBoxLayout *headerLayout() const { return m_headerLayout; }

private:
    QVBoxLayout *m_bodyLayout = nullptr;
    QHBoxLayout *m_headerLayout = nullptr;
};

// Non-blocking bottom-right animated confirmation toast
class ToastBanner : public QFrame {
    Q_OBJECT
public:
    explicit ToastBanner(QWidget *parent = nullptr);

    void showMessage(const QString &text, bool isError = false, int durationMs = 2400);
    void applyTheme(bool isLight);

private:
    QLabel *m_label = nullptr;
    QGraphicsOpacityEffect *m_opacity = nullptr;
    QPropertyAnimation *m_fadeAnim = nullptr;
    QTimer m_hideTimer;
    bool m_hiding = false;
    bool m_isLight = false;
    bool m_isError = false;
};

// High-speed cached interactive live preview of the desktop widget (reuses LiquidLensField + WidgetLayoutEngine)
class AppearancePreviewWidget : public QWidget {
    Q_OBJECT
public:
    explicit AppearancePreviewWidget(DeviceManager *deviceManager,
                                     ThemeEngine *engine,
                                     QWidget *parent = nullptr);

protected:
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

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
        bool isCustomSize = false;
    };

    QString currentLayoutMode() const;
    double currentUiScale() const;
    bool isMinimalMode() const;
    QList<PreviewDevice> collectDevices() const;
    QSizeF baseCardSize(const QList<PreviewDevice> &devices, bool *outCustom = nullptr) const;
    void syncPreviewHeight();
    PreviewMetrics computeMetrics(const QList<PreviewDevice> &devices) const;
    QRectF previewCardRect() const;
    QColor ringColorFor(const PreviewDevice &dev) const;
    void paintPreviewRing(QPainter &p, const QRectF &ringBox, const PreviewDevice &dev) const;
    QFont makePreviewFont(int px, QFont::Weight weight) const;
    void paintSinglePreview(QPainter &p, const QRectF &content, const PreviewDevice &dev, bool minimal, bool customSz) const;
    void paintVerticalDetailedPreview(QPainter &p, const QRectF &content, const QList<PreviewDevice> &devices, bool customSz) const;
    void paintMultiPreview(QPainter &p, const QRectF &content, const QList<PreviewDevice> &devices,
                           const QString &layout, bool minimal, bool customSz) const;

    DeviceManager *m_deviceManager = nullptr;
    ThemeEngine *m_engine = nullptr;
    QImage m_backdrop;
    QString m_backdropKey;
    LiquidLensField m_lensField;
    QImage m_refractedBody;
    bool m_hovered = false;
    QPointF m_tiltNorm;
    bool m_rippleActive = false;
    QPointF m_rippleOriginNorm = QPointF(0.5, 0.5);
    qint64 m_rippleStartMs = 0;
    QElapsedTimer m_clock;
    QTimer m_animTimer;
};

} // namespace bw
