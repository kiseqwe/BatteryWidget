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
    explicit AppearancePreviewWidget(ThemeEngine *engine, QWidget *parent = nullptr)
        : QWidget(parent), m_engine(engine) {
        setFixedHeight(112);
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
    }

protected:
    void mouseMoveEvent(QMouseEvent *event) override {
        const QRectF cardRect = previewCardRect();
        m_hovered = cardRect.contains(event->position());
        if (m_hovered) {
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
            if (cardRect.contains(event->position())) {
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

        // Miniature widget capsule centered
        const QRectF cardRect = previewCardRect();
        const bool isLiquid = m_engine->isLiquidGlass();

        if (isLiquid) {
            LiquidGlassParams gp;
            gp.dpr = std::max(1.0, devicePixelRatioF());
            gp.pixelSize = QSize(std::max(2, static_cast<int>(std::lround(cardRect.width() * gp.dpr))),
                                 std::max(2, static_cast<int>(std::lround(cardRect.height() * gp.dpr))));
            gp.cornerRadius = LiquidGlassRenderer::kLiquidRadius;
            gp.refraction = m_engine->refraction();
            gp.glassOpacity = m_engine->glassOpacity();
            gp.isLight = m_engine->isLight();
            gp.surfaceColor = m_engine->surfaceColor();
            gp.borderColor1 = m_engine->borderColor1();
            gp.borderColor2 = m_engine->borderColor2();
            gp.neutralBorderColor = m_engine->neutralBorderColor();
            gp.borderWidth = m_engine->borderWidth();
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
            cardPath.addRoundedRect(cardRect, 14.0, 14.0);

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
                QPen bPen(QBrush(bGrad), m_engine->borderWidth());
                bPen.setJoinStyle(Qt::RoundJoin);
                p.setPen(bPen);
                const double inset = m_engine->borderWidth() * 0.5;
                p.drawRoundedRect(cardRect.adjusted(inset, inset, -inset, -inset), 13.5, 13.5);
            }
        }

        const QColor iconTint(QStringLiteral("#") + m_engine->iconTintHex());
        auto drawMiniSlot = [&](double cx, const QString &icon, const QString &label, bool wired) {
            const double cy = cardRect.top() + 34.0;
            const double r = 19.0;
            p.setPen(QPen(m_engine->ringTrackColor(), 3.2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(QPointF(cx, cy), r, r);

            if (wired) {
                QColor wc = m_engine->ringWiredColor();
                wc.setAlphaF(m_engine->isLight() ? 0.55f : 0.42f);
                p.setPen(QPen(wc, 3.0));
                p.drawEllipse(QPointF(cx, cy), r, r);
            } else {
                QPen arcPen(m_engine->chargingColor(), 3.2, Qt::SolidLine, Qt::RoundCap);
                p.setPen(arcPen);
                p.drawArc(QRectF(cx - r, cy - r, r * 2, r * 2), 90 * 16, -static_cast<int>(0.85 * 360 * 16));
            }

            const QPixmap pm = renderTintedSvg(icon, iconTint, 16);
            p.drawPixmap(QPointF(cx - 8.0, cy - 8.0), pm);

            QFont f = font();
            f.setPixelSize(10);
            f.setWeight(QFont::Medium);
            p.setFont(f);
            p.setPen(wired ? m_engine->fgPrimary() : m_engine->chargingTextColor());
            p.drawText(QRectF(cx - 26.0, cardRect.top() + 57.0, 52.0, 16.0), Qt::AlignCenter, label);
        };

        drawMiniSlot(cardRect.left() + 46.0, QStringLiteral("mouse"), QStringLiteral("95%"), false);
        drawMiniSlot(cardRect.left() + 116.0, QStringLiteral("keyboard"), QStringLiteral("USB"), true);
        drawMiniSlot(cardRect.left() + 186.0, QStringLiteral("webcam"), QStringLiteral("USB"), true);

        p.restore();

        p.setPen(QPen(m_engine->isLight() ? QColor(0xc8, 0xd0, 0xda) : QColor(0x2f, 0x34, 0x3a), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(outerRect, 12, 12);
    }

private:
    QRectF previewCardRect() const {
        return QRectF((width() - 232.0) / 2.0, (height() - 84.0) / 2.0, 232.0, 84.0);
    }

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
    if (dc.provider == QLatin1String("aurora_hid")) {
        return QStringLiteral("Aurora / WLmouse");
    }
    if (dc.provider == QLatin1String("keychron_hid")) {
        return QStringLiteral("Keychron / Lemokey");
    }
    if (dc.provider == QLatin1String("rongyuan_hid")) {
        return QStringLiteral("Akko / MonsGeek");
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
            QLabel#pillBadge[pillVariant="ok"] {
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
        } else if (dev.provider == QLatin1String("logitech_hidpp")) {
            item.badgeText = dev.sourceId.startsWith(QLatin1String("g435:"))
                                 ? QStringLiteral("Logitech G435")
                                 : QStringLiteral("Logitech HID++");
        } else if (dev.provider == QLatin1String("razer_hid")) {
            item.badgeText = QStringLiteral("Razer HID");
        } else if (dev.provider == QLatin1String("hyperx_hid")) {
            item.badgeText = QStringLiteral("HyperX HID");
        } else if (dev.provider == QLatin1String("aurora_hid")) {
            item.badgeText = QStringLiteral("Aurora / WLmouse");
        } else if (dev.provider == QLatin1String("keychron_hid")) {
            item.badgeText = QStringLiteral("Keychron / Lemokey");
        } else if (dev.provider == QLatin1String("rongyuan_hid")) {
            item.badgeText = QStringLiteral("Akko / MonsGeek");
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
            topRow->addWidget(createPill(QStringLiteral("Потрібен udev"), QStringLiteral("warning"), card),
                              0, Qt::AlignVCenter);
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
                QStringLiteral("Немає прав доступу до /dev/hidraw. Додайте udev-правило:\n%1")
                    .arg(item.permissionHint),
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
    m_previewWidget = new AppearancePreviewWidget(m_themeEngine, container);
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
                } else {
                    m_themeStatusLabel->setText(
                        QStringLiteral("Шпалери не знайдено — використано системну тему (%1)").arg(modeText.toLower()));
                }
            } else if (cfg.themeMode == QLatin1String("system")) {
                m_themeStatusLabel->setText(
                    QStringLiteral("Автоматично підлаштовується під KDE · зараз: %1").arg(modeText.toLower()));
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
                m_wallpaperMetaLabel->setText(
                    QStringLiteral("Системний акцент KDE: %1 → %2")
                        .arg(c1.name(QColor::HexRgb).toUpper(), c2.name(QColor::HexRgb).toUpper()));
            } else if (m_themeEngine->hasWallpaper()) {
                m_wallpaperMetaLabel->setText(
                    QStringLiteral("Із шпалер (%1): %2 → %3")
                        .arg(m_themeEngine->wallpaperFileName(),
                             c1.name(QColor::HexRgb).toUpper(),
                             c2.name(QColor::HexRgb).toUpper()));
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

    m_syncingAppearance = false;
}

namespace {

QString themeModeLabel(const QString &mode) {
    if (mode == QLatin1String("wallpaper")) return QStringLiteral("Під шпалери");
    if (mode == QLatin1String("dark"))      return QStringLiteral("Темна");
    if (mode == QLatin1String("light"))     return QStringLiteral("Світла");
    return QStringLiteral("Система");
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
    m_profileSnapshotSummary->setText(
        QStringLiteral("Зараз запишеться: %1 · %2 · Тема: %3 · %4")
            .arg(devsPart, modePart, themeModeLabel(cfg.appearance.themeMode), borderSummaryLabel(cfg.appearance)));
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

    for (const UserConfigProfile &prof : profiles) {
        auto *card = new QFrame(this);
        card->setObjectName(QStringLiteral("deviceCard"));
        auto *cv = new QVBoxLayout(card);
        cv->setContentsMargins(16, 13, 16, 13);
        cv->setSpacing(10);

        // Header row: title + badges + action buttons
        auto *hdr = new QHBoxLayout();
        hdr->setSpacing(8);

        auto *leftCol = new QVBoxLayout();
        leftCol->setSpacing(5);

        auto *titleRow = new QHBoxLayout();
        titleRow->setSpacing(8);
        auto *nameLbl = new QLabel(prof.name, card);
        nameLbl->setObjectName(QStringLiteral("cardTitle"));
        titleRow->addWidget(nameLbl);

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
            m_deviceManager->applyUserProfile(prof);
            updateTabCounters();
            populateTracked();
            populateAvailable();
            syncAppearanceControls();
            updateProfileSnapshotSummary();
            showProfileStatus(QStringLiteral("Профіль «%1» застосовано.").arg(prof.name));
        });

        auto *overwriteBtn = new QPushButton(QStringLiteral("Оновити"), card);
        overwriteBtn->setObjectName(QStringLiteral("secondaryBtn"));
        overwriteBtn->setCursor(Qt::PointingHandCursor);
        overwriteBtn->setToolTip(QStringLiteral("Перезаписати цей профіль поточними девайсами й виглядом віджета"));
        connect(overwriteBtn, &QPushButton::clicked, this, [this, prof]() {
            if (!m_deviceManager) {
                return;
            }
            const auto updated = m_profileStore.saveProfile(prof.name, m_deviceManager->currentConfig(), prof.id);
            if (!updated.has_value()) {
                showProfileStatus(QStringLiteral("Не вдалося оновити профіль."), true);
                return;
            }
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
            updateTabCounters();
            populateProfiles();
            showProfileStatus(QStringLiteral("Профіль «%1» видалено.").arg(prof.name));
        });

        hdr->addWidget(applyBtn, 0, Qt::AlignVCenter);
        hdr->addWidget(overwriteBtn, 0, Qt::AlignVCenter);
        hdr->addWidget(deleteBtn, 0, Qt::AlignVCenter);
        cv->addLayout(hdr);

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
