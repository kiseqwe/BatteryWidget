#include "ui/SettingsWindow.h"

#include "core/AutostartManager.h"
#include "core/ConfigStore.h"
#include "core/DiscoveryCatalog.h"
#include "core/I18n.h"
#include "core/ProfileAutoSwitcher.h"
#include "core/WebHubLauncher.h"
#include "providers/UsbWiredProvider.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QStyle>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace bw {

namespace {

QScrollArea *createCleanScroll(QWidget *parent, QVBoxLayout **outBodyLayout) {
    auto *scroll = new QScrollArea(parent);
    scroll->setObjectName(QStringLiteral("cleanScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFrameShape(QFrame::NoFrame);

    auto *container = new QWidget(scroll);
    container->setObjectName(QStringLiteral("scrollContent"));
    auto *vbox = new QVBoxLayout(container);
    vbox->setContentsMargins(24, 18, 24, 24);
    vbox->setSpacing(14);
    vbox->setAlignment(Qt::AlignTop);
    scroll->setWidget(container);
    if (outBodyLayout) {
        *outBodyLayout = vbox;
    }
    return scroll;
}

QLabel *makePill(const QString &text, const QString &variant, QWidget *parent, bool mono = false) {
    auto *lbl = new QLabel(text, parent);
    lbl->setObjectName(QStringLiteral("pillBadge"));
    lbl->setProperty("pillVariant", variant);
    if (mono) {
        lbl->setProperty("mono", true);
    }
    lbl->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    return lbl;
}

QLabel *makeDeviceIconBadge(IconType type, bool isLight, QWidget *parent) {
    auto *badge = new QLabel(parent);
    badge->setObjectName(QStringLiteral("iconBadge"));
    badge->setFixedSize(38, 38);
    badge->setAlignment(Qt::AlignCenter);
    badge->setPixmap(renderTintedSvgIcon(
        iconTypeToString(type),
        isLight ? QColor(0x1e, 0x29, 0x3b) : QColor(0xf1, 0xf5, 0xf9),
        18));
    return badge;
}

QComboBox *makeIconCombo(IconType selected, bool isLight, QWidget *parent) {
    auto *cb = new QComboBox(parent);
    cb->setIconSize(QSize(15, 15));
    const QColor tint = isLight ? QColor(0x1e, 0x29, 0x3b) : QColor(0xf1, 0xf5, 0xf9);
    const QList<QPair<IconType, QString>> items = {
        {IconType::Mouse,      trText("Mouse", "Миша")},
        {IconType::Keyboard,   trText("Keyboard", "Клавіатура")},
        {IconType::Headphones, trText("Headphones", "Навушники")},
        {IconType::Microphone, trText("Microphone", "Мікрофон")},
        {IconType::Webcam,     trText("Webcam", "Вебкамера")},
        {IconType::Gamepad,    trText("Gamepad", "Геймпад")},
        {IconType::Laptop,     trText("Laptop", "Ноутбук")},
        {IconType::Generic,    trText("Other", "Інше")},
    };
    for (const auto &[type, label] : items) {
        cb->addItem(makeTintedSvgQIcon(iconTypeToString(type), tint, 15), label, static_cast<int>(type));
    }
    const int idx = cb->findData(static_cast<int>(selected));
    if (idx >= 0) cb->setCurrentIndex(idx);
    return cb;
}

QString slugifyDeviceId(const QString &name) {
    QString slug = name.trimmed().toLower();
    slug.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    slug.remove(QRegularExpression(QStringLiteral("^-+|-+$")));
    return slug.isEmpty() ? QStringLiteral("device") : slug;
}

QString providerTagLabel(const DeviceConfig &dc) {
    if (dc.provider == QLatin1String("usb_wired")) {
        return dc.sourceId.compare(QLatin1String("manual"), Qt::CaseInsensitive) == 0
                   ? trText("USB · manual", "USB · вручну")
                   : QStringLiteral("USB · %1").arg(dc.sourceId);
    }
    if (dc.provider == QLatin1String("upower")) return QStringLiteral("Bluetooth / UPower");
    if (dc.provider == QLatin1String("logitech_hidpp")) return QStringLiteral("Logitech HID++");
    if (dc.provider == QLatin1String("razer_hid")) return QStringLiteral("Razer HID");
    if (dc.provider == QLatin1String("hyperx_hid")) return QStringLiteral("HyperX HID");
    if (dc.provider == QLatin1String("steelseries_hid")) return QStringLiteral("SteelSeries HID");
    if (dc.provider == QLatin1String("corsair_hid")) return QStringLiteral("Corsair HID");
    if (dc.provider == QLatin1String("asus_rog_hid")) return QStringLiteral("ASUS ROG HID");
    if (dc.provider == QLatin1String("glorious_egg_hid")) return QStringLiteral("Glorious / Endgame Gear");
    if (dc.provider == QLatin1String("sony_hid")) return QStringLiteral("Sony 2.4 GHz HID");
    if (dc.provider == QLatin1String("aurora_hid")) return QStringLiteral("Aurora / WLmouse");
    if (dc.provider == QLatin1String("keychron_hid")) return QStringLiteral("Keychron / Lemokey");
    if (dc.provider == QLatin1String("rongyuan_hid")) return QStringLiteral("Akko / MonsGeek");
    if (dc.provider == QLatin1String("mchose_hid")) return QStringLiteral("MCHOSE HID");
    return trText("Wireless HID", "Бездротовий HID");
}

QHBoxLayout *makeToggleRow(const QString &title, const QString &subtitle, ToggleSwitch *sw, QWidget *parent) {
    auto *row = new QHBoxLayout();
    row->setSpacing(12);
    auto *col = new QVBoxLayout();
    col->setSpacing(2);
    auto *t = new QLabel(title, parent);
    t->setObjectName(QStringLiteral("fieldLabel"));
    col->addWidget(t);
    if (!subtitle.isEmpty()) {
        auto *s = new QLabel(subtitle, parent);
        s->setObjectName(QStringLiteral("cardSubtitle"));
        s->setWordWrap(true);
        col->addWidget(s);
    }
    row->addLayout(col, 1);
    row->addWidget(sw, 0, Qt::AlignVCenter);
    return row;
}

} // namespace

void SettingsWindow::clearLayout(QLayout *layout) {
    if (!layout) return;
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) w->deleteLater();
        if (QLayout *sub = item->layout()) clearLayout(sub);
        delete item;
    }
}

void SettingsWindow::refreshLists() {
    if (!m_deviceManager) return;
    m_lastHardware = m_deviceManager->enumerateAllUsbAndHid();
    m_discoveryInFlight = true;
    if (m_rescanBtn) {
        m_rescanBtn->setEnabled(false);
        m_rescanBtn->setText(trText("Scanning...", "Пошук…"));
    }
    populateTracked();
    populateAvailable();
    m_deviceManager->requestDiscovery();
}

// ── Section 0: Devices (Tracked + Add Device sub-views) ─────────────────────

void SettingsWindow::buildDevicesPage(QWidget *parent) {
    auto *outer = new QVBoxLayout(parent);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    m_devicesSubStack = new QStackedWidget(parent);

    // Sub-view 0: Tracked Devices
    auto *trackedPage = new QWidget(m_devicesSubStack);
    auto *trackedOuter = new QVBoxLayout(trackedPage);
    trackedOuter->setContentsMargins(0, 0, 0, 0);
    trackedOuter->addWidget(createCleanScroll(trackedPage, &m_trackedLayout));
    m_devicesSubStack->addWidget(trackedPage);

    // Sub-view 1: Add Device
    auto *addPage = new QWidget(m_devicesSubStack);
    auto *addOuter = new QVBoxLayout(addPage);
    addOuter->setContentsMargins(24, 16, 24, 16);
    addOuter->setSpacing(12);

    auto *searchRow = new QHBoxLayout();
    searchRow->setSpacing(8);
    m_searchEdit = new QLineEdit(addPage);
    m_searchEdit->setPlaceholderText(trText(
        "Search by name, bus (USB/HID), or VID:PID...",
        "Пошук за назвою, шиною (USB/HID) або VID:PID…"));
    m_searchEdit->setClearButtonEnabled(true);
    m_rescanBtn = new QPushButton(trText("Rescan", "Оновити список"), addPage);
    m_rescanBtn->setObjectName(QStringLiteral("secondaryBtn"));
    m_rescanBtn->setCursor(Qt::PointingHandCursor);
    searchRow->addWidget(m_searchEdit, 1);
    searchRow->addWidget(m_rescanBtn);
    addOuter->addLayout(searchRow);

    auto *filterRow = new QHBoxLayout();
    m_discoverFilterSeg = new SegmentedControl(addPage);
    m_discoverFilterSeg->addOption(QStringLiteral("all"), trText("All devices", "Усі пристрої"));
    m_discoverFilterSeg->addOption(QStringLiteral("wireless"), trText("Wireless", "Бездротові"));
    m_discoverFilterSeg->addOption(QStringLiteral("usb"), QStringLiteral("USB / HID"));
    m_discoverFilterSeg->setCurrentId(QStringLiteral("all"));
    filterRow->addWidget(m_discoverFilterSeg);
    filterRow->addStretch();
    m_showAllBtn = new QPushButton(trText("Show all", "Показати все"), addPage);
    m_showAllBtn->setObjectName(QStringLiteral("secondaryBtn"));
    m_showAllBtn->setCheckable(true);
    m_showAllBtn->setChecked(m_showAllDevices);
    m_showAllBtn->setCursor(Qt::PointingHandCursor);
    m_showAllBtn->setToolTip(trText(
        "Show raw USB dongles, cables, and all HID interfaces",
        "Показати сирі USB-донгли, кабелі та всі HID-інтерфейси"));
    filterRow->addWidget(m_showAllBtn);
    addOuter->addLayout(filterRow);

    auto *availScroll = new QScrollArea(addPage);
    availScroll->setObjectName(QStringLiteral("cleanScroll"));
    availScroll->setWidgetResizable(true);
    availScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    availScroll->setFrameShape(QFrame::NoFrame);
    auto *availContainer = new QWidget(availScroll);
    availContainer->setObjectName(QStringLiteral("scrollContent"));
    m_availableLayout = new QVBoxLayout(availContainer);
    m_availableLayout->setContentsMargins(0, 2, 4, 2);
    m_availableLayout->setSpacing(8);
    m_availableLayout->setAlignment(Qt::AlignTop);
    availScroll->setWidget(availContainer);
    addOuter->addWidget(availScroll, 1);

    // Collapsible manual device entry card
    auto *manualCard = new QFrame(addPage);
    manualCard->setObjectName(QStringLiteral("subtleCard"));
    auto *manualLay = new QVBoxLayout(manualCard);
    manualLay->setContentsMargins(14, 10, 14, 10);
    manualLay->setSpacing(8);

    m_manualToggleBtn = new QPushButton(
        trText("Add device manually (custom VID:PID or web hub)",
               "Додати пристрій вручну (власний VID:PID або веб-хаб)"),
        manualCard);
    m_manualToggleBtn->setObjectName(QStringLiteral("collapseToggleBtn"));
    m_manualToggleBtn->setCheckable(true);
    m_manualToggleBtn->setCursor(Qt::PointingHandCursor);
    manualLay->addWidget(m_manualToggleBtn);

    m_manualFormContainer = new QWidget(manualCard);
    m_manualFormContainer->setVisible(false);
    auto *mfLay = new QVBoxLayout(m_manualFormContainer);
    mfLay->setContentsMargins(0, 4, 0, 2);
    mfLay->setSpacing(8);

    auto *mRow1 = new QHBoxLayout();
    mRow1->setSpacing(8);
    m_manualNameEdit = new QLineEdit(m_manualFormContainer);
    m_manualNameEdit->setPlaceholderText(trText("Name (e.g. Magger 68HE)", "Назва (напр. Magger 68HE)"));
    m_manualIconCombo = makeIconCombo(IconType::Keyboard, m_isLight, m_manualFormContainer);
    m_manualVidPidEdit = new QLineEdit(m_manualFormContainer);
    m_manualVidPidEdit->setPlaceholderText(trText("VID:PID (optional)", "VID:PID (необов'язково)"));
    m_manualVidPidEdit->setProperty("mono", true);
    m_manualVidPidEdit->setMaximumWidth(175);
    mRow1->addWidget(m_manualNameEdit, 2);
    mRow1->addWidget(m_manualIconCombo, 1);
    mRow1->addWidget(m_manualVidPidEdit, 1);
    mfLay->addLayout(mRow1);

    auto *mRow2 = new QHBoxLayout();
    mRow2->setSpacing(8);
    m_manualUrlEdit = new QLineEdit(m_manualFormContainer);
    m_manualUrlEdit->setPlaceholderText(trText(
        "Chrome web hub URL (e.g. https://luminkey.club/)",
        "URL веб-хабу Chrome (напр. https://luminkey.club/)"));
    auto *manualAddBtn = new QPushButton(trText("Add to widget", "Додати у віджет"), m_manualFormContainer);
    manualAddBtn->setObjectName(QStringLiteral("primaryBtn"));
    manualAddBtn->setCursor(Qt::PointingHandCursor);
    mRow2->addWidget(m_manualUrlEdit, 1);
    mRow2->addWidget(manualAddBtn);
    mfLay->addLayout(mRow2);

    m_manualStatusLbl = new QLabel(m_manualFormContainer);
    m_manualStatusLbl->setObjectName(QStringLiteral("warnText"));
    m_manualStatusLbl->setVisible(false);
    mfLay->addWidget(m_manualStatusLbl);

    manualLay->addWidget(m_manualFormContainer);
    addOuter->addWidget(manualCard);
    m_devicesSubStack->addWidget(addPage);
    outer->addWidget(m_devicesSubStack, 1);

    connect(m_rescanBtn, &QPushButton::clicked, this, &SettingsWindow::refreshLists);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this]() { populateAvailable(); });
    connect(m_discoverFilterSeg, &SegmentedControl::selectionChanged, this, [this](const QString &id) {
        if (id == QLatin1String("wireless")) m_filter = DiscoverFilter::Wireless;
        else if (id == QLatin1String("usb")) m_filter = DiscoverFilter::UsbHid;
        else m_filter = DiscoverFilter::All;
        populateAvailable();
    });
    connect(m_showAllBtn, &QPushButton::toggled, this, [this](bool checked) {
        m_showAllDevices = checked;
        populateAvailable();
    });
    connect(m_manualToggleBtn, &QPushButton::toggled, this, [this](bool checked) {
        m_manualFormContainer->setVisible(checked);
    });
    connect(manualAddBtn, &QPushButton::clicked, this, [this]() {
        m_manualStatusLbl->setVisible(false);
        const QString name = m_manualNameEdit->text().trimmed();
        if (name.isEmpty()) {
            m_manualStatusLbl->setText(trText("Please enter a device name.", "Вкажіть назву пристрою."));
            m_manualStatusLbl->setVisible(true);
            return;
        }
        QString normalizedUrl;
        const QString rawUrl = m_manualUrlEdit->text().trimmed();
        if (!rawUrl.isEmpty()) {
            normalizedUrl = WebHubLauncher::normalizeHubUrl(rawUrl);
            if (normalizedUrl.isEmpty()) {
                m_manualStatusLbl->setText(trText(
                    "Invalid URL (use http:// or https://).",
                    "Некоректний URL (використовуйте http:// або https://)."));
                m_manualStatusLbl->setVisible(true);
                return;
            }
        }
        QString sourceId = QStringLiteral("manual");
        const QString rawVidPid = m_manualVidPidEdit->text().trimmed();
        if (!rawVidPid.isEmpty()) {
            uint16_t vid = 0, pid = 0;
            if (!UsbWiredProvider::parseVidPid(rawVidPid, vid, pid)) {
                m_manualStatusLbl->setText(trText(
                    "Invalid VID:PID format (example: 19f5:fe24).",
                    "Некоректний формат VID:PID (приклад: 19f5:fe24)."));
                m_manualStatusLbl->setVisible(true);
                return;
            }
            sourceId = UsbWiredProvider::formatVidPid(vid, pid);
        }

        QSet<QString> existing;
        for (const DeviceConfig &dc : m_deviceManager->trackedDevices()) existing.insert(dc.id);
        const QString baseId = (sourceId == QLatin1String("manual"))
                                   ? (QStringLiteral("wired:") + slugifyDeviceId(name))
                                   : (QStringLiteral("usb:") + sourceId);
        QString uid = baseId;
        int suffix = 2;
        while (existing.contains(uid)) uid = QStringLiteral("%1-%2").arg(baseId).arg(suffix++);

        DeviceConfig cfg;
        cfg.id = uid;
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
            setDevicesSubView(false);
            populateTracked();
            populateAvailable();
            showToast(trText("Added \"%1\"", "Додано «%1»").arg(name));
        }
    });
}

void SettingsWindow::populateTracked() {
    clearLayout(m_trackedLayout);
    if (!m_deviceManager) return;

    const QList<DeviceConfig> tracked = m_deviceManager->trackedDevices();
    if (tracked.isEmpty()) {
        auto *emptyCard = new SettingCard(
            trText("No devices added yet", "Ще немає доданих девайсів"),
            trText("Click \"+ Add device\" above to discover wireless mice, keyboards, headsets, or USB devices.",
                   "Натисніть «+ Додати пристрій» угорі, щоб знайти бездротові миші, клавіатури, навушники або USB-пристрої."));
        auto *addBtn = new QPushButton(trText("+ Find devices", "+ Знайти пристрої"), emptyCard);
        addBtn->setObjectName(QStringLiteral("primaryBtn"));
        addBtn->setCursor(Qt::PointingHandCursor);
        addBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        connect(addBtn, &QPushButton::clicked, this, [this]() { setDevicesSubView(true); });
        emptyCard->bodyLayout()->addWidget(addBtn);
        m_trackedLayout->addWidget(emptyCard);
        return;
    }

    for (int i = 0; i < tracked.size(); ++i) {
        const DeviceConfig &dc = tracked[i];
        const QModelIndex idx = m_deviceManager->index(i, 0);
        const bool wiredOnly = m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool();
        const bool hasBat = m_deviceManager->data(idx, DeviceManager::HasBatteryRole).toBool();
        const int pct = m_deviceManager->data(idx, DeviceManager::BatteryPercentRole).toInt();
        const bool charging = m_deviceManager->data(idx, DeviceManager::IsChargingRole).toBool();
        const bool disconn = m_deviceManager->data(idx, DeviceManager::IsDisconnectedRole).toBool();
        const QString stateLabel = m_deviceManager->data(idx, DeviceManager::StateLabelRole).toString();
        const QString hubHost = m_deviceManager->data(idx, DeviceManager::HubHostRole).toString();
        const QString pollingText = m_deviceManager->data(idx, DeviceManager::PollingTextRole).toString();

        auto *card = new QFrame();
        card->setObjectName(QStringLiteral("deviceCard"));
        auto *cardCol = new QVBoxLayout(card);
        cardCol->setContentsMargins(14, 12, 14, 12);
        cardCol->setSpacing(10);

        auto *topRow = new QHBoxLayout();
        topRow->setSpacing(12);
        topRow->addWidget(makeDeviceIconBadge(dc.icon, m_isLight, card), 0, Qt::AlignVCenter);

        auto *infoCol = new QVBoxLayout();
        infoCol->setSpacing(4);

        auto *titleRow = new QHBoxLayout();
        titleRow->setSpacing(8);
        auto *nameLbl = new QLabel(dc.displayName, card);
        nameLbl->setObjectName(QStringLiteral("cardTitle"));
        titleRow->addWidget(nameLbl);

        if (!wiredOnly && hasBat) {
            const QString variant = charging ? QStringLiteral("positive")
                                             : (pct <= 20 ? QStringLiteral("warning") : QStringLiteral("neutral"));
            titleRow->addWidget(makePill(QStringLiteral("%1%").arg(pct), variant, card, true));
        } else {
            titleRow->addWidget(makePill(stateLabel, disconn ? QStringLiteral("muted") : QStringLiteral("neutral"), card));
        }
        if (!pollingText.isEmpty()) {
            titleRow->addWidget(makePill(pollingText, QStringLiteral("neutral"), card, true));
        }
        titleRow->addStretch();
        infoCol->addLayout(titleRow);

        QStringList metaParts = {providerTagLabel(dc)};
        if (!hubHost.isEmpty()) metaParts.append(trText("Hub: ", "Хаб: ") + hubHost);
        auto *subLbl = new QLabel(metaParts.join(QStringLiteral(" · ")), card);
        subLbl->setObjectName(QStringLiteral("cardSubtitle"));
        infoCol->addWidget(subLbl);

        if (!wiredOnly && hasBat) {
            auto *bar = new QProgressBar(card);
            bar->setObjectName(QStringLiteral("batBar"));
            bar->setRange(0, 100);
            bar->setValue(std::clamp(pct, 0, 100));
            bar->setTextVisible(false);
            bar->setFixedHeight(5);
            bar->setMaximumWidth(220);
            if (!charging && pct <= 15) bar->setProperty("level", QStringLiteral("low"));
            else if (!charging && pct <= 30) bar->setProperty("level", QStringLiteral("warn"));
            infoCol->addWidget(bar);
        }

        topRow->addLayout(infoCol, 1);

        // Action buttons
        auto *btnRow = new QHBoxLayout();
        btnRow->setSpacing(6);
        if (!dc.hubUrl.isEmpty()) {
            auto *hubBtn = new QPushButton(trText("Hub", "Хаб"), card);
            hubBtn->setObjectName(QStringLiteral("ghostBtn"));
            hubBtn->setCursor(Qt::PointingHandCursor);
            connect(hubBtn, &QPushButton::clicked, this, [this, id = dc.id]() {
                m_deviceManager->openDeviceHub(id);
            });
            btnRow->addWidget(hubBtn);
        }
        const bool isEditing = (m_editingDeviceId == dc.id);
        auto *editBtn = new QPushButton(
            isEditing ? trText("Collapse", "Згорнути") : trText("Edit", "Змінити"), card);
        editBtn->setObjectName(QStringLiteral("secondaryBtn"));
        editBtn->setCursor(Qt::PointingHandCursor);
        connect(editBtn, &QPushButton::clicked, this, [this, id = dc.id]() {
            m_editingDeviceId = (m_editingDeviceId == id) ? QString() : id;
            populateTracked();
        });
        btnRow->addWidget(editBtn);

        auto *rmBtn = new QPushButton(trText("Remove", "Видалити"), card);
        rmBtn->setObjectName(QStringLiteral("dangerBtn"));
        rmBtn->setCursor(Qt::PointingHandCursor);
        connect(rmBtn, &QPushButton::clicked, this, [this, id = dc.id, name = dc.displayName]() {
            if (m_editingDeviceId == id) m_editingDeviceId.clear();
            m_deviceManager->removeDevice(id);
            populateTracked();
            populateAvailable();
            showToast(trText("Removed \"%1\"", "Видалено «%1»").arg(name));
        });
        btnRow->addWidget(rmBtn);
        topRow->addLayout(btnRow);
        cardCol->addLayout(topRow);

        // Inline edit drawer
        if (isEditing) {
            auto *editRow1 = new QHBoxLayout();
            editRow1->setSpacing(8);
            auto *nameEdit = new QLineEdit(dc.displayName, card);
            auto *iconCombo = makeIconCombo(dc.icon, m_isLight, card);
            editRow1->addWidget(nameEdit, 2);
            editRow1->addWidget(iconCombo, 1);
            cardCol->addLayout(editRow1);

            auto *editRow2 = new QHBoxLayout();
            editRow2->setSpacing(8);
            auto *urlEdit = new QLineEdit(dc.hubUrl, card);
            urlEdit->setPlaceholderText(trText("Chrome web hub URL (optional)", "URL веб-хабу Chrome (необов'язково)"));
            editRow2->addWidget(urlEdit, 1);

            if (!wiredOnly) {
                auto *resetCycleBtn = new QPushButton(trText("Reset cycle", "Скинути цикл"), card);
                resetCycleBtn->setObjectName(QStringLiteral("ghostBtn"));
                resetCycleBtn->setCursor(Qt::PointingHandCursor);
                connect(resetCycleBtn, &QPushButton::clicked, this, [this, id = dc.id]() {
                    m_deviceManager->resetDeviceCycle(id);
                    showToast(trText("Discharge cycle reset", "Цикл розряду скинуто"));
                });
                editRow2->addWidget(resetCycleBtn);
            }

            auto *saveBtn = new QPushButton(trText("Save", "Зберегти"), card);
            saveBtn->setObjectName(QStringLiteral("primaryBtn"));
            saveBtn->setCursor(Qt::PointingHandCursor);
            editRow2->addWidget(saveBtn);
            cardCol->addLayout(editRow2);

            connect(saveBtn, &QPushButton::clicked, this, [this, id = dc.id, nameEdit, iconCombo, urlEdit]() {
                const QString newName = nameEdit->text().trimmed();
                if (newName.isEmpty()) {
                    showToast(trText("Name cannot be empty", "Назва не може бути порожньою"), true);
                    return;
                }
                const QString rawUrl = urlEdit->text().trimmed();
                if (!rawUrl.isEmpty() && WebHubLauncher::normalizeHubUrl(rawUrl).isEmpty()) {
                    showToast(trText("Invalid web hub URL", "Некоректний URL веб-хабу"), true);
                    return;
                }
                m_deviceManager->updateDeviceMeta(
                    id, newName, static_cast<IconType>(iconCombo->currentData().toInt()), rawUrl, true);
                m_editingDeviceId.clear();
                populateTracked();
                showToast(trText("Changes saved", "Зміни збережено"));
            });
        }

        m_trackedLayout->addWidget(card);
    }
}

void SettingsWindow::populateAvailable() {
    clearLayout(m_availableLayout);
    if (!m_deviceManager) return;

    const QList<AvailableDeviceEntry> items = DiscoveryCatalog::build(
        m_deviceManager->trackedDevices(),
        m_lastDiscovered,
        m_lastHardware,
        m_showAllDevices,
        m_deviceManager->trackedWirelessVidPids());

    const QString query = m_searchEdit ? m_searchEdit->text().trimmed().toLower() : QString();
    int visibleCount = 0;

    for (const AvailableDeviceEntry &it : items) {
        if (m_filter == DiscoverFilter::Wireless && !it.isWireless) continue;
        if (m_filter == DiscoverFilter::UsbHid && !it.isUsbHid) continue;
        if (!query.isEmpty()) {
            const QString hay = (it.name + QLatin1Char(' ') + it.subtitle + QLatin1Char(' ') +
                                 it.badgeText + QLatin1Char(' ') + it.secondaryBadge).toLower();
            if (!hay.contains(query)) continue;
        }
        ++visibleCount;

        auto *card = new QFrame();
        card->setObjectName(QStringLiteral("deviceCard"));
        auto *cardCol = new QVBoxLayout(card);
        cardCol->setContentsMargins(12, 10, 12, 10);
        cardCol->setSpacing(8);

        auto *row = new QHBoxLayout();
        row->setSpacing(10);
        row->addWidget(makeDeviceIconBadge(it.icon, m_isLight, card));

        auto *metaCol = new QVBoxLayout();
        metaCol->setSpacing(3);
        auto *tRow = new QHBoxLayout();
        tRow->setSpacing(6);
        auto *nameLbl = new QLabel(it.name, card);
        nameLbl->setObjectName(QStringLiteral("cardTitle"));
        tRow->addWidget(nameLbl);
        if (!it.badgeText.isEmpty()) {
            tRow->addWidget(makePill(it.badgeText, QStringLiteral("positive"), card, true));
        }
        if (!it.secondaryBadge.isEmpty()) {
            tRow->addWidget(makePill(it.secondaryBadge, QStringLiteral("neutral"), card, true));
        }
        if (it.isRawDuplicate) {
            tRow->addWidget(makePill(trText("Raw USB", "Сирий USB"), QStringLiteral("warning"), card));
        }
        tRow->addStretch();
        metaCol->addLayout(tRow);

        auto *subLbl = new QLabel(it.permissionDenied ? it.permissionHint : it.subtitle, card);
        subLbl->setObjectName(it.permissionDenied ? QStringLiteral("warnText") : QStringLiteral("cardSubtitle"));
        subLbl->setWordWrap(true);
        metaCol->addWidget(subLbl);
        row->addLayout(metaCol, 1);

        if (it.alreadyAdded) {
            row->addWidget(makePill(trText("Added", "Додано"), QStringLiteral("muted"), card));
        } else if (!it.permissionDenied) {
            const bool isCfg = (m_configuringAvailableKey == it.key);
            auto *addBtn = new QPushButton(
                isCfg ? trText("Cancel", "Скасувати") : trText("Add", "Додати"), card);
            addBtn->setObjectName(isCfg ? QStringLiteral("secondaryBtn") : QStringLiteral("primaryBtn"));
            addBtn->setCursor(Qt::PointingHandCursor);
            connect(addBtn, &QPushButton::clicked, this, [this, key = it.key]() {
                m_configuringAvailableKey = (m_configuringAvailableKey == key) ? QString() : key;
                populateAvailable();
            });
            row->addWidget(addBtn);
        }
        cardCol->addLayout(row);

        if (m_configuringAvailableKey == it.key && !it.alreadyAdded) {
            auto *cfgRow1 = new QHBoxLayout();
            cfgRow1->setSpacing(8);
            auto *nEdit = new QLineEdit(it.name, card);
            auto *iCombo = makeIconCombo(it.icon, m_isLight, card);
            cfgRow1->addWidget(nEdit, 2);
            cfgRow1->addWidget(iCombo, 1);
            cardCol->addLayout(cfgRow1);

            auto *cfgRow2 = new QHBoxLayout();
            cfgRow2->setSpacing(8);
            auto *uEdit = new QLineEdit(it.defaultHubUrl, card);
            uEdit->setPlaceholderText(trText("Chrome web hub URL (optional)", "URL веб-хабу Chrome (необов'язково)"));
            auto *confirmBtn = new QPushButton(trText("Confirm", "Підтвердити"), card);
            confirmBtn->setObjectName(QStringLiteral("primaryBtn"));
            confirmBtn->setCursor(Qt::PointingHandCursor);
            cfgRow2->addWidget(uEdit, 1);
            cfgRow2->addWidget(confirmBtn);
            cardCol->addLayout(cfgRow2);

            connect(confirmBtn, &QPushButton::clicked, this, [this, it, nEdit, iCombo, uEdit]() {
                const QString name = nEdit->text().trimmed();
                if (name.isEmpty()) {
                    showToast(trText("Name cannot be empty", "Назва не може бути порожньою"), true);
                    return;
                }
                const QString rawUrl = uEdit->text().trimmed();
                QString normalizedUrl;
                if (!rawUrl.isEmpty()) {
                    normalizedUrl = WebHubLauncher::normalizeHubUrl(rawUrl);
                    if (normalizedUrl.isEmpty()) {
                        showToast(trText("Invalid URL (use http:// or https://)",
                                         "Некоректний URL (використовуйте http:// або https://)"), true);
                        return;
                    }
                }
                QSet<QString> existing;
                for (const DeviceConfig &dc : m_deviceManager->trackedDevices()) existing.insert(dc.id);
                QString uid = it.id;
                int suffix = 2;
                while (existing.contains(uid)) uid = QStringLiteral("%1-%2").arg(it.id).arg(suffix++);

                DeviceConfig cfg;
                cfg.id = uid;
                cfg.provider = it.provider;
                cfg.sourceId = it.sourceId;
                cfg.displayName = name;
                cfg.icon = static_cast<IconType>(iCombo->currentData().toInt());
                cfg.hubUrl = normalizedUrl;
                if (m_deviceManager->addDevice(cfg)) {
                    m_configuringAvailableKey.clear();
                    setDevicesSubView(false);
                    populateTracked();
                    populateAvailable();
                    showToast(trText("Added \"%1\"", "Додано «%1»").arg(name));
                }
            });
        }

        m_availableLayout->addWidget(card);
    }

    if (visibleCount == 0) {
        auto *lbl = new QLabel(
            m_discoveryInFlight
                ? trText("Scanning connected devices...", "Сканування підключених пристроїв…")
                : trText("No devices match this filter. Try another query or add manually below.",
                         "За цим фільтром пристроїв не знайдено. Спробуйте інший запит або додайте вручну нижче."),
            nullptr);
        lbl->setObjectName(QStringLiteral("sectionHint"));
        lbl->setWordWrap(true);
        m_availableLayout->addWidget(lbl);
    }
}

// ── Section 1: Appearance ───────────────────────────────────────────────────

void SettingsWindow::buildAppearancePage(QWidget *parent) {
    auto *outer = new QVBoxLayout(parent);
    outer->setContentsMargins(0, 0, 0, 0);
    QVBoxLayout *vbox = nullptr;
    outer->addWidget(createCleanScroll(parent, &vbox));

    // 1. Live Interactive Preview
    m_previewWidget = new AppearancePreviewWidget(m_deviceManager, m_themeEngine, parent);
    vbox->addWidget(m_previewWidget);

    // 2. Glass Material Card
    auto *glassCard = new SettingCard(
        trText("Glass material", "Матеріал скла"),
        trText("Optical backdrop refraction or classic translucent frosted glass",
               "Оптичне заломлення фону або класичне напівпрозоре матове скло"));
    m_glassStyleSeg = new SegmentedControl(glassCard);
    m_glassStyleSeg->addOption(QStringLiteral("liquid"), QStringLiteral("Liquid Glass"));
    m_glassStyleSeg->addOption(QStringLiteral("classic"), trText("Classic", "Класичне"));
    connect(m_glassStyleSeg, &SegmentedControl::selectionChanged, this, [this](const QString &key) {
        if (m_syncingControls || !m_deviceManager) return;
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.glassStyle = key;
        updateAppearance(cfg);
    });
    glassCard->headerLayout()->addWidget(m_glassStyleSeg);

    m_refractionRowWidget = new QWidget(glassCard);
    auto *refrRow = new QHBoxLayout(m_refractionRowWidget);
    refrRow->setContentsMargins(0, 0, 0, 0);
    refrRow->setSpacing(12);
    auto *refrLbl = new QLabel(trText("Refraction", "Заломлення"), m_refractionRowWidget);
    refrLbl->setObjectName(QStringLiteral("fieldLabel"));
    refrLbl->setFixedWidth(112);
    m_refractionSlider = new QSlider(Qt::Horizontal, m_refractionRowWidget);
    m_refractionSlider->setRange(0, 100);
    m_refractionSlider->setSingleStep(5);
    m_refractionSlider->setCursor(Qt::PointingHandCursor);
    m_refractionValueLbl = makePill(QStringLiteral("65%"), QStringLiteral("neutral"), m_refractionRowWidget, true);
    m_refractionValueLbl->setMinimumWidth(46);
    m_refractionValueLbl->setAlignment(Qt::AlignCenter);
    connect(m_refractionSlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_syncingControls || !m_deviceManager) return;
        m_refractionValueLbl->setText(QStringLiteral("%1%").arg(val));
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.refraction = val / 100.0;
        updateAppearance(cfg);
    });
    refrRow->addWidget(refrLbl);
    refrRow->addWidget(m_refractionSlider, 1);
    refrRow->addWidget(m_refractionValueLbl);
    glassCard->bodyLayout()->addWidget(m_refractionRowWidget);

    auto *opRow = new QHBoxLayout();
    opRow->setSpacing(12);
    auto *opLbl = new QLabel(trText("Glass density", "Щільність скла"), glassCard);
    opLbl->setObjectName(QStringLiteral("fieldLabel"));
    opLbl->setFixedWidth(112);
    m_opacitySlider = new QSlider(Qt::Horizontal, glassCard);
    m_opacitySlider->setRange(15, 90);
    m_opacitySlider->setSingleStep(2);
    m_opacitySlider->setCursor(Qt::PointingHandCursor);
    m_opacityValueLbl = makePill(QStringLiteral("60%"), QStringLiteral("neutral"), glassCard, true);
    m_opacityValueLbl->setMinimumWidth(46);
    m_opacityValueLbl->setAlignment(Qt::AlignCenter);
    connect(m_opacitySlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_syncingControls || !m_deviceManager) return;
        m_opacityValueLbl->setText(QStringLiteral("%1%").arg(val));
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.glassOpacity = val / 100.0;
        updateAppearance(cfg);
    });
    opRow->addWidget(opLbl);
    opRow->addWidget(m_opacitySlider, 1);
    opRow->addWidget(m_opacityValueLbl);
    glassCard->bodyLayout()->addLayout(opRow);
    vbox->addWidget(glassCard);

    // 3. Theme Card
    auto *themeCard = new SettingCard(trText("Theme", "Тема оформлення"));
    auto *refreshEnvBtn = new QPushButton(trText("Refresh from wallpaper", "Оновити зі шпалер"), themeCard);
    refreshEnvBtn->setObjectName(QStringLiteral("ghostBtn"));
    refreshEnvBtn->setCursor(Qt::PointingHandCursor);
    connect(refreshEnvBtn, &QPushButton::clicked, this, [this]() {
        if (m_themeEngine) {
            m_themeEngine->refreshFromEnvironment();
            showToast(trText("Theme and wallpaper refreshed", "Тему та шпалери оновлено"));
        }
    });
    themeCard->headerLayout()->addWidget(refreshEnvBtn);

    m_themeModeSeg = new SegmentedControl(themeCard);
    m_themeModeSeg->addOption(QStringLiteral("system"), trText("System", "Система"));
    m_themeModeSeg->addOption(QStringLiteral("wallpaper"), trText("Wallpaper", "Під шпалери"));
    m_themeModeSeg->addOption(QStringLiteral("dark"), trText("Dark", "Темна"));
    m_themeModeSeg->addOption(QStringLiteral("light"), trText("Light", "Світла"));
    connect(m_themeModeSeg, &SegmentedControl::selectionChanged, this, [this](const QString &key) {
        if (m_syncingControls || !m_deviceManager) return;
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.themeMode = key;
        if (key == QLatin1String("wallpaper") && cfg.gradientSource == QLatin1String("preset")) {
            cfg.gradientSource = QStringLiteral("wallpaper");
        }
        updateAppearance(cfg);
    });
    themeCard->bodyLayout()->addWidget(m_themeModeSeg, 0, Qt::AlignLeft);

    m_themeStatusLbl = new QLabel(themeCard);
    m_themeStatusLbl->setObjectName(QStringLiteral("cardSubtitle"));
    m_themeStatusLbl->setWordWrap(true);
    themeCard->bodyLayout()->addWidget(m_themeStatusLbl);
    vbox->addWidget(themeCard);

    // 4. Gradient Border Card
    auto *borderCard = new SettingCard(trText("Gradient border", "Градієнтна обводка"));

    auto *styleRow = new QHBoxLayout();
    styleRow->setSpacing(10);
    auto *styleLbl = new QLabel(trText("Intensity", "Інтенсивність"), borderCard);
    styleLbl->setObjectName(QStringLiteral("fieldLabel"));
    styleLbl->setFixedWidth(112);
    m_borderStyleSeg = new SegmentedControl(borderCard);
    m_borderStyleSeg->addOption(QStringLiteral("off"), trText("Off", "Вимкнено"));
    m_borderStyleSeg->addOption(QStringLiteral("subtle"), trText("Subtle", "Тонка"));
    m_borderStyleSeg->addOption(QStringLiteral("vivid"), trText("Vivid", "Яскрава"));
    connect(m_borderStyleSeg, &SegmentedControl::selectionChanged, this, [this](const QString &key) {
        if (m_syncingControls || !m_deviceManager) return;
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.borderStyle = key;
        updateAppearance(cfg);
    });
    styleRow->addWidget(styleLbl);
    styleRow->addWidget(m_borderStyleSeg);
    styleRow->addStretch();
    borderCard->bodyLayout()->addLayout(styleRow);

    auto *srcRow = new QHBoxLayout();
    srcRow->setSpacing(10);
    auto *srcLbl = new QLabel(trText("Color source", "Джерело кольору"), borderCard);
    srcLbl->setObjectName(QStringLiteral("fieldLabel"));
    srcLbl->setFixedWidth(112);
    m_gradientSourceSeg = new SegmentedControl(borderCard);
    m_gradientSourceSeg->addOption(QStringLiteral("preset"), trText("Preset", "Пресет"));
    m_gradientSourceSeg->addOption(QStringLiteral("wallpaper"), trText("Wallpaper", "Зі шпалер"));
    m_gradientSourceSeg->addOption(QStringLiteral("system"), trText("System", "Система"));
    m_gradientSourceSeg->addOption(QStringLiteral("custom"), trText("Custom", "Свої"));
    connect(m_gradientSourceSeg, &SegmentedControl::selectionChanged, this, [this](const QString &key) {
        if (m_syncingControls || !m_deviceManager) return;
        AppearanceConfig cfg = m_deviceManager->appearance();
        cfg.gradientSource = key;
        if (cfg.borderStyle == QLatin1String("off")) cfg.borderStyle = QStringLiteral("subtle");
        updateAppearance(cfg);
    });
    srcRow->addWidget(srcLbl);
    srcRow->addWidget(m_gradientSourceSeg);
    srcRow->addStretch();
    borderCard->bodyLayout()->addLayout(srcRow);

    // Preset grid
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
            if (cfg.borderStyle == QLatin1String("off")) cfg.borderStyle = QStringLiteral("subtle");
            updateAppearance(cfg);
        });
        m_presetButtons.insert(pr.id, btn);
        presetGrid->addWidget(btn, i / 4, i % 4);
    }
    borderCard->bodyLayout()->addWidget(m_presetSection);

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
        const QColor c = QColorDialog::getColor(QColor(cfg.customColor1), this, trText("Gradient color 1", "Колір 1 градієнта"));
        if (c.isValid()) {
            cfg.customColor1 = c.name(QColor::HexRgb).toLower();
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
        const QColor c = QColorDialog::getColor(QColor(cfg.customColor2), this, trText("Gradient color 2", "Колір 2 градієнта"));
        if (c.isValid()) {
            cfg.customColor2 = c.name(QColor::HexRgb).toLower();
            cfg.gradientSource = QStringLiteral("custom");
            updateAppearance(cfg);
        }
    });
    customRow->addWidget(m_customColor1Btn);
    customRow->addWidget(m_customColor2Btn);
    customRow->addStretch();
    borderCard->bodyLayout()->addWidget(m_customColorSection);

    // Wallpaper palette swatch row
    m_wallpaperInfoSection = new QWidget(borderCard);
    auto *wpRow = new QHBoxLayout(m_wallpaperInfoSection);
    wpRow->setContentsMargins(0, 2, 0, 0);
    wpRow->setSpacing(8);
    m_wallpaperSwatch1 = new QLabel(m_wallpaperInfoSection);
    m_wallpaperSwatch1->setFixedSize(16, 16);
    m_wallpaperSwatch2 = new QLabel(m_wallpaperInfoSection);
    m_wallpaperSwatch2->setFixedSize(16, 16);
    m_wallpaperMetaLbl = new QLabel(m_wallpaperInfoSection);
    m_wallpaperMetaLbl->setObjectName(QStringLiteral("cardSubtitle"));
    m_wallpaperMetaLbl->setWordWrap(true);
    wpRow->addWidget(m_wallpaperSwatch1);
    wpRow->addWidget(m_wallpaperSwatch2);
    wpRow->addWidget(m_wallpaperMetaLbl, 1);
    borderCard->bodyLayout()->addWidget(m_wallpaperInfoSection);

    vbox->addWidget(borderCard);
}

// ── Section 2: Widget & FPS ─────────────────────────────────────────────────

void SettingsWindow::buildWidgetFpsPage(QWidget *parent) {
    auto *outer = new QVBoxLayout(parent);
    outer->setContentsMargins(0, 0, 0, 0);
    QVBoxLayout *vbox = nullptr;
    outer->addWidget(createCleanScroll(parent, &vbox));

    // 1. Display, Layout & Free Resize Card
    auto *layoutCard = new SettingCard(
        trText("Display & size", "Відображення і розмір"),
        trText("Drag any edge or corner of the widget to resize freely; double-click an edge to reset",
               "Тягніть будь-який край або кут віджета для вільного ресайзу; подвійний клік по краю скидає розмір"));

    auto *modeRow = new QHBoxLayout();
    modeRow->setSpacing(10);
    auto *modeLbl = new QLabel(trText("Mode", "Режим"), layoutCard);
    modeLbl->setObjectName(QStringLiteral("fieldLabel"));
    modeLbl->setFixedWidth(112);
    m_displayModeSeg = new SegmentedControl(layoutCard);
    m_displayModeSeg->addOption(QStringLiteral("detailed"), trText("Detailed", "Детальний"));
    m_displayModeSeg->addOption(QStringLiteral("minimal"), trText("Minimal", "Мінімалізм"));
    connect(m_displayModeSeg, &SegmentedControl::selectionChanged, this, [this](const QString &id) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setMinimalMode(id == QLatin1String("minimal"));
    });
    modeRow->addWidget(modeLbl);
    modeRow->addWidget(m_displayModeSeg);
    modeRow->addStretch();
    layoutCard->bodyLayout()->addLayout(modeRow);

    auto *layRow = new QHBoxLayout();
    layRow->setSpacing(10);
    auto *layLbl = new QLabel(trText("Layout", "Макет"), layoutCard);
    layLbl->setObjectName(QStringLiteral("fieldLabel"));
    layLbl->setFixedWidth(112);
    m_layoutModeSeg = new SegmentedControl(layoutCard);
    m_layoutModeSeg->addOption(QStringLiteral("horizontal"), trText("Horizontal", "Горизонтальний"));
    m_layoutModeSeg->addOption(QStringLiteral("vertical"), trText("Vertical", "Вертикальний"));
    m_layoutModeSeg->addOption(QStringLiteral("grid"), trText("2×N Grid", "Сітка 2×N"));
    connect(m_layoutModeSeg, &SegmentedControl::selectionChanged, this, [this](const QString &id) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setLayoutMode(id);
    });
    layRow->addWidget(layLbl);
    layRow->addWidget(m_layoutModeSeg);
    layRow->addStretch();
    layoutCard->bodyLayout()->addLayout(layRow);

    auto *monRow = new QHBoxLayout();
    monRow->setSpacing(10);
    auto *monLbl = new QLabel(trText("Monitor", "Монітор"), layoutCard);
    monLbl->setObjectName(QStringLiteral("fieldLabel"));
    monLbl->setFixedWidth(112);
    m_monitorCombo = new QComboBox(layoutCard);
    m_monitorCombo->setCursor(Qt::PointingHandCursor);
    connect(m_monitorCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_syncingControls || !m_deviceManager || index < 0) return;
        const QString target = m_monitorCombo->itemData(index).toString();
        m_deviceManager->setScreenName(target);
        const QString label = target.isEmpty()
                                  ? trText("primary monitor", "основний монітор")
                                  : target;
        showToast(trText("Widget moved to %1", "Віджет переміщено на %1").arg(label));
    });
    monRow->addWidget(monLbl);
    monRow->addWidget(m_monitorCombo, 1);
    layoutCard->bodyLayout()->addLayout(monRow);

    auto *scaleRow = new QHBoxLayout();
    scaleRow->setSpacing(12);
    auto *scaleLbl = new QLabel(trText("Scale", "Масштаб"), layoutCard);
    scaleLbl->setObjectName(QStringLiteral("fieldLabel"));
    scaleLbl->setFixedWidth(112);
    m_scaleSlider = new QSlider(Qt::Horizontal, layoutCard);
    m_scaleSlider->setRange(80, 140);
    m_scaleSlider->setSingleStep(5);
    m_scaleSlider->setCursor(Qt::PointingHandCursor);
    m_scaleValueLbl = makePill(QStringLiteral("100%"), QStringLiteral("neutral"), layoutCard, true);
    m_scaleValueLbl->setMinimumWidth(50);
    m_scaleValueLbl->setAlignment(Qt::AlignCenter);
    connect(m_scaleSlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_syncingControls || !m_deviceManager) return;
        m_scaleValueLbl->setText(QStringLiteral("%1%").arg(val));
        m_deviceManager->setWidgetScale(val / 100.0);
    });
    scaleRow->addWidget(scaleLbl);
    scaleRow->addWidget(m_scaleSlider, 1);
    scaleRow->addWidget(m_scaleValueLbl);
    layoutCard->bodyLayout()->addLayout(scaleRow);

    auto *sizeRow = new QHBoxLayout();
    sizeRow->setSpacing(10);
    auto *sizeLbl = new QLabel(trText("Window size", "Розмір вікна"), layoutCard);
    sizeLbl->setObjectName(QStringLiteral("fieldLabel"));
    sizeLbl->setFixedWidth(112);
    m_customSizeReadoutLbl = makePill(trText("Auto size", "Авторозмір"), QStringLiteral("neutral"), layoutCard, true);
    m_resetSizeBtn = new QPushButton(trText("Reset size", "Скинути розмір"), layoutCard);
    m_resetSizeBtn->setObjectName(QStringLiteral("secondaryBtn"));
    m_resetSizeBtn->setCursor(Qt::PointingHandCursor);
    connect(m_resetSizeBtn, &QPushButton::clicked, this, [this]() {
        if (m_deviceManager) {
            m_deviceManager->resetCustomWindowSize();
            showToast(trText("Size reset to auto", "Розмір скинуто до авто"));
        }
    });
    sizeRow->addWidget(sizeLbl);
    sizeRow->addWidget(m_customSizeReadoutLbl);
    sizeRow->addStretch();
    sizeRow->addWidget(m_resetSizeBtn);
    layoutCard->bodyLayout()->addLayout(sizeRow);

    m_widgetVisibleSwitch = new ToggleSwitch(layoutCard);
    connect(m_widgetVisibleSwitch, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setWidgetVisible(checked);
    });
    layoutCard->bodyLayout()->addLayout(makeToggleRow(
        trText("Show widget on desktop", "Показувати віджет на робочому столі"),
        trText("Can be toggled quickly by clicking the system tray icon",
               "Можна швидко перемикати кліком по іконці в системному треї"),
        m_widgetVisibleSwitch, layoutCard));

    m_lockPositionSwitch = new ToggleSwitch(layoutCard);
    connect(m_lockPositionSwitch, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setLockPosition(checked);
    });
    layoutCard->bodyLayout()->addLayout(makeToggleRow(
        trText("Lock position and size", "Заблокувати позицію і розмір"),
        trText("Prevents accidental dragging or resizing; web hub clicks remain active",
               "Забороняє випадкове перетягування чи ресайз; кліки по веб-хабах лишаються активними"),
        m_lockPositionSwitch, layoutCard));
    vbox->addWidget(layoutCard);

    // 2. Live Wallpaper & FPS Performance Card
    auto *fpsCard = new SettingCard(
        trText("Live wallpaper (Wallpaper Engine) & FPS", "Живі шпалери (Wallpaper Engine) і FPS"),
        trText("Control glass animation smoothness and background power usage",
               "Керування плавністю анімації скла та енергоспоживанням у фоні"));
    m_liveStatusPill = makePill(trText("Static wallpaper", "Статичні шпалери"), QStringLiteral("neutral"), fpsCard, true);
    fpsCard->headerLayout()->addWidget(m_liveStatusPill);

    auto *fpsRow = new QHBoxLayout();
    fpsRow->setSpacing(10);
    auto *fpsLbl = new QLabel(trText("FPS limit", "Ліміт FPS"), fpsCard);
    fpsLbl->setObjectName(QStringLiteral("fieldLabel"));
    fpsLbl->setFixedWidth(112);
    m_fpsLimitSeg = new SegmentedControl(fpsCard);
    m_fpsLimitSeg->addOption(QStringLiteral("0"), trText("Auto", "Авто"));
    m_fpsLimitSeg->addOption(QStringLiteral("60"), QStringLiteral("60 FPS"));
    m_fpsLimitSeg->addOption(QStringLiteral("30"), QStringLiteral("30 FPS"));
    m_fpsLimitSeg->addOption(QStringLiteral("15"), QStringLiteral("15 FPS"));
    m_fpsLimitSeg->addOption(QStringLiteral("120"), QStringLiteral("120 FPS"));
    connect(m_fpsLimitSeg, &SegmentedControl::selectionChanged, this, [this](const QString &id) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setLiveWallpaperFpsLimit(id.toInt());
        showToast(id == QLatin1String("0")
                      ? trText("FPS synced to monitor refresh rate", "FPS синхронізовано з частотою монітора")
                      : trText("FPS limit: %1", "Ліміт FPS: %1").arg(id));
    });
    fpsRow->addWidget(fpsLbl);
    fpsRow->addWidget(m_fpsLimitSeg);
    fpsRow->addStretch();
    fpsCard->bodyLayout()->addLayout(fpsRow);

    m_livePausedSwitch = new ToggleSwitch(fpsCard);
    connect(m_livePausedSwitch, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setLiveWallpaperPaused(checked);
    });
    fpsCard->bodyLayout()->addLayout(makeToggleRow(
        trText("Pause live wallpaper updates", "Пауза оновлення живих шпалер"),
#ifdef Q_OS_WIN
        trText("Stops background frame capture (0% CPU); takes one snapshot after moving or resizing",
               "Зупиняє фонове захоплення кадрів (0% CPU); після переміщення робить один знімок"),
#else
        trText("On KDE Wayland, live wallpapers are blurred natively via KWin GPU with zero CPU overhead",
               "На KDE Wayland живі шпалери розмиваються нативно через KWin GPU без навантаження на CPU"),
#endif
        m_livePausedSwitch, fpsCard));

    m_pauseFullscreenSwitch = new ToggleSwitch(fpsCard);
    connect(m_pauseFullscreenSwitch, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setPauseLiveOnFullscreen(checked);
    });
    fpsCard->bodyLayout()->addLayout(makeToggleRow(
        trText("Auto-pause in fullscreen apps", "Автопауза у повноекранних програмах"),
        trText("Automatically pauses capture when the display is covered by a game or fullscreen window",
               "Автоматично призупиняє захоплення, коли екран перекритий грою чи браузером"),
        m_pauseFullscreenSwitch, fpsCard));
#ifndef Q_OS_WIN
    m_livePausedSwitch->setEnabled(false);
    m_pauseFullscreenSwitch->setEnabled(false);
#endif
    vbox->addWidget(fpsCard);

    // 3. System Tray Icon Card
    auto *trayCard = new SettingCard(
        trText("System tray icon", "Іконка в системному треї"),
        trText("Displays a live battery ring percentage directly in the taskbar tray",
               "Показує кільце з живим відсотком заряду прямо на панелі завдань"));
    m_trayModeSeg = new SegmentedControl(trayCard);
    m_trayModeSeg->addOption(QStringLiteral("default"), trText("Default", "Стандартна"));
    m_trayModeSeg->addOption(QStringLiteral("lowest"), trText("Lowest battery", "Найменший заряд"));
    m_trayModeSeg->addOption(QStringLiteral("device"), trText("Selected device", "Обраний девайс"));
    connect(m_trayModeSeg, &SegmentedControl::selectionChanged, this, [this](const QString &key) {
        if (m_syncingControls || !m_deviceManager) return;
        QString devId = m_deviceManager->trayDeviceId();
        if (key == QLatin1String("device") && devId.isEmpty() && m_trayDeviceCombo && m_trayDeviceCombo->count() > 0) {
            devId = m_trayDeviceCombo->currentData().toString();
        }
        m_deviceManager->setTrayIconConfig(key, devId);
        syncWidgetFpsControls();
    });
    trayCard->bodyLayout()->addWidget(m_trayModeSeg, 0, Qt::AlignLeft);

    m_trayDeviceRow = new QWidget(trayCard);
    auto *tdRow = new QHBoxLayout(m_trayDeviceRow);
    tdRow->setContentsMargins(0, 0, 0, 0);
    tdRow->setSpacing(10);
    auto *tdLbl = new QLabel(trText("Tray device", "Девайс для трею"), m_trayDeviceRow);
    tdLbl->setObjectName(QStringLiteral("fieldLabel"));
    tdLbl->setFixedWidth(112);
    m_trayDeviceCombo = new QComboBox(m_trayDeviceRow);
    m_trayDeviceCombo->setCursor(Qt::PointingHandCursor);
    connect(m_trayDeviceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_syncingControls || !m_deviceManager || index < 0) return;
        const QString id = m_trayDeviceCombo->itemData(index).toString();
        if (!id.isEmpty()) m_deviceManager->setTrayIconConfig(QStringLiteral("device"), id);
    });
    tdRow->addWidget(tdLbl);
    tdRow->addWidget(m_trayDeviceCombo, 1);
    trayCard->bodyLayout()->addWidget(m_trayDeviceRow);
    vbox->addWidget(trayCard);
}

// ── Section 3: Profiles ─────────────────────────────────────────────────────

void SettingsWindow::buildProfilesPage(QWidget *parent) {
    auto *outer = new QVBoxLayout(parent);
    outer->setContentsMargins(0, 0, 0, 0);
    QVBoxLayout *vbox = nullptr;
    outer->addWidget(createCleanScroll(parent, &vbox));

    auto *saveCard = new SettingCard(
        trText("Save current setup as profile", "Зберегти поточну конфігурацію як профіль"),
        trText("Saves tracked devices, theme, layout, and display mode",
               "Зберігає список девайсів, тему, макет та режим відображення"));

    auto *inputRow = new QHBoxLayout();
    inputRow->setSpacing(8);
    m_profileNameEdit = new QLineEdit(saveCard);
    m_profileNameEdit->setPlaceholderText(trText("Profile name (e.g. Work, Gaming, Laptop)",
                                                 "Назва профілю (напр. Робота, Ігри, Ноутбук)"));
    auto *saveBtn = new QPushButton(trText("Save profile", "Зберегти профіль"), saveCard);
    saveBtn->setObjectName(QStringLiteral("primaryBtn"));
    saveBtn->setCursor(Qt::PointingHandCursor);
    inputRow->addWidget(m_profileNameEdit, 1);
    inputRow->addWidget(saveBtn);
    saveCard->bodyLayout()->addLayout(inputRow);

    m_profileSnapshotSummary = new QLabel(saveCard);
    m_profileSnapshotSummary->setObjectName(QStringLiteral("cardSubtitle"));
    m_profileSnapshotSummary->setWordWrap(true);
    saveCard->bodyLayout()->addWidget(m_profileSnapshotSummary);

    m_autoSwitchProfilesSwitch = new ToggleSwitch(saveCard);
    connect(m_autoSwitchProfilesSwitch, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setAutoSwitchProfiles(checked);
    });
    saveCard->bodyLayout()->addLayout(makeToggleRow(
        trText("Auto-switch profiles", "Автоперемикання профілів"),
        trText("Switches profile automatically when USB devices or monitors connect",
               "Перемикає профіль автоматично при підключенні USB-пристроїв або моніторів"),
        m_autoSwitchProfilesSwitch, saveCard));
    vbox->addWidget(saveCard);

    auto *listHolder = new QWidget(parent);
    m_profilesLayout = new QVBoxLayout(listHolder);
    m_profilesLayout->setContentsMargins(0, 0, 0, 0);
    m_profilesLayout->setSpacing(10);
    vbox->addWidget(listHolder);

    connect(saveBtn, &QPushButton::clicked, this, [this]() {
        const QString name = m_profileNameEdit->text().trimmed();
        if (name.isEmpty()) {
            showToast(trText("Enter a profile name", "Введіть назву профілю"), true);
            return;
        }
        const auto saved = m_profileStore.saveProfile(name, m_deviceManager->currentConfig());
        if (!saved.has_value()) {
            showToast(trText("Failed to save profile", "Не вдалося зберегти профіль"), true);
            return;
        }
        m_profileNameEdit->clear();
        m_deviceManager->notifyProfilesChanged();
        populateProfiles();
        showToast(trText("Profile \"%1\" saved", "Профіль «%1» збережено").arg(saved->name));
    });
}

void SettingsWindow::populateProfiles() {
    clearLayout(m_profilesLayout);
    if (!m_deviceManager) return;

    const QList<UserConfigProfile> profiles = m_profileStore.listProfiles();
    const QString activeId = m_deviceManager->activeProfileId();
    if (profiles.isEmpty()) {
        auto *lbl = new QLabel(trText("No saved profiles yet.", "Збережених профілів ще немає."), nullptr);
        lbl->setObjectName(QStringLiteral("sectionHint"));
        m_profilesLayout->addWidget(lbl);
        return;
    }

    for (const UserConfigProfile &prof : profiles) {
        auto *card = new QFrame();
        card->setObjectName(QStringLiteral("deviceCard"));
        auto *col = new QVBoxLayout(card);
        col->setContentsMargins(14, 12, 14, 12);
        col->setSpacing(10);

        auto *topRow = new QHBoxLayout();
        topRow->setSpacing(10);
        auto *infoCol = new QVBoxLayout();
        infoCol->setSpacing(3);
        auto *tRow = new QHBoxLayout();
        tRow->setSpacing(6);
        auto *nameLbl = new QLabel(prof.name, card);
        nameLbl->setObjectName(QStringLiteral("cardTitle"));
        tRow->addWidget(nameLbl);
        if (!activeId.isEmpty() && activeId == prof.id) {
            tRow->addWidget(makePill(trText("Active", "Активний"), QStringLiteral("positive"), card));
        }
        if (prof.autoSwitch.enabled && prof.autoSwitch.hasTriggers()) {
            tRow->addWidget(makePill(trText("Auto", "Авто"), QStringLiteral("neutral"), card));
        } else if (prof.autoSwitch.isDefaultFallback) {
            tRow->addWidget(makePill(trText("Default", "Базовий"), QStringLiteral("neutral"), card));
        }
        tRow->addStretch();
        infoCol->addLayout(tRow);

        auto *sub = new QLabel(
            QStringLiteral("%1 · %2 · %3")
                .arg(trDevicesCount(prof.devices.size()),
                     prof.minimalMode ? trText("Minimal", "Мінімалізм") : trText("Detailed", "Детальний"),
                     prof.appearance.layoutMode),
            card);
        sub->setObjectName(QStringLiteral("cardSubtitle"));
        infoCol->addWidget(sub);
        topRow->addLayout(infoCol, 1);

        auto *applyBtn = new QPushButton(trText("Apply", "Застосувати"), card);
        applyBtn->setObjectName(QStringLiteral("primaryBtn"));
        applyBtn->setCursor(Qt::PointingHandCursor);
        connect(applyBtn, &QPushButton::clicked, this, [this, prof]() {
            m_deviceManager->applyUserProfile(prof, true);
            populateProfiles();
            showToast(trText("Applied profile \"%1\"", "Застосовано профіль «%1»").arg(prof.name));
        });

        auto *updateBtn = new QPushButton(trText("Update", "Оновити"), card);
        updateBtn->setObjectName(QStringLiteral("secondaryBtn"));
        updateBtn->setCursor(Qt::PointingHandCursor);
        connect(updateBtn, &QPushButton::clicked, this, [this, prof]() {
            if (m_profileStore.saveProfile(prof.name, m_deviceManager->currentConfig(), prof.id, prof.autoSwitch)) {
                m_deviceManager->notifyProfilesChanged();
                populateProfiles();
                showToast(trText("Profile \"%1\" updated", "Профіль «%1» оновлено").arg(prof.name));
            }
        });

        const bool editingTrig = (m_editingTriggersProfileId == prof.id);
        auto *trigBtn = new QPushButton(
            editingTrig ? trText("Collapse", "Згорнути") : trText("Triggers", "Тригери"), card);
        trigBtn->setObjectName(QStringLiteral("ghostBtn"));
        trigBtn->setCursor(Qt::PointingHandCursor);
        connect(trigBtn, &QPushButton::clicked, this, [this, id = prof.id]() {
            m_editingTriggersProfileId = (m_editingTriggersProfileId == id) ? QString() : id;
            populateProfiles();
        });

        auto *delBtn = new QPushButton(trText("Delete", "Видалити"), card);
        delBtn->setObjectName(QStringLiteral("dangerBtn"));
        delBtn->setCursor(Qt::PointingHandCursor);
        connect(delBtn, &QPushButton::clicked, this, [this, prof]() {
            if (m_profileStore.deleteProfile(prof.id)) {
                if (m_editingTriggersProfileId == prof.id) m_editingTriggersProfileId.clear();
                m_deviceManager->notifyProfilesChanged();
                populateProfiles();
                showToast(trText("Profile \"%1\" deleted", "Профіль «%1» видалено").arg(prof.name));
            }
        });

        topRow->addWidget(applyBtn);
        topRow->addWidget(updateBtn);
        topRow->addWidget(trigBtn);
        topRow->addWidget(delBtn);
        col->addLayout(topRow);

        // Inline USB VID:PID & Monitor trigger editor (100% parity with UserProfileStore)
        if (editingTrig) {
            auto *trigBox = new QFrame(card);
            trigBox->setObjectName(QStringLiteral("subtleCard"));
            auto *tl = new QVBoxLayout(trigBox);
            tl->setContentsMargins(12, 10, 12, 10);
            tl->setSpacing(8);

            auto *enabledSw = new ToggleSwitch(trigBox);
            enabledSw->setLightTheme(m_isLight);
            enabledSw->setCheckedInstant(prof.autoSwitch.enabled);
            tl->addLayout(makeToggleRow(
                trText("Enable auto-switching for this profile", "Увімкнути автоперемикання для профілю"),
                {}, enabledSw, trigBox));

            auto *fallbackSw = new ToggleSwitch(trigBox);
            fallbackSw->setLightTheme(m_isLight);
            fallbackSw->setCheckedInstant(prof.autoSwitch.isDefaultFallback);
            tl->addLayout(makeToggleRow(
                trText("Default fallback profile (when no triggers match)",
                       "Базовий профіль (якщо жоден тригер не спрацював)"),
                {}, fallbackSw, trigBox));

            auto *matchRow = new QHBoxLayout();
            auto *matchLbl = new QLabel(trText("Match condition", "Умова спрацювання"), trigBox);
            matchLbl->setObjectName(QStringLiteral("fieldLabel"));
            auto *matchSeg = new SegmentedControl(trigBox);
            matchSeg->addOption(QStringLiteral("any"), trText("Any (OR)", "Будь-який (АБО)"));
            matchSeg->addOption(QStringLiteral("all"), trText("All selected (AND)", "Усі обрані (І)"));
            matchSeg->setCurrentId(prof.autoSwitch.matchMode == QLatin1String("all")
                                       ? QStringLiteral("all") : QStringLiteral("any"));
            matchRow->addWidget(matchLbl);
            matchRow->addStretch();
            matchRow->addWidget(matchSeg);
            tl->addLayout(matchRow);

            // Connected Monitors checkboxes
            auto *monChecks = new QList<QCheckBox *>();
            QSet<QString> monSet(prof.autoSwitch.monitors.begin(), prof.autoSwitch.monitors.end());
            QStringList allMonitors = prof.autoSwitch.monitors;
            for (QScreen *scr : QGuiApplication::screens()) {
                if (!allMonitors.contains(scr->name())) allMonitors.append(scr->name());
            }
            if (!allMonitors.isEmpty()) {
                auto *ml = new QLabel(trText("Monitors:", "Монітори:"), trigBox);
                ml->setObjectName(QStringLiteral("fieldLabel"));
                tl->addWidget(ml);
                for (const QString &mName : allMonitors) {
                    auto *cb = new QCheckBox(mName, trigBox);
                    cb->setChecked(monSet.contains(mName));
                    cb->setProperty("trigValue", mName);
                    monChecks->append(cb);
                    tl->addWidget(cb);
                }
            }

            // Connected USB VID:PID checkboxes
            auto *usbChecks = new QList<QCheckBox *>();
            QSet<QString> usbSet(prof.autoSwitch.usbVidPids.begin(), prof.autoSwitch.usbVidPids.end());
            QMap<QString, QString> usbLabelMap;
            for (const SystemHardwareDevice &hw : m_deviceManager->enumerateAllUsbAndHid()) {
                const QString vp = hw.vidPid.toLower();
                if (!vp.isEmpty()) usbLabelMap.insert(vp, QStringLiteral("%1 (%2)").arg(hw.displayName, vp));
            }
            for (const QString &savedVp : prof.autoSwitch.usbVidPids) {
                if (!usbLabelMap.contains(savedVp)) usbLabelMap.insert(savedVp, savedVp);
            }
            if (!usbLabelMap.isEmpty()) {
                auto *ul = new QLabel(trText("USB / HID devices:", "USB / HID пристрої:"), trigBox);
                ul->setObjectName(QStringLiteral("fieldLabel"));
                tl->addWidget(ul);
                for (auto it = usbLabelMap.constBegin(); it != usbLabelMap.constEnd(); ++it) {
                    auto *cb = new QCheckBox(it.value(), trigBox);
                    cb->setChecked(usbSet.contains(it.key()));
                    cb->setProperty("trigValue", it.key());
                    usbChecks->append(cb);
                    tl->addWidget(cb);
                }
            }

            auto *saveTrigBtn = new QPushButton(trText("Save triggers", "Зберегти тригери"), trigBox);
            saveTrigBtn->setObjectName(QStringLiteral("primaryBtn"));
            saveTrigBtn->setCursor(Qt::PointingHandCursor);
            saveTrigBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
            tl->addWidget(saveTrigBtn, 0, Qt::AlignRight);
            col->addWidget(trigBox);

            connect(trigBox, &QObject::destroyed, [monChecks, usbChecks]() {
                delete monChecks;
                delete usbChecks;
            });
            connect(saveTrigBtn, &QPushButton::clicked, this,
                    [this, profId = prof.id, enabledSw, fallbackSw, matchSeg, monChecks, usbChecks]() {
                        ProfileAutoSwitchRule rule;
                        rule.enabled = enabledSw->isChecked();
                        rule.isDefaultFallback = fallbackSw->isChecked();
                        rule.matchMode = matchSeg->currentId();
                        for (QCheckBox *cb : *monChecks) {
                            if (cb->isChecked()) rule.monitors.append(cb->property("trigValue").toString());
                        }
                        for (QCheckBox *cb : *usbChecks) {
                            if (cb->isChecked()) rule.usbVidPids.append(cb->property("trigValue").toString());
                        }
                        if (m_profileStore.updateAutoSwitchRule(profId, rule)) {
                            m_editingTriggersProfileId.clear();
                            m_deviceManager->notifyProfilesChanged();
                            populateProfiles();
                            showToast(trText("Triggers saved", "Тригери збережено"));
                        }
                    });
        }

        m_profilesLayout->addWidget(card);
    }
}

// ── Section 4: System ───────────────────────────────────────────────────────

void SettingsWindow::buildSystemPage(QWidget *parent) {
    auto *outer = new QVBoxLayout(parent);
    outer->setContentsMargins(0, 0, 0, 0);
    QVBoxLayout *vbox = nullptr;
    outer->addWidget(createCleanScroll(parent, &vbox));

    // 0. Language Card
    auto *langCard = new SettingCard(
        trText("Interface language", "Мова інтерфейсу"),
        trText("Switch language instantly across the widget, tray menu, and settings",
               "Миттєво перемикає мову віджета, меню трею та налаштувань"));
    m_languageSeg = new SegmentedControl(langCard);
    m_languageSeg->addOption(QStringLiteral("en"), QStringLiteral("English"));
    m_languageSeg->addOption(QStringLiteral("uk"), QStringLiteral("Українська"));
    m_languageSeg->setCurrentId(m_deviceManager ? m_deviceManager->language() : I18n::instance().languageCode());
    connect(m_languageSeg, &SegmentedControl::selectionChanged, this, [this](const QString &code) {
        if (m_syncingControls || !m_deviceManager) return;
        m_deviceManager->setLanguage(code);
    });
    langCard->headerLayout()->addWidget(m_languageSeg);
    vbox->addWidget(langCard);

    // 1. Startup Card
    auto *startCard = new SettingCard(trText("Startup", "Запуск системи"));
    m_autostartSwitch = new ToggleSwitch(startCard);
    connect(m_autostartSwitch, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_syncingControls) return;
        if (!AutostartManager::setEnabled(checked)) {
            syncAutostartSwitch();
            showToast(trText("Failed to change startup setting", "Не вдалося змінити автозапуск"), true);
            return;
        }
        showToast(checked ? trText("Autostart enabled", "Автозапуск увімкнено")
                          : trText("Autostart disabled", "Автозапуск вимкнено"));
    });
    startCard->bodyLayout()->addLayout(makeToggleRow(
        trText("Launch BatteryWidget on system login", "Запускати BatteryWidget при вході в систему"),
        AutostartManager::autostartFilePath(),
        m_autostartSwitch, startCard));
    vbox->addWidget(startCard);

    // 2. Updates Card
    auto *updCard = new SettingCard(
        trText("App updates", "Оновлення програми"),
        trText("Check for and install the latest releases from GitHub",
               "Перевірка та встановлення свіжих релізів із GitHub"));
    auto *verBadge = makePill(
        QStringLiteral("v%1 · %2").arg(QStringLiteral(BW_APP_VERSION), AppUpdater::currentCommit()),
        QStringLiteral("neutral"), updCard, true);
    updCard->headerLayout()->addWidget(verBadge);

    m_updater = new AppUpdater(this);
    auto *updRow = new QHBoxLayout();
    updRow->setSpacing(12);
    m_updateBtn = new QPushButton(trText("Check & update", "Перевірити та оновити"), updCard);
    m_updateBtn->setObjectName(QStringLiteral("primaryBtn"));
    m_updateBtn->setCursor(Qt::PointingHandCursor);
    m_updateStatusLbl = new QLabel(trText("Ready to check", "Готово до перевірки"), updCard);
    m_updateStatusLbl->setObjectName(QStringLiteral("cardSubtitle"));
    m_updateStatusLbl->setWordWrap(true);
    connect(m_updateBtn, &QPushButton::clicked, this, [this]() {
        if (m_updater && !m_updater->isRunning()) m_updater->startUpdate();
    });
    connect(m_updater, &AppUpdater::stateChanged, this, [this](AppUpdater::State state, const QString &msg) {
        const bool busy = m_updater && m_updater->isRunning();
        m_updateBtn->setEnabled(!busy);
        m_updateBtn->setText(busy ? trText("Updating...", "Оновлення…")
                                  : trText("Check & update", "Перевірити та оновити"));
        m_updateStatusLbl->setText(msg.isEmpty() ? trText("Ready", "Готово") : msg);
        m_updateStatusLbl->setObjectName(
            state == AppUpdater::State::Failed ? QStringLiteral("warnText") : QStringLiteral("cardSubtitle"));
        m_updateStatusLbl->style()->unpolish(m_updateStatusLbl);
        m_updateStatusLbl->style()->polish(m_updateStatusLbl);
    });
    updRow->addWidget(m_updateBtn);
    updRow->addWidget(m_updateStatusLbl, 1);
    updCard->bodyLayout()->addLayout(updRow);
    vbox->addWidget(updCard);

    // 3. Config & About Card
    auto *cfgCard = new SettingCard(trText("Configuration & files", "Конфігурація та файли"));
    auto *cfgRow = new QHBoxLayout();
    cfgRow->setSpacing(10);
    const QString cfgPath = ConfigStore::defaultConfigPath();
    auto *cfgPathLbl = new QLabel(cfgPath, cfgCard);
    cfgPathLbl->setObjectName(QStringLiteral("cardSubtitle"));
    cfgPathLbl->setProperty("mono", true);
    cfgPathLbl->setWordWrap(true);
    auto *openDirBtn = new QPushButton(trText("Open folder", "Відкрити папку"), cfgCard);
    openDirBtn->setObjectName(QStringLiteral("secondaryBtn"));
    openDirBtn->setCursor(Qt::PointingHandCursor);
    connect(openDirBtn, &QPushButton::clicked, this, [cfgPath]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(cfgPath).absolutePath()));
    });
    cfgRow->addWidget(cfgPathLbl, 1);
    cfgRow->addWidget(openDirBtn);
    cfgCard->bodyLayout()->addLayout(cfgRow);
    vbox->addWidget(cfgCard);
}

// ── Control Synchronization ─────────────────────────────────────────────────

void SettingsWindow::updateAppearance(const AppearanceConfig &cfg) {
    if (!m_deviceManager) return;
    m_deviceManager->setAppearance(cfg);
    syncAppearanceControls();
}

void SettingsWindow::syncAppearanceControls() {
    if (!m_deviceManager) return;
    m_syncingControls = true;
    const AppearanceConfig ap = m_deviceManager->appearance();

    if (m_glassStyleSeg) m_glassStyleSeg->setCurrentId(ap.glassStyle);
    if (m_refractionRowWidget) m_refractionRowWidget->setVisible(ap.glassStyle == QLatin1String("liquid"));
    const int refrPct = static_cast<int>(std::lround(std::clamp(ap.refraction, 0.0, 1.0) * 100.0));
    if (m_refractionSlider) m_refractionSlider->setValue(refrPct);
    if (m_refractionValueLbl) m_refractionValueLbl->setText(QStringLiteral("%1%").arg(refrPct));

    const int opPct = static_cast<int>(std::lround(std::clamp(ap.glassOpacity, 0.15, 0.90) * 100.0));
    if (m_opacitySlider) m_opacitySlider->setValue(opPct);
    if (m_opacityValueLbl) m_opacityValueLbl->setText(QStringLiteral("%1%").arg(opPct));

    if (m_themeModeSeg) m_themeModeSeg->setCurrentId(ap.themeMode);
    if (m_themeStatusLbl && m_themeEngine) {
        QString info = m_themeEngine->isLight()
                           ? trText("Light surface", "Світла поверхня")
                           : trText("Dark surface", "Темна поверхня");
        if (!m_themeEngine->wallpaperFileName().isEmpty()) {
            info += trText(" · Wallpaper: ", " · Шпалери: ") + m_themeEngine->wallpaperFileName();
        }
        m_themeStatusLbl->setText(info);
    }

    if (m_borderStyleSeg) m_borderStyleSeg->setCurrentId(ap.borderStyle);
    if (m_gradientSourceSeg) m_gradientSourceSeg->setCurrentId(ap.gradientSource);
    for (auto it = m_presetButtons.begin(); it != m_presetButtons.end(); ++it) {
        it.value()->setChecked(it.key() == ap.gradientPreset);
    }

    const bool borderOn = (ap.borderStyle != QLatin1String("off"));
    if (m_presetSection) m_presetSection->setVisible(borderOn && ap.gradientSource == QLatin1String("preset"));
    if (m_customColorSection) m_customColorSection->setVisible(borderOn && ap.gradientSource == QLatin1String("custom"));
    if (m_wallpaperInfoSection) {
        m_wallpaperInfoSection->setVisible(
            borderOn && ap.gradientSource == QLatin1String("wallpaper") && m_themeEngine && m_themeEngine->hasWallpaper());
    }

    if (m_customColor1Btn) {
        m_customColor1Btn->setText(trText("Color 1 · %1", "Колір 1 · %1").arg(ap.customColor1.toUpper()));
        m_customColor1Btn->setIcon(makeSolidDotIcon(QColor(ap.customColor1)));
    }
    if (m_customColor2Btn) {
        m_customColor2Btn->setText(trText("Color 2 · %1", "Колір 2 · %1").arg(ap.customColor2.toUpper()));
        m_customColor2Btn->setIcon(makeSolidDotIcon(QColor(ap.customColor2)));
    }
    if (m_themeEngine && m_wallpaperSwatch1 && m_wallpaperSwatch2 && m_wallpaperMetaLbl) {
        const QString swatchBorder = m_isLight
            ? QStringLiteral("rgba(15,23,42,45)")
            : QStringLiteral("rgba(255,255,255,40)");
        m_wallpaperSwatch1->setStyleSheet(
            QStringLiteral("background:%1; border-radius:4px; border:1px solid %2;")
                .arg(m_themeEngine->wallpaperColor1().name(), swatchBorder));
        m_wallpaperSwatch2->setStyleSheet(
            QStringLiteral("background:%1; border-radius:4px; border:1px solid %2;")
                .arg(m_themeEngine->wallpaperColor2().name(), swatchBorder));
        m_wallpaperMetaLbl->setText(
            trText("Wallpaper palette: %1", "Палітра зі шпалер: %1").arg(m_themeEngine->wallpaperFileName()));
    }

    m_syncingControls = false;
}

void SettingsWindow::syncWidgetFpsControls() {
    if (!m_deviceManager) return;
    m_syncingControls = true;

    const AppearanceConfig ap = m_deviceManager->appearance();
    if (m_displayModeSeg) {
        m_displayModeSeg->setCurrentId(m_deviceManager->minimalMode() ? QStringLiteral("minimal") : QStringLiteral("detailed"));
    }
    if (m_layoutModeSeg) m_layoutModeSeg->setCurrentId(ap.layoutMode);
    if (m_monitorCombo) {
        const QString savedScreen = m_deviceManager->screenName();
        const QList<QScreen *> screens = QGuiApplication::screens();
        QScreen *primary = QGuiApplication::primaryScreen();
        QStringList sigParts;
        sigParts.append(QStringLiteral("saved=") + savedScreen);
        for (QScreen *scr : screens) {
            if (!scr) continue;
            const QSize g = scr->geometry().size();
            sigParts.append(QStringLiteral("%1:%2x%3:%4")
                                .arg(scr->name())
                                .arg(g.width())
                                .arg(g.height())
                                .arg(scr == primary ? 1 : 0));
        }
        const QString sig = sigParts.join(QLatin1Char('|'));
        if (sig != m_lastMonitorComboSig) {
            m_lastMonitorComboSig = sig;
            m_monitorCombo->clear();
            m_monitorCombo->addItem(trText("Primary monitor (Auto)", "Основний монітор (Авто)"), QString());
            bool foundSaved = savedScreen.isEmpty();
            for (QScreen *scr : screens) {
                if (!scr) continue;
                const QSize g = scr->geometry().size();
                QString label = QStringLiteral("%1 · %2×%3").arg(scr->name()).arg(g.width()).arg(g.height());
                if (scr == primary) {
                    label += trText(" (Primary)", " (Основний)");
                }
                m_monitorCombo->addItem(label, scr->name());
                if (savedScreen == scr->name()) {
                    foundSaved = true;
                }
            }
            if (!foundSaved) {
                m_monitorCombo->addItem(
                    savedScreen + trText(" (Disconnected)", " (Відключено)"),
                    savedScreen);
            }
        }
        const int matchIdx = m_monitorCombo->findData(savedScreen);
        if (matchIdx >= 0 && m_monitorCombo->currentIndex() != matchIdx) {
            m_monitorCombo->setCurrentIndex(matchIdx);
        }
    }
    const int scalePct = static_cast<int>(std::lround(std::clamp(ap.widgetScale, 0.80, 1.40) * 100.0));
    if (m_scaleSlider) m_scaleSlider->setValue(scalePct);
    if (m_scaleValueLbl) m_scaleValueLbl->setText(QStringLiteral("%1%").arg(scalePct));

    const bool hasCustom = m_deviceManager->hasCustomWindowSize();
    if (m_customSizeReadoutLbl) {
        if (hasCustom) {
            const QSize sz = m_deviceManager->customWindowSize();
            m_customSizeReadoutLbl->setText(QStringLiteral("%1 × %2 px").arg(sz.width()).arg(sz.height()));
            m_customSizeReadoutLbl->setProperty("pillVariant", QStringLiteral("positive"));
        } else {
            m_customSizeReadoutLbl->setText(trText("Auto size", "Авторозмір"));
            m_customSizeReadoutLbl->setProperty("pillVariant", QStringLiteral("neutral"));
        }
        m_customSizeReadoutLbl->style()->unpolish(m_customSizeReadoutLbl);
        m_customSizeReadoutLbl->style()->polish(m_customSizeReadoutLbl);
    }
    if (m_resetSizeBtn) m_resetSizeBtn->setEnabled(hasCustom);

    if (m_widgetVisibleSwitch) m_widgetVisibleSwitch->setCheckedInstant(m_deviceManager->widgetVisible());
    if (m_lockPositionSwitch) m_lockPositionSwitch->setCheckedInstant(m_deviceManager->lockPosition());

    if (m_fpsLimitSeg) m_fpsLimitSeg->setCurrentId(QString::number(m_deviceManager->liveWallpaperFpsLimit()));
    if (m_livePausedSwitch) m_livePausedSwitch->setCheckedInstant(m_deviceManager->liveWallpaperPaused());
    if (m_pauseFullscreenSwitch) m_pauseFullscreenSwitch->setCheckedInstant(m_deviceManager->pauseLiveOnFullscreen());
    syncLiveStatusPill();

    const QString trayMode = m_deviceManager->trayIconMode();
    if (m_trayModeSeg) m_trayModeSeg->setCurrentId(trayMode);
    if (m_trayDeviceRow) m_trayDeviceRow->setVisible(trayMode == QLatin1String("device"));
    if (m_trayDeviceCombo) {
        QStringList sigParts;
        const QString curId = m_deviceManager->trayDeviceId();
        for (int i = 0; i < m_deviceManager->rowCount(); ++i) {
            const QModelIndex idx = m_deviceManager->index(i, 0);
            if (m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool()) continue;
            sigParts.append(m_deviceManager->data(idx, DeviceManager::IdRole).toString() + QLatin1Char('=') +
                            m_deviceManager->data(idx, DeviceManager::NameRole).toString());
        }
        const QString sig = sigParts.join(QLatin1Char('|'));
        if (sig != m_lastTrayComboSig) {
            m_lastTrayComboSig = sig;
            m_trayDeviceCombo->clear();
            for (int i = 0; i < m_deviceManager->rowCount(); ++i) {
                const QModelIndex idx = m_deviceManager->index(i, 0);
                if (m_deviceManager->data(idx, DeviceManager::IsWiredOnlyRole).toBool()) continue;
                const QString id = m_deviceManager->data(idx, DeviceManager::IdRole).toString();
                const QString name = m_deviceManager->data(idx, DeviceManager::NameRole).toString();
                m_trayDeviceCombo->addItem(name, id);
            }
        }
        const int matchIdx = m_trayDeviceCombo->findData(curId);
        if (matchIdx >= 0 && m_trayDeviceCombo->currentIndex() != matchIdx) {
            m_trayDeviceCombo->setCurrentIndex(matchIdx);
        } else if (matchIdx < 0 && m_trayDeviceCombo->count() > 0 && m_trayDeviceCombo->currentIndex() < 0) {
            m_trayDeviceCombo->setCurrentIndex(0);
        }
    }

    m_syncingControls = false;
}

void SettingsWindow::syncLiveStatusPill() {
    if (!m_liveStatusPill || !m_themeEngine) return;
    const QString status = m_themeEngine->liveCaptureStatus();
    const QString nextText = status.isEmpty() ? trText("Static wallpaper", "Статичні шпалери") : status;
    const QString nextVar = (m_themeEngine->liveCaptureFps() > 0) ? QStringLiteral("positive") : QStringLiteral("neutral");
    if (m_liveStatusPill->text() != nextText) {
        m_liveStatusPill->setText(nextText);
    }
    if (m_liveStatusPill->property("pillVariant").toString() != nextVar) {
        m_liveStatusPill->setProperty("pillVariant", nextVar);
        m_liveStatusPill->style()->unpolish(m_liveStatusPill);
        m_liveStatusPill->style()->polish(m_liveStatusPill);
    }
}

void SettingsWindow::syncProfilesControls() {
    if (!m_deviceManager) return;
    m_syncingControls = true;
    if (m_autoSwitchProfilesSwitch) {
        m_autoSwitchProfilesSwitch->setCheckedInstant(m_deviceManager->autoSwitchProfiles());
    }
    m_syncingControls = false;
}

void SettingsWindow::syncAutostartSwitch() {
    m_syncingControls = true;
    if (m_languageSeg && m_deviceManager) {
        m_languageSeg->setCurrentId(m_deviceManager->language());
    }
    if (m_autostartSwitch) {
        m_autostartSwitch->setCheckedInstant(AutostartManager::isEnabled());
    }
    m_syncingControls = false;
}

void SettingsWindow::updateProfileSnapshotSummary() {
    if (!m_profileSnapshotSummary || !m_deviceManager) return;
    const AppearanceConfig ap = m_deviceManager->appearance();
    m_profileSnapshotSummary->setText(
        trText("Current snapshot: %1 · %2 · layout %3 · theme %4",
               "Поточний знімок: %1 · %2 · макет %3 · тема %4")
            .arg(trDevicesCount(m_deviceManager->rowCount()),
                 m_deviceManager->minimalMode() ? trText("Minimal", "Мінімалізм") : trText("Detailed", "Детальний"),
                 ap.layoutMode, ap.themeMode));
}

} // namespace bw
