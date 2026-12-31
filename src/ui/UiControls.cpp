#include "ui/UiControls.h"

#include "core/I18n.h"

#include "core/WidgetLayoutEngine.h"

#include <QEasingCurve>
#include <QEnterEvent>
#include <QFile>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <algorithm>
#include <cmath>

namespace bw {

QPixmap renderTintedSvgIcon(const QString &iconName, const QColor &tint, int logicalPx) {
    const QString safeName = iconName.isEmpty() ? QStringLiteral("generic") : iconName;
    QFile f(QStringLiteral(":/icons/%1.svg").arg(safeName));
    if (!f.open(QIODevice::ReadOnly)) {
        f.setFileName(QStringLiteral(":/icons/generic.svg"));
        if (!f.open(QIODevice::ReadOnly)) {
            return {};
        }
    }
    QString svg = QString::fromUtf8(f.readAll());
    static const QRegularExpression whiteRe(QStringLiteral("#ffffff"), QRegularExpression::CaseInsensitiveOption);
    svg.replace(whiteRe, tint.name(QColor::HexRgb));
    if (tint.lightnessF() < 0.45f) {
        static const QRegularExpression wheelRe(QStringLiteral("#5b6677"), QRegularExpression::CaseInsensitiveOption);
        svg.replace(wheelRe, QStringLiteral("#e2e7ee"));
    }

    const int px = std::max(8, logicalPx);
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

QIcon makeTintedSvgQIcon(const QString &iconName, const QColor &tint, int logicalPx) {
    return QIcon(renderTintedSvgIcon(iconName, tint, logicalPx));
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

// ── ToggleSwitch ────────────────────────────────────────────────────────────

ToggleSwitch::ToggleSwitch(QWidget *parent) : QAbstractButton(parent) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedSize(40, 22);

    m_anim.setDuration(150);
    m_anim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_knobPos = v.toDouble();
        update();
    });
    connect(this, &QAbstractButton::toggled, this, &ToggleSwitch::animateKnob);
}

void ToggleSwitch::setLightTheme(bool light) {
    if (m_isLight == light) {
        return;
    }
    m_isLight = light;
    update();
}

void ToggleSwitch::setAccentColor(const QColor &accent) {
    if (accent.isValid() && m_accent != accent) {
        m_accent = accent;
        update();
    }
}

void ToggleSwitch::setCheckedInstant(bool checked) {
    m_anim.stop();
    const QSignalBlocker blocker(this);
    setChecked(checked);
    m_knobPos = checked ? 1.0 : 0.0;
    update();
}

void ToggleSwitch::animateKnob(bool checked) {
    m_anim.stop();
    m_anim.setStartValue(m_knobPos);
    m_anim.setEndValue(checked ? 1.0 : 0.0);
    m_anim.start();
}

void ToggleSwitch::enterEvent(QEnterEvent *event) {
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void ToggleSwitch::leaveEvent(QEvent *event) {
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void ToggleSwitch::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        click();
        return;
    }
    QAbstractButton::keyPressEvent(event);
}

void ToggleSwitch::nextCheckState() {
    setChecked(!isChecked());
}

void ToggleSwitch::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (!isEnabled()) {
        p.setOpacity(0.45);
    }

    const QRectF trackRect = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
    const double radius = trackRect.height() * 0.5;

    const QColor offBg = m_isLight
                             ? (m_hovered ? QColor(0xc5, 0xcf, 0xdc) : QColor(0xd2, 0xda, 0xe4))
                             : (m_hovered ? QColor(0x37, 0x40, 0x4e) : QColor(0x2b, 0x32, 0x3e));
    const QColor onBg = m_hovered ? m_accent.lighter(108) : m_accent;

    const double t = std::clamp(m_knobPos, 0.0, 1.0);
    const QColor trackCol = QColor::fromRgbF(
        offBg.redF() + (onBg.redF() - offBg.redF()) * t,
        offBg.greenF() + (onBg.greenF() - offBg.greenF()) * t,
        offBg.blueF() + (onBg.blueF() - offBg.blueF()) * t);

    p.setPen(Qt::NoPen);
    p.setBrush(trackCol);
    p.drawRoundedRect(trackRect, radius, radius);

    // Subtle hairline border when off, or crisp focus ring when keyboard-focused
    if (hasFocus()) {
        QColor ring = m_accent;
        ring.setAlpha(210);
        p.setPen(QPen(ring, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), radius + 0.75, radius + 0.75);
    } else if (t < 0.5) {
        p.setPen(QPen(m_isLight ? QColor(0xb8, 0xc3, 0xd1) : QColor(0x3c, 0x44, 0x52), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(trackRect, radius, radius);
    }

    // Thumb circle
    const double knobD = trackRect.height() - 4.0;
    const double travel = trackRect.width() - knobD - 4.0;
    const double knobX = trackRect.left() + 2.0 + travel * t;
    const double knobY = trackRect.top() + 2.0;

    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, m_isLight ? 28 : 55));
    p.drawEllipse(QRectF(knobX, knobY + 0.8, knobD, knobD));

    p.setBrush(QColor(0xff, 0xff, 0xff));
    p.drawEllipse(QRectF(knobX, knobY, knobD, knobD));
}

// ── SidebarNavButton ────────────────────────────────────────────────────────

SidebarNavButton::SidebarNavButton(const QString &iconName, const QString &label, QWidget *parent)
    : QPushButton(label, parent), m_iconName(iconName), m_label(label) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(36);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void SidebarNavButton::setBadgeCount(int count) {
    if (m_badgeCount == count) {
        return;
    }
    m_badgeCount = count;
    update();
}

void SidebarNavButton::applyTheme(bool isLight, const QColor &accent) {
    m_isLight = isLight;
    if (accent.isValid()) {
        m_accent = accent;
    }
    update();
}

void SidebarNavButton::enterEvent(QEnterEvent *event) {
    m_hovered = true;
    update();
    QPushButton::enterEvent(event);
}

void SidebarNavButton::leaveEvent(QEvent *event) {
    m_hovered = false;
    update();
    QPushButton::leaveEvent(event);
}

void SidebarNavButton::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool active = isChecked();

    // Tinted pill fill + subtle full border (clean native rail affordance, no one-sided bar)
    if (active) {
        QColor fill = m_isLight ? QColor(0xff, 0xff, 0xff) : QColor(0x1d, 0x22, 0x2b);
        QColor border = m_isLight ? QColor(0xd0, 0xd9, 0xe6) : QColor(0x30, 0x38, 0x46);
        p.setBrush(fill);
        p.setPen(QPen(border, 1.0));
        p.drawRoundedRect(r, 9.0, 9.0);
    } else if (m_hovered) {
        QColor hoverFill = m_isLight ? QColor(15, 23, 42, 12) : QColor(255, 255, 255, 11);
        p.setBrush(hoverFill);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(r, 9.0, 9.0);
    }

    if (hasFocus()) {
        QColor focusCol = m_accent;
        focusCol.setAlpha(185);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(focusCol, 1.4));
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 8.5, 8.5);
    }

    // Vector leading icon (accented when active)
    const QColor iconTint = active
                                ? m_accent
                                : (m_isLight
                                       ? (m_hovered ? QColor(0x1e, 0x29, 0x3b) : QColor(0x64, 0x74, 0x8b))
                                       : (m_hovered ? QColor(0xe2, 0xe8, 0xf0) : QColor(0x7c, 0x88, 0x9b)));
    const QPixmap pm = renderTintedSvgIcon(m_iconName, iconTint, 16);
    if (!pm.isNull()) {
        const double iy = (height() - 16.0) * 0.5;
        p.drawPixmap(QRectF(12.0, iy, 16.0, 16.0), pm, pm.rect());
    }

    // Optional count badge on right (monospace)
    double rightLimit = width() - 10.0;
    if (m_badgeCount >= 0) {
        QFont bf;
        bf.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
        bf.setPixelSize(10);
        bf.setWeight(QFont::DemiBold);
        const QString bText = QString::number(m_badgeCount);
        const QFontMetricsF bfm(bf);
        const double bw = std::max(20.0, bfm.horizontalAdvance(bText) + 11.0);
        const double bh = 18.0;
        const QRectF bRect(width() - bw - 8.0, (height() - bh) * 0.5, bw, bh);

        QColor badgeBg = active
                             ? QColor(m_accent.red(), m_accent.green(), m_accent.blue(), m_isLight ? 36 : 42)
                             : (m_isLight ? QColor(15, 23, 42, 16) : QColor(255, 255, 255, 16));
        QColor badgeFg = active
                             ? (m_isLight ? m_accent.darker(135) : m_accent.lighter(115))
                             : (m_isLight ? QColor(0x47, 0x55, 0x69) : QColor(0x94, 0xa3, 0xb8));
        p.setPen(Qt::NoPen);
        p.setBrush(badgeBg);
        p.drawRoundedRect(bRect, 9.0, 9.0);
        p.setFont(bf);
        p.setPen(badgeFg);
        p.drawText(bRect, Qt::AlignCenter, bText);
        rightLimit = bRect.left() - 6.0;
    }

    // Label (clean UI sans-serif)
    QFont lf = font();
    lf.setPixelSize(12);
    lf.setWeight(active ? QFont::DemiBold : QFont::Medium);
    p.setFont(lf);
    const QColor textCol = active
                               ? (m_isLight ? QColor(0x0f, 0x17, 0x2a) : QColor(0xf8, 0xfa, 0xfc))
                               : (m_isLight
                                      ? (m_hovered ? QColor(0x1e, 0x29, 0x3b) : QColor(0x47, 0x55, 0x69))
                                      : (m_hovered ? QColor(0xe2, 0xe8, 0xf0) : QColor(0x94, 0xa3, 0xb8)));
    p.setPen(textCol);
    const QFontMetricsF lfm(lf);
    const QRectF textRect(37.0, 0.0, std::max(20.0, rightLimit - 37.0), height());
    p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
               lfm.elidedText(m_label, Qt::ElideRight, textRect.width()));
}

// ── SegmentedControl ────────────────────────────────────────────────────────

SegmentedControl::SegmentedControl(QWidget *parent) : QFrame(parent) {
    setObjectName(QStringLiteral("segmentedTrack"));
    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(3, 3, 3, 3);
    m_layout->setSpacing(2);
    m_group = new QButtonGroup(this);
    m_group->setExclusive(true);
}

void SegmentedControl::addOption(const QString &id, const QString &label) {
    auto *btn = new QPushButton(label, this);
    btn->setObjectName(QStringLiteral("segOptionBtn"));
    btn->setCheckable(true);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    m_group->addButton(btn);
    m_layout->addWidget(btn);
    m_buttons.insert(id, btn);

    connect(btn, &QPushButton::clicked, this, [this, id]() {
        if (m_currentId != id) {
            m_currentId = id;
            emit selectionChanged(id);
        }
    });
}

void SegmentedControl::setCurrentId(const QString &id, bool emitSignal) {
    auto it = m_buttons.constFind(id);
    if (it == m_buttons.constEnd()) {
        return;
    }
    const bool changed = (m_currentId != id);
    m_currentId = id;
    const QSignalBlocker b(it.value());
    it.value()->setChecked(true);
    if (emitSignal && changed) {
        emit selectionChanged(id);
    }
}

void SegmentedControl::setOptionsEnabled(bool enabled) {
    for (auto it = m_buttons.begin(); it != m_buttons.end(); ++it) {
        it.value()->setEnabled(enabled);
    }
}

// ── SettingCard ─────────────────────────────────────────────────────────────

SettingCard::SettingCard(const QString &title, const QString &subtitle, QWidget *parent)
    : QFrame(parent) {
    setObjectName(QStringLiteral("settingCard"));
    m_bodyLayout = new QVBoxLayout(this);
    m_bodyLayout->setContentsMargins(16, 14, 16, 14);
    m_bodyLayout->setSpacing(12);

    if (!title.isEmpty() || !subtitle.isEmpty()) {
        m_headerLayout = new QHBoxLayout();
        m_headerLayout->setSpacing(10);
        auto *titleBox = new QVBoxLayout();
        titleBox->setSpacing(2);
        if (!title.isEmpty()) {
            auto *tLbl = new QLabel(title, this);
            tLbl->setObjectName(QStringLiteral("cardTitle"));
            titleBox->addWidget(tLbl);
        }
        if (!subtitle.isEmpty()) {
            auto *sLbl = new QLabel(subtitle, this);
            sLbl->setObjectName(QStringLiteral("cardSubtitle"));
            sLbl->setWordWrap(true);
            titleBox->addWidget(sLbl);
        }
        m_headerLayout->addLayout(titleBox, 1);
        m_bodyLayout->addLayout(m_headerLayout);
    }
}

// ── ToastBanner ─────────────────────────────────────────────────────────────

ToastBanner::ToastBanner(QWidget *parent) : QFrame(parent) {
    setObjectName(QStringLiteral("toastBanner"));
    setVisible(false);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);

    auto *lay = new QHBoxLayout(this);
    lay->setContentsMargins(14, 9, 14, 9);
    lay->setSpacing(8);
    m_label = new QLabel(this);
    m_label->setObjectName(QStringLiteral("toastText"));
    lay->addWidget(m_label);

    m_opacity = new QGraphicsOpacityEffect(this);
    m_opacity->setOpacity(0.0);
    setGraphicsEffect(m_opacity);

    m_fadeAnim = new QPropertyAnimation(m_opacity, "opacity", this);
    m_fadeAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_fadeAnim, &QPropertyAnimation::finished, this, [this]() {
        if (m_hiding) {
            hide();
            m_hiding = false;
        }
    });

    m_hideTimer.setSingleShot(true);
    connect(&m_hideTimer, &QTimer::timeout, this, [this]() {
        m_hiding = true;
        m_fadeAnim->stop();
        m_fadeAnim->setDuration(180);
        m_fadeAnim->setStartValue(m_opacity->opacity());
        m_fadeAnim->setEndValue(0.0);
        m_fadeAnim->start();
    });
}

void ToastBanner::applyTheme(bool isLight) {
    m_isLight = isLight;
    const QString bg = m_isError
                           ? (isLight ? QStringLiteral("#fef2f2") : QStringLiteral("#2a1619"))
                           : (isLight ? QStringLiteral("#0f172a") : QStringLiteral("#1f2937"));
    const QString border = m_isError
                               ? (isLight ? QStringLiteral("#f87171") : QStringLiteral("#dc2626"))
                               : (isLight ? QStringLiteral("#1e293b") : QStringLiteral("#374151"));
    const QString fg = m_isError
                           ? (isLight ? QStringLiteral("#991b1b") : QStringLiteral("#fecaca"))
                           : QStringLiteral("#f8fafc");
    setStyleSheet(QStringLiteral(
                      "QFrame#toastBanner { background-color: %1; border: 1px solid %2; border-radius: 10px; }"
                      "QLabel#toastText { color: %3; font-size: 12px; font-weight: 500; }")
                      .arg(bg, border, fg));
}

void ToastBanner::showMessage(const QString &text, bool isError, int durationMs) {
    if (text.isEmpty()) {
        return;
    }
    m_isError = isError;
    applyTheme(m_isLight);
    m_label->setText(text);
    adjustSize();
    if (parentWidget()) {
        const QWidget *pw = parentWidget();
        move(std::max(16, pw->width() - width() - 20), std::max(16, pw->height() - height() - 20));
        raise();
    }
    m_hiding = false;
    m_fadeAnim->stop();
    if (!isVisible()) {
        m_opacity->setOpacity(0.0);
        show();
    }
    m_fadeAnim->setDuration(160);
    m_fadeAnim->setStartValue(m_opacity->opacity());
    m_fadeAnim->setEndValue(1.0);
    m_fadeAnim->start();
    m_hideTimer.start(std::max(800, durationMs));
}

// ── AppearancePreviewWidget ─────────────────────────────────────────────────

AppearancePreviewWidget::AppearancePreviewWidget(DeviceManager *deviceManager,
                                                 ThemeEngine *engine,
                                                 QWidget *parent)
    : QWidget(parent), m_deviceManager(deviceManager), m_engine(engine) {
    setFixedHeight(132);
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
        connect(m_deviceManager, &DeviceManager::customWindowSizeChanged, this, onStateChanged);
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

void AppearancePreviewWidget::mouseMoveEvent(QMouseEvent *event) {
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

void AppearancePreviewWidget::leaveEvent(QEvent *) {
    m_hovered = false;
    m_tiltNorm = QPointF(0.0, 0.0);
    update();
}

void AppearancePreviewWidget::mousePressEvent(QMouseEvent *event) {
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

QString AppearancePreviewWidget::currentLayoutMode() const {
    if (!m_deviceManager) return QStringLiteral("horizontal");
    const QString m = m_deviceManager->appearance().layoutMode;
    return (m == QLatin1String("vertical") || m == QLatin1String("grid")) ? m : QStringLiteral("horizontal");
}

double AppearancePreviewWidget::currentUiScale() const {
    if (!m_deviceManager) return 1.0;
    return std::clamp(m_deviceManager->appearance().widgetScale, 0.80, 1.40);
}

bool AppearancePreviewWidget::isMinimalMode() const {
    return m_deviceManager && m_deviceManager->minimalMode();
}

QList<AppearancePreviewWidget::PreviewDevice> AppearancePreviewWidget::collectDevices() const {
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

    PreviewDevice d1;
    d1.name = QStringLiteral("Mouse");
    d1.icon = QStringLiteral("mouse");
    d1.batteryPercent = 92;
    d1.hasBattery = true;
    d1.isCharging = true;
    d1.pollingText = QStringLiteral("1000 Hz");
    d1.activeTimeCompact = trText("2h 10m", "2г 10хв");

    PreviewDevice d2;
    d2.name = QStringLiteral("Keyboard");
    d2.icon = QStringLiteral("keyboard");
    d2.batteryPercent = 68;
    d2.hasBattery = true;
    d2.activeTimeCompact = trText("14h", "14г");

    PreviewDevice d3;
    d3.name = QStringLiteral("Headset");
    d3.icon = QStringLiteral("headphones");
    d3.batteryPercent = 44;
    d3.hasBattery = true;
    d3.activeTimeCompact = trText("6h", "6г");

    return {d1, d2, d3};
}

QSizeF AppearancePreviewWidget::baseCardSize(const QList<PreviewDevice> &devices, bool *outCustom) const {
    const int count = devices.size();
    const bool minimal = isMinimalMode();
    const QString layout = currentLayoutMode();
    const double s = currentUiScale();

    if (m_deviceManager && m_deviceManager->hasCustomWindowSize()) {
        if (outCustom) *outCustom = true;
        const QSize custom = m_deviceManager->customWindowSize();
        const QSize minSz = WidgetLayoutEngine::minimumCardSize(count, minimal, layout, s);
        const double cw = std::max(custom.width(), minSz.width());
        const double ch = std::max(custom.height(), minSz.height());
        return QSizeF(cw / s, ch / s);
    }

    if (outCustom) *outCustom = false;
    if (count <= 1) {
        return QSizeF(minimal ? 86.0 : 246.0, 92.0);
    }
    if (layout == QLatin1String("vertical")) {
        return QSizeF(minimal ? 90.0 : 272.0,
                      minimal ? (count * 80.0 + 18.0) : (count * 60.0 + 18.0));
    }
    if (layout == QLatin1String("grid")) {
        const int rows = (count + 1) / 2;
        return QSizeF(minimal ? 168.0 : 176.0,
                      minimal ? (rows * 76.0 + std::max(0, rows - 1) * 6.0 + 20.0)
                              : (rows * 88.0 + std::max(0, rows - 1) * 6.0 + 20.0));
    }
    const double w = minimal ? std::max(164.0, count * 74.0 + 18.0)
                             : std::max(170.0, count * 76.0 + 18.0);
    return QSizeF(w, minimal ? 94.0 : 104.0);
}

void AppearancePreviewWidget::syncPreviewHeight() {
    const QList<PreviewDevice> devices = collectDevices();
    const QSizeF base = baseCardSize(devices);
    const double desired = base.height() * currentUiScale() + 34.0;
    const int targetH = std::clamp(static_cast<int>(std::lround(desired)), 128, 224);
    if (minimumHeight() != targetH || maximumHeight() != targetH) {
        setFixedHeight(targetH);
    }
}

AppearancePreviewWidget::PreviewMetrics AppearancePreviewWidget::computeMetrics(const QList<PreviewDevice> &devices) const {
    bool isCustom = false;
    const QSizeF base = baseCardSize(devices, &isCustom);
    const double uiScale = currentUiScale();
    const double availW = std::max(60.0, static_cast<double>(width()) - 36.0);
    const double availH = std::max(60.0, static_cast<double>(height()) - 28.0);
    const double fitW = availW / std::max(1.0, base.width());
    const double fitH = availH / std::max(1.0, base.height());
    const double renderScale = std::max(0.35, std::min({uiScale, fitW, fitH}));
    const double cardW = base.width() * renderScale;
    const double cardH = base.height() * renderScale;
    const QRectF cardRect((width() - cardW) * 0.5, (height() - cardH) * 0.5, cardW, cardH);
    return {cardRect, renderScale, isCustom};
}

QRectF AppearancePreviewWidget::previewCardRect() const {
    return computeMetrics(collectDevices()).cardRect;
}

QColor AppearancePreviewWidget::ringColorFor(const PreviewDevice &dev) const {
    if (!dev.hasBattery) return m_engine->ringTrackColor();
    if (dev.isCharging) return m_engine->chargingColor();
    if (dev.batteryPercent > 30) return m_engine->ringDefaultColor();
    const bool light = m_engine->isLight();
    if (dev.batteryPercent > 15) return light ? QColor(0xb4, 0x7a, 0x16) : QColor(0xc9, 0x9f, 0x45);
    return light ? QColor(0xb8, 0x3b, 0x35) : QColor(0xcc, 0x5a, 0x54);
}

QFont AppearancePreviewWidget::makePreviewFont(int px, QFont::Weight weight) const {
    QFont f;
    f.setFamilies({QStringLiteral("JetBrainsMono Nerd Font"), QStringLiteral("JetBrains Mono"),
                   QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
    f.setPixelSize(px);
    f.setWeight(weight);
    return f;
}

void AppearancePreviewWidget::paintPreviewRing(QPainter &p, const QRectF &ringBox, const PreviewDevice &dev) const {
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
    const QPixmap pm = renderTintedSvgIcon(dev.icon, iconTint, iconSz);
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

void AppearancePreviewWidget::paintSinglePreview(QPainter &p, const QRectF &content, const PreviewDevice &dev,
                                                 bool minimal, bool customSz) const {
    const QFont pctFont = makePreviewFont(minimal ? 12 : 11, QFont::Medium);
    const QFontMetricsF pctFm(pctFont);
    const QString pctText = dev.isWiredOnly
                                ? (dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB"))
                                : (dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—"));
    const QColor pctCol = dev.isCharging
                              ? m_engine->chargingTextColor()
                              : ((dev.isSleeping || dev.isDisconnected) ? m_engine->fgSecondary() : m_engine->fgPrimary());

    if (WidgetLayoutEngine::useStackedSingleLayout(content.size(), minimal, customSz)) {
        const double ringSz = std::clamp(std::min(content.width() * 0.46, content.height() * 0.36), 36.0, 68.0);
        const QFont nameFont = makePreviewFont(12, QFont::Medium);
        const QFontMetricsF nameFm(nameFont);
        const double totalH = ringSz + 4.0 + pctFm.height() + 5.0 + nameFm.height();
        double y = content.y() + (content.height() - totalH) * 0.5;
        paintPreviewRing(p, QRectF(content.x() + (content.width() - ringSz) * 0.5, y, ringSz, ringSz), dev);
        y += ringSz + 4.0;
        p.setFont(pctFont);
        p.setPen(pctCol);
        p.drawText(QRectF(content.x() + 4.0, y, content.width() - 8.0, pctFm.height()), Qt::AlignCenter, pctText);
        y += pctFm.height() + 5.0;
        p.setFont(nameFont);
        p.setPen(m_engine->fgPrimary());
        p.drawText(QRectF(content.x() + 6.0, y, content.width() - 12.0, nameFm.height()),
                   Qt::AlignCenter, nameFm.elidedText(dev.name, Qt::ElideRight, content.width() - 12.0));
        return;
    }

    const double ringSz = (minimal && customSz)
                              ? std::clamp(std::min(content.width(), content.height()) * 0.56, 36.0, 88.0)
                              : 50.0;
    const double ringX = minimal ? std::round((content.width() - ringSz) * 0.5) : 12.0;
    const double totalRingH = ringSz + 4.0 + pctFm.height();
    const double ringY = content.y() + (content.height() - totalRingH) * 0.5;

    paintPreviewRing(p, QRectF(ringX, ringY, ringSz, ringSz), dev);
    p.setFont(pctFont);
    p.setPen(pctCol);
    p.drawText(QRectF(ringX - 6.0, ringY + ringSz + 4.0, ringSz + 12.0, pctFm.height()), Qt::AlignCenter, pctText);

    if (!minimal) {
        const double infoX = ringX + ringSz + 14.0;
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
                   Qt::AlignLeft | Qt::AlignVCenter, nameFm.elidedText(dev.name, Qt::ElideRight, infoW));
        y += nameFm.height() + 5.0;

        QString statusText = dev.isWiredOnly
                                 ? (dev.isDisconnected ? trText("Disconnected", "Відключено") : trText("Connected", "Підключено"))
                                 : (dev.isCharging ? trText("Charging", "Заряджається")
                                                   : (dev.activeTimeCompact.isEmpty()
                                                          ? trText("Active", "Активно")
                                                          : (trText("Active: ", "Активно: ") + dev.activeTimeCompact)));
        p.setFont(statusFont);
        p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgSecondary());
        p.drawText(QRectF(infoX, y, infoW, statusFm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, statusFm.elidedText(statusText, Qt::ElideRight, infoW));
    }
}

void AppearancePreviewWidget::paintVerticalDetailedPreview(QPainter &p, const QRectF &content,
                                                           const QList<PreviewDevice> &devices,
                                                           bool customSz) const {
    const QFont nameFont = makePreviewFont(12, QFont::Medium);
    const QFont subFont = makePreviewFont(10, QFont::Normal);
    const QFont pctFont = makePreviewFont(13, QFont::Bold);
    const QFontMetricsF nameFm(nameFont);
    const QFontMetricsF subFm(subFont);
    const QFontMetricsF pctFm(pctFont);

    const int count = devices.size();
    const double rowW = std::max(40.0, content.width() - 12.0);
    const double sp = 4.0;
    const double rowH = customSz
                            ? std::clamp((content.height() - 10.0 - std::max(0, count - 1) * sp) / std::max(1, count), 44.0, 72.0)
                            : 56.0;
    const double totalH = count * rowH + std::max(0, count - 1) * sp;
    const double startX = content.x() + (content.width() - rowW) * 0.5;
    const double startY = content.y() + (content.height() - totalH) * 0.5;

    for (int i = 0; i < count; ++i) {
        const PreviewDevice &dev = devices[i];
        const QRectF row(startX, startY + i * (rowH + sp), rowW, rowH);
        const double ringSz = customSz ? std::clamp(rowH * 0.72, 34.0, 48.0) : 42.0;
        const double ringX = row.x() + 8.0;
        const double ringY = row.y() + (row.height() - ringSz) * 0.5;
        paintPreviewRing(p, QRectF(ringX, ringY, ringSz, ringSz), dev);

        const QString pctText = dev.isWiredOnly
                                    ? (dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB"))
                                    : (dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—"));
        const double pctColW = std::max(38.0, pctFm.horizontalAdvance(pctText) + 4.0);
        const QRectF pctRect(row.right() - pctColW - 10.0, row.y(), pctColW, row.height());
        p.setFont(pctFont);
        p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgPrimary());
        p.drawText(pctRect, Qt::AlignRight | Qt::AlignVCenter, pctText);

        const double metaX = ringX + ringSz + 10.0;
        const double metaW = std::max(40.0, pctRect.left() - metaX - 8.0);
        const double totalMetaH = nameFm.height() + 3.0 + subFm.height();
        double my = row.y() + (row.height() - totalMetaH) * 0.5;
        p.setFont(nameFont);
        p.setPen(m_engine->fgPrimary());
        p.drawText(QRectF(metaX, my, metaW, nameFm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, nameFm.elidedText(dev.name, Qt::ElideRight, metaW));
        my += nameFm.height() + 3.0;
        p.setFont(subFont);
        p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgSecondary());
        const QString subText = dev.isCharging ? trText("Charging", "Заряджається") : dev.activeTimeCompact;
        p.drawText(QRectF(metaX, my, metaW, subFm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, subFm.elidedText(subText, Qt::ElideRight, metaW));
    }
}

void AppearancePreviewWidget::paintMultiPreview(QPainter &p, const QRectF &content,
                                                const QList<PreviewDevice> &devices,
                                                const QString &layout, bool minimal, bool customSz) const {
    const QFont pctFont = makePreviewFont(minimal ? 12 : 11, QFont::Medium);
    const QFont capFont = makePreviewFont(10, QFont::Normal);
    const QFontMetricsF pctFm(pctFont);
    const QFontMetricsF capFm(capFont);
    const int count = devices.size();
    const auto plan = WidgetLayoutEngine::computeReflowGrid(count, minimal, layout, content.size(), customSz);

    for (int i = 0; i < count; ++i) {
        const PreviewDevice &dev = devices[i];
        const QRectF slot = WidgetLayoutEngine::slotRectForPlan(i, count, plan, content);
        const double ringSz = plan.ringSize;
        const double spacing = minimal ? 4.0 : 3.0;
        const double capH = minimal ? 0.0 : capFm.height();
        const double totalH = ringSz + spacing + pctFm.height() + (capH > 0.5 ? (spacing + capH) : 0.0);
        double y = slot.y() + (slot.height() - totalH) * 0.5;

        paintPreviewRing(p, QRectF(slot.x() + (slot.width() - ringSz) * 0.5, y, ringSz, ringSz), dev);
        y += ringSz + spacing;

        const QString pctText = dev.isWiredOnly
                                    ? (dev.isDisconnected ? QStringLiteral("—") : QStringLiteral("USB"))
                                    : (dev.hasBattery ? QStringLiteral("%1%").arg(dev.batteryPercent) : QStringLiteral("—"));
        p.setFont(pctFont);
        p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgPrimary());
        p.drawText(QRectF(slot.x(), y, slot.width(), pctFm.height()), Qt::AlignCenter, pctText);
        y += pctFm.height() + spacing;

        if (!minimal) {
            const QString capText = dev.isCharging ? trText("Charging", "Заряд") : (dev.isWiredOnly ? dev.name : dev.activeTimeCompact);
            p.setFont(capFont);
            p.setPen(dev.isCharging ? m_engine->chargingTextColor() : m_engine->fgSecondary());
            p.drawText(QRectF(slot.x() + 1.0, y, slot.width() - 2.0, capFm.height()),
                       Qt::AlignCenter, capFm.elidedText(capText, Qt::ElideRight, slot.width() - 2.0));
        }
    }
}

void AppearancePreviewWidget::paintEvent(QPaintEvent *) {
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

        bool hasRefracted = false;
        if (gp.refraction > 0.005) {
            hasRefracted = LiquidGlassRenderer::renderRefractedBodyWithCache(gp, m_lensField, m_refractedBody);
        }
        LiquidGlassRenderer::paintGlassSurface(p, cardRect, gp, hasRefracted ? &m_refractedBody : nullptr);
    } else {
        QPainterPath cardPath;
        cardPath.addRoundedRect(cardRect, scaledRadius, scaledRadius);
        QColor surf = m_engine->surfaceColor();
        surf.setAlphaF(static_cast<float>(m_engine->glassOpacity()));
        p.fillPath(cardPath, surf);
        p.setPen(QPen(m_engine->neutralBorderColor(), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(cardPath);
    }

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
        paintSinglePreview(p, baseContent, devices[0], minimal, metrics.isCustomSize);
    } else if (!minimal && layout == QLatin1String("vertical")) {
        paintVerticalDetailedPreview(p, baseContent, devices, metrics.isCustomSize);
    } else {
        paintMultiPreview(p, baseContent, devices, layout, minimal, metrics.isCustomSize);
    }
    p.restore();
    p.restore();

    p.setPen(QPen(isLight ? QColor(0xc8, 0xd0, 0xda) : QColor(0x27, 0x2d, 0x38), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(outerRect, 12, 12);
}

} // namespace bw
