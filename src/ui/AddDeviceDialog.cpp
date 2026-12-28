#include "ui/AddDeviceDialog.h"

#include "core/ProfileRegistry.h"
#include "core/WebHubLauncher.h"
#include "providers/UsbWiredProvider.h"

#include <QDesktopServices>
#include <QDir>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QTimer>
#include <QUrl>

namespace bw {

namespace {

QIcon iconForType(IconType type) {
    return QIcon(QStringLiteral(":/icons/%1.svg").arg(iconTypeToString(type)));
}

QLabel *createDeviceIconBadge(IconType type, QWidget *parent) {
    auto *badge = new QLabel(parent);
    badge->setObjectName(QStringLiteral("iconBadge"));
    badge->setFixedSize(36, 36);
    badge->setAlignment(Qt::AlignCenter);
    badge->setPixmap(iconForType(type).pixmap(18, 18));
    return badge;
}

QLabel *createPill(const QString &text, const QString &variant, QWidget *parent) {
    auto *lbl = new QLabel(text, parent);
    lbl->setProperty("pillVariant", variant);
    lbl->setObjectName(QStringLiteral("pillBadge"));
    lbl->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    return lbl;
}

QComboBox *createIconCombo(IconType selected, QWidget *parent) {
    auto *cb = new QComboBox(parent);
    cb->setIconSize(QSize(15, 15));
    cb->addItem(iconForType(IconType::Mouse), QStringLiteral("Миша"), static_cast<int>(IconType::Mouse));
    cb->addItem(iconForType(IconType::Keyboard), QStringLiteral("Клавіатура"), static_cast<int>(IconType::Keyboard));
    cb->addItem(iconForType(IconType::Headphones), QStringLiteral("Навушники"), static_cast<int>(IconType::Headphones));
    cb->addItem(iconForType(IconType::Microphone), QStringLiteral("Мікрофон"), static_cast<int>(IconType::Microphone));
    cb->addItem(iconForType(IconType::Webcam), QStringLiteral("Вебкамера"), static_cast<int>(IconType::Webcam));
    cb->addItem(iconForType(IconType::Gamepad), QStringLiteral("Геймпад"), static_cast<int>(IconType::Gamepad));
    cb->addItem(iconForType(IconType::Laptop), QStringLiteral("Ноутбук"), static_cast<int>(IconType::Laptop));
    cb->addItem(iconForType(IconType::Generic), QStringLiteral("Інше"), static_cast<int>(IconType::Generic));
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

AddDeviceDialog::AddDeviceDialog(DeviceManager *deviceManager, QWidget *parent)
    : QDialog(parent), m_deviceManager(deviceManager) {
    setWindowTitle(QStringLiteral("Керування девайсами — BatteryWidget"));
    setWindowIcon(QIcon(QStringLiteral(":/icons/app-icon-128.png")));
    setMinimumSize(660, 520);
    resize(740, 610);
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
    auto *titleLbl = new QLabel(QStringLiteral("Керування девайсами"), headerBar);
    titleLbl->setObjectName(QStringLiteral("dialogTitle"));
    auto *subLbl = new QLabel(QStringLiteral("Пристрої на віджеті та веб-хаби, що відкриваються у Chrome"), headerBar);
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

    m_myDevicesTabBtn = new QPushButton(QStringLiteral("Мої девайси"), tabPill);
    m_myDevicesTabBtn->setObjectName(QStringLiteral("segTabBtn"));
    m_myDevicesTabBtn->setCheckable(true);
    m_myDevicesTabBtn->setCursor(Qt::PointingHandCursor);

    m_addDeviceTabBtn = new QPushButton(QStringLiteral("Додати девайс"), tabPill);
    m_addDeviceTabBtn->setObjectName(QStringLiteral("segTabBtn"));
    m_addDeviceTabBtn->setCheckable(true);
    m_addDeviceTabBtn->setCursor(Qt::PointingHandCursor);

    auto *tabGroup = new QButtonGroup(this);
    tabGroup->setExclusive(true);
    tabGroup->addButton(m_myDevicesTabBtn, 0);
    tabGroup->addButton(m_addDeviceTabBtn, 1);

    tabRow->addWidget(m_myDevicesTabBtn);
    tabRow->addWidget(m_addDeviceTabBtn);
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
    m_manualIconCombo = createIconCombo(IconType::Keyboard, m_manualFormContainer);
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
    outer->addWidget(m_stack, 1);

    // ── Footer Bar ──────────────────────────────────────────────────────────
    outer->addWidget(createDivider(this));
    auto *footerBar = new QWidget(this);
    footerBar->setObjectName(QStringLiteral("footerBar"));
    auto *footerLayout = new QHBoxLayout(footerBar);
    footerLayout->setContentsMargins(20, 12, 20, 14);
    footerLayout->setSpacing(10);

    auto *profilesBtn = new QPushButton(QStringLiteral("Папка профілів…"), footerBar);
    profilesBtn->setObjectName(QStringLiteral("ghostBtn"));
    profilesBtn->setCursor(Qt::PointingHandCursor);
    connect(profilesBtn, &QPushButton::clicked, this, []() {
        const QString dir = ProfileRegistry::userProfilesDir();
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });

    auto *closeBtn = new QPushButton(QStringLiteral("Закрити"), footerBar);
    closeBtn->setObjectName(QStringLiteral("secondaryBtn"));
    closeBtn->setCursor(Qt::PointingHandCursor);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

    footerLayout->addWidget(profilesBtn);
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

    switchTab(0);
    refreshLists();
}

void AddDeviceDialog::applyThemeStyle() {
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
            padding: 6px 14px;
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
    const int clamped = (index == 1) ? 1 : 0;
    m_stack->setCurrentIndex(clamped);
    if (m_myDevicesTabBtn) m_myDevicesTabBtn->setChecked(clamped == 0);
    if (m_addDeviceTabBtn) m_addDeviceTabBtn->setChecked(clamped == 1);
}

void AddDeviceDialog::updateTabCounters() {
    if (!m_myDevicesTabBtn || !m_deviceManager) {
        return;
    }
    const int count = static_cast<int>(m_deviceManager->trackedDevices().size());
    m_myDevicesTabBtn->setText(QStringLiteral("Мої девайси (%1)").arg(count));
}

void AddDeviceDialog::clearLayout(QLayout *layout) {
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }
}

void AddDeviceDialog::refreshLists() {
    m_discoveryInFlight = true;
    m_lastHardware = m_deviceManager ? m_deviceManager->enumerateAllUsbAndHid() : QList<SystemHardwareDevice>{};
    updateTabCounters();
    populateTracked();
    populateAvailable();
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

        topRow->addWidget(createDeviceIconBadge(dc.icon, card), 0, Qt::AlignVCenter);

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
            auto *iconCombo = createIconCombo(dc.icon, card);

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
        item.badgeText = (dev.provider == QLatin1String("upower"))
                             ? QStringLiteral("Bluetooth / UPower")
                             : QStringLiteral("Бездротовий HID");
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
        topRow->addWidget(createDeviceIconBadge(item.icon, card), 0, Qt::AlignVCenter);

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
            auto *iconCombo = createIconCombo(item.icon, card);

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

} // namespace bw
