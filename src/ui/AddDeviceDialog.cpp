#include "ui/AddDeviceDialog.h"

#include "core/ProfileRegistry.h"
#include "core/WebHubLauncher.h"
#include "providers/UsbWiredProvider.h"

#include <QDesktopServices>
#include <QDir>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QUrl>

namespace bw {

namespace {

QComboBox *createIconCombo(IconType selected, QWidget *parent) {
    auto *cb = new QComboBox(parent);
    cb->addItem(QStringLiteral("Миша"), static_cast<int>(IconType::Mouse));
    cb->addItem(QStringLiteral("Навушники"), static_cast<int>(IconType::Headphones));
    cb->addItem(QStringLiteral("Клавіатура"), static_cast<int>(IconType::Keyboard));
    cb->addItem(QStringLiteral("Геймпад"), static_cast<int>(IconType::Gamepad));
    cb->addItem(QStringLiteral("Ноутбук"), static_cast<int>(IconType::Laptop));
    cb->addItem(QStringLiteral("Інше"), static_cast<int>(IconType::Generic));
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

QString providerBadge(const DeviceConfig &dc) {
    if (dc.provider == QLatin1String("usb_wired")) {
        if (dc.sourceId.compare(QLatin1String("manual"), Qt::CaseInsensitive) == 0) {
            return QStringLiteral("USB · вручну");
        }
        return QStringLiteral("USB · %1").arg(dc.sourceId);
    }
    if (dc.provider == QLatin1String("upower")) {
        return QStringLiteral("UPower");
    }
    return QStringLiteral("HID");
}

QString formatHardwareComboItem(const SystemHardwareDevice &hw) {
    return QStringLiteral("[%1] %2 (%3)").arg(hw.busLabel, hw.displayName, hw.vidPid);
}

} // namespace

AddDeviceDialog::AddDeviceDialog(DeviceManager *deviceManager, QWidget *parent)
    : QDialog(parent), m_deviceManager(deviceManager) {
    setWindowTitle(QStringLiteral("Керування девайсами — BatteryWidget"));
    resize(700, 640);

    auto *root = new QVBoxLayout(this);
    root->setSpacing(12);

    // Top section: Discovered devices (wireless + wired USB HID)
    auto *discHeader = new QHBoxLayout();
    auto *discTitle = new QLabel(QStringLiteral("<b>Знайдені пристрої (бездротові та USB)</b>"), this);
    auto *refreshBtn = new QPushButton(QStringLiteral("Оновити"), this);
    connect(refreshBtn, &QPushButton::clicked, this, &AddDeviceDialog::refreshLists);
    discHeader->addWidget(discTitle);
    discHeader->addStretch();
    discHeader->addWidget(refreshBtn);
    root->addLayout(discHeader);

    auto *discScroll = new QScrollArea(this);
    discScroll->setWidgetResizable(true);
    discScroll->setFrameShape(QFrame::StyledPanel);
    auto *discContainer = new QWidget(discScroll);
    m_discoveredLayout = new QVBoxLayout(discContainer);
    m_discoveredLayout->setAlignment(Qt::AlignTop);
    discScroll->setWidget(discContainer);
    root->addWidget(discScroll, 1);

    // Middle section: Wired / USB / HID device adder with live USB+HID picker
    auto *manualGroup = new QGroupBox(QStringLiteral("Додати провідний / USB / HID девайс"), this);
    auto *manualVBox = new QVBoxLayout(manualGroup);
    manualVBox->setSpacing(7);

    auto *pickerRow = new QHBoxLayout();
    auto *pickerLbl = new QLabel(QStringLiteral("USB/HID:"), manualGroup);
    m_hwPickerCombo = new QComboBox(manualGroup);
    m_hwPickerCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *browseHwBtn = new QPushButton(QStringLiteral("Усі USB/HID…"), manualGroup);
    browseHwBtn->setToolTip(QStringLiteral("Показати повний список усіх USB та HID пристроїв системи"));
    pickerRow->addWidget(pickerLbl);
    pickerRow->addWidget(m_hwPickerCombo, 1);
    pickerRow->addWidget(browseHwBtn);
    manualVBox->addLayout(pickerRow);

    auto *manualRow1 = new QHBoxLayout();
    m_manualNameEdit = new QLineEdit(manualGroup);
    m_manualNameEdit->setPlaceholderText(QStringLiteral("Назва (напр. Magger 68HE)"));
    m_manualIconCombo = createIconCombo(IconType::Keyboard, manualGroup);
    m_manualVidPidEdit = new QLineEdit(manualGroup);
    m_manualVidPidEdit->setPlaceholderText(QStringLiteral("VID:PID (авто або вручну)"));
    m_manualVidPidEdit->setMaximumWidth(185);
    manualRow1->addWidget(m_manualNameEdit, 2);
    manualRow1->addWidget(m_manualIconCombo, 1);
    manualRow1->addWidget(m_manualVidPidEdit, 1);
    manualVBox->addLayout(manualRow1);

    auto *manualRow2 = new QHBoxLayout();
    m_manualUrlEdit = new QLineEdit(manualGroup);
    m_manualUrlEdit->setPlaceholderText(QStringLiteral("URL веб-хабу (Chrome), напр. https://luminkey.club/"));
    auto *manualAddBtn = new QPushButton(QStringLiteral("Додати"), manualGroup);
    manualRow2->addWidget(m_manualUrlEdit, 1);
    manualRow2->addWidget(manualAddBtn);
    manualVBox->addLayout(manualRow2);

    auto *manualStatusLbl = new QLabel(manualGroup);
    manualStatusLbl->setStyleSheet(QStringLiteral("color: #e6a23c; font-size: 11px;"));
    manualStatusLbl->setVisible(false);
    manualVBox->addWidget(manualStatusLbl);

    connect(m_hwPickerCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        const QString vidPid = m_hwPickerCombo->itemData(idx).toString();
        if (vidPid.isEmpty()) {
            m_manualVidPidEdit->clear();
            return;
        }
        for (const SystemHardwareDevice &hw : m_lastHardware) {
            if (hw.vidPid == vidPid) {
                applyHardwareSelection(hw);
                break;
            }
        }
    });

    connect(browseHwBtn, &QPushButton::clicked, this, &AddDeviceDialog::openHardwareBrowserDialog);

    connect(manualAddBtn, &QPushButton::clicked, this, [this, manualStatusLbl]() {
        manualStatusLbl->setVisible(false);
        const QString name = m_manualNameEdit->text().trimmed();
        if (name.isEmpty()) {
            manualStatusLbl->setText(QStringLiteral("Вкажіть назву пристрою або виберіть його зі списку USB/HID."));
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
            m_hwPickerCombo->setCurrentIndex(0);
            m_manualNameEdit->clear();
            m_manualVidPidEdit->clear();
            m_manualUrlEdit->clear();
            refreshLists();
        }
    });

    root->addWidget(manualGroup);

    // Bottom section: Tracked devices
    auto *trackedTitle = new QLabel(QStringLiteral("<b>Додані у віджет</b>"), this);
    root->addWidget(trackedTitle);

    auto *trackedScroll = new QScrollArea(this);
    trackedScroll->setWidgetResizable(true);
    trackedScroll->setFrameShape(QFrame::StyledPanel);
    auto *trackedContainer = new QWidget(trackedScroll);
    m_trackedLayout = new QVBoxLayout(trackedContainer);
    m_trackedLayout->setAlignment(Qt::AlignTop);
    trackedScroll->setWidget(trackedContainer);
    root->addWidget(trackedScroll, 1);

    // Footer buttons
    auto *footer = new QHBoxLayout();
    auto *profilesBtn = new QPushButton(QStringLiteral("Відкрити папку профілів…"), this);
    connect(profilesBtn, &QPushButton::clicked, this, []() {
        const QString dir = ProfileRegistry::userProfilesDir();
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    auto *closeBtn = new QPushButton(QStringLiteral("Закрити"), this);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    footer->addWidget(profilesBtn);
    footer->addStretch();
    footer->addWidget(closeBtn);
    root->addLayout(footer);

    connect(m_deviceManager, &DeviceManager::discoveryReady,
            this, [this](const QList<DiscoveredDevice> &devices) {
                m_lastDiscovered = devices;
                populateDiscovered(m_lastDiscovered);
            });

    refreshLists();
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
    clearLayout(m_discoveredLayout);
    auto *loadingLbl = new QLabel(QStringLiteral("Пошук пристроїв…"), this);
    loadingLbl->setEnabled(false);
    m_discoveredLayout->addWidget(loadingLbl);
    refreshHardwarePicker();
    populateTracked();
    m_deviceManager->requestDiscovery();
}

void AddDeviceDialog::refreshHardwarePicker() {
    if (!m_hwPickerCombo || !m_deviceManager) {
        return;
    }
    const QString prevVidPid = m_hwPickerCombo->currentData().toString();
    m_lastHardware = m_deviceManager->enumerateAllUsbAndHid();

    m_hwPickerCombo->blockSignals(true);
    m_hwPickerCombo->clear();
    m_hwPickerCombo->addItem(QStringLiteral("— Без прив'язки до USB/HID (завжди активний) —"), QString());
    for (const SystemHardwareDevice &hw : m_lastHardware) {
        m_hwPickerCombo->addItem(formatHardwareComboItem(hw), hw.vidPid);
    }
    const int restoreIdx = prevVidPid.isEmpty() ? 0 : m_hwPickerCombo->findData(prevVidPid);
    m_hwPickerCombo->setCurrentIndex(restoreIdx >= 0 ? restoreIdx : 0);
    m_hwPickerCombo->blockSignals(false);
}

void AddDeviceDialog::applyHardwareSelection(const SystemHardwareDevice &hw) {
    if (m_hwPickerCombo) {
        const int idx = m_hwPickerCombo->findData(hw.vidPid);
        if (idx >= 0) {
            m_hwPickerCombo->blockSignals(true);
            m_hwPickerCombo->setCurrentIndex(idx);
            m_hwPickerCombo->blockSignals(false);
        }
    }
    if (m_manualNameEdit) {
        m_manualNameEdit->setText(hw.displayName);
    }
    if (m_manualIconCombo) {
        const int iconIdx = m_manualIconCombo->findData(static_cast<int>(hw.suggestedIcon));
        if (iconIdx >= 0) {
            m_manualIconCombo->setCurrentIndex(iconIdx);
        }
    }
    if (m_manualVidPidEdit) {
        m_manualVidPidEdit->setText(hw.vidPid);
    }
    if (m_manualUrlEdit && !hw.defaultHubUrl.isEmpty()) {
        m_manualUrlEdit->setText(hw.defaultHubUrl);
    }
}

void AddDeviceDialog::openHardwareBrowserDialog() {
    refreshHardwarePicker();

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Усі доступні USB та HID пристрої"));
    dlg.resize(620, 420);

    auto *layout = new QVBoxLayout(&dlg);
    layout->setSpacing(10);

    auto *topRow = new QHBoxLayout();
    auto *searchEdit = new QLineEdit(&dlg);
    searchEdit->setPlaceholderText(QStringLiteral("Пошук за назвою, типом (USB/HID) або VID:PID…"));
    auto *rescanBtn = new QPushButton(QStringLiteral("Оновити"), &dlg);
    topRow->addWidget(searchEdit, 1);
    topRow->addWidget(rescanBtn);
    layout->addLayout(topRow);

    auto *listWidget = new QListWidget(&dlg);
    listWidget->setAlternatingRowColors(true);
    layout->addWidget(listWidget, 1);

    auto *infoLbl = new QLabel(
        QStringLiteral("Виберіть пристрій (подвійний клік або «Вибрати») — назва, іконка та VID:PID заповняться автоматично."),
        &dlg);
    infoLbl->setWordWrap(true);
    infoLbl->setEnabled(false);
    layout->addWidget(infoLbl);

    auto *btnRow = new QHBoxLayout();
    auto *selectBtn = new QPushButton(QStringLiteral("Вибрати"), &dlg);
    selectBtn->setEnabled(false);
    auto *cancelBtn = new QPushButton(QStringLiteral("Скасувати"), &dlg);
    btnRow->addStretch();
    btnRow->addWidget(selectBtn);
    btnRow->addWidget(cancelBtn);
    layout->addLayout(btnRow);

    QSet<QString> trackedUsbSources;
    for (const DeviceConfig &dc : m_deviceManager->trackedDevices()) {
        if (dc.provider == QLatin1String("usb_wired") &&
            dc.sourceId.compare(QLatin1String("manual"), Qt::CaseInsensitive) != 0) {
            trackedUsbSources.insert(dc.sourceId.toLower());
        }
    }

    auto refillList = [&]() {
        listWidget->clear();
        const QString query = searchEdit->text().trimmed().toLower();
        for (const SystemHardwareDevice &hw : m_lastHardware) {
            const QString searchable =
                (hw.displayName + QLatin1Char(' ') + hw.vidPid + QLatin1Char(' ') +
                 hw.busLabel + QLatin1Char(' ') + hw.detailLabel)
                    .toLower();
            if (!query.isEmpty() && !searchable.contains(query)) {
                continue;
            }
            QString text = QStringLiteral("[%1]  %2  —  %3")
                               .arg(hw.busLabel, hw.displayName, hw.vidPid);
            if (!hw.detailLabel.isEmpty()) {
                text += QStringLiteral("  (%1)").arg(hw.detailLabel);
            }
            if (trackedUsbSources.contains(hw.vidPid.toLower())) {
                text += QStringLiteral("  [вже додано]");
            }
            auto *item = new QListWidgetItem(text, listWidget);
            item->setData(Qt::UserRole, hw.vidPid);
        }
        selectBtn->setEnabled(listWidget->currentItem() != nullptr);
    };

    auto commitSelection = [&]() {
        QListWidgetItem *cur = listWidget->currentItem();
        if (!cur) {
            return;
        }
        const QString vidPid = cur->data(Qt::UserRole).toString();
        for (const SystemHardwareDevice &hw : m_lastHardware) {
            if (hw.vidPid == vidPid) {
                applyHardwareSelection(hw);
                dlg.accept();
                return;
            }
        }
    };

    connect(searchEdit, &QLineEdit::textChanged, &dlg, [&](const QString &) { refillList(); });
    connect(rescanBtn, &QPushButton::clicked, &dlg, [&]() {
        refreshHardwarePicker();
        refillList();
    });
    connect(listWidget, &QListWidget::currentItemChanged, &dlg,
            [&](QListWidgetItem *cur, QListWidgetItem *) { selectBtn->setEnabled(cur != nullptr); });
    connect(listWidget, &QListWidget::itemDoubleClicked, &dlg, [&](QListWidgetItem *) { commitSelection(); });
    connect(selectBtn, &QPushButton::clicked, &dlg, commitSelection);
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

    refillList();
    dlg.exec();
}

void AddDeviceDialog::populateDiscovered(const QList<DiscoveredDevice> &discovered) {
    clearLayout(m_discoveredLayout);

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

    if (discovered.isEmpty()) {
        auto *emptyLbl = new QLabel(
            QStringLiteral("Підключених пристроїв не знайдено.\n"
                           "Підключіть Bluetooth/USB девайс або виберіть пристрій через «Усі USB/HID…» нижче."),
            this);
        emptyLbl->setWordWrap(true);
        emptyLbl->setEnabled(false);
        m_discoveredLayout->addWidget(emptyLbl);
        return;
    }

    for (const DiscoveredDevice &dev : discovered) {
        auto *card = new QFrame(this);
        card->setFrameShape(QFrame::StyledPanel);
        auto *vbox = new QVBoxLayout(card);
        vbox->setContentsMargins(8, 6, 8, 6);
        vbox->setSpacing(5);

        auto *row1 = new QHBoxLayout();
        QString statusInfo;
        if (dev.provider == QLatin1String("usb_wired")) {
            statusInfo = QStringLiteral("USB (%1)").arg(dev.sourceId);
        } else if (dev.provider == QLatin1String("upower")) {
            statusInfo = QStringLiteral("UPower");
        } else {
            statusInfo = QStringLiteral("HID (%1)").arg(dev.provider);
        }
        if (dev.batteryPercent.has_value()) {
            statusInfo += QStringLiteral(" · %1%").arg(*dev.batteryPercent);
        }

        auto *nameEdit = new QLineEdit(dev.defaultName, card);
        auto *iconCombo = createIconCombo(dev.icon, card);
        auto *metaLbl = new QLabel(statusInfo, card);
        metaLbl->setEnabled(false);

        const bool alreadyAdded =
            trackedIds.contains(dev.id) ||
            (dev.provider == QLatin1String("usb_wired") &&
             trackedUsbSources.contains(dev.sourceId.toLower()));
        auto *addBtn = new QPushButton(
            alreadyAdded ? QStringLiteral("Додано") : QStringLiteral("Додати"), card);
        addBtn->setEnabled(!alreadyAdded && !dev.permissionDenied);

        auto *row2 = new QHBoxLayout();
        auto *hubLbl = new QLabel(QStringLiteral("Веб-хаб (Chrome):"), card);
        hubLbl->setEnabled(false);
        auto *hubEdit = new QLineEdit(dev.defaultHubUrl, card);
        hubEdit->setPlaceholderText(QStringLiteral("https://... (необов'язково)"));
        hubEdit->setEnabled(!alreadyAdded && !dev.permissionDenied);
        row2->addWidget(hubLbl);
        row2->addWidget(hubEdit, 1);

        auto *errLbl = new QLabel(card);
        errLbl->setStyleSheet(QStringLiteral("color: #e6a23c; font-size: 11px;"));
        errLbl->setVisible(false);

        connect(addBtn, &QPushButton::clicked, this, [this, dev, nameEdit, iconCombo, hubEdit, errLbl]() {
            errLbl->setVisible(false);
            const QString rawUrl = hubEdit->text().trimmed();
            QString normalizedUrl;
            if (!rawUrl.isEmpty()) {
                normalizedUrl = WebHubLauncher::normalizeHubUrl(rawUrl);
                if (normalizedUrl.isEmpty()) {
                    errLbl->setText(QStringLiteral("Некоректний URL веб-хабу."));
                    errLbl->setVisible(true);
                    return;
                }
            }
            DeviceConfig cfg;
            cfg.id = dev.id;
            cfg.provider = dev.provider;
            cfg.sourceId = dev.sourceId;
            cfg.displayName = nameEdit->text().trimmed().isEmpty() ? dev.defaultName : nameEdit->text().trimmed();
            cfg.icon = static_cast<IconType>(iconCombo->currentData().toInt());
            cfg.hubUrl = normalizedUrl;
            if (m_deviceManager->addDevice(cfg)) {
                refreshLists();
            }
        });

        row1->addWidget(nameEdit, 2);
        row1->addWidget(iconCombo, 1);
        row1->addWidget(metaLbl);
        row1->addWidget(addBtn);
        vbox->addLayout(row1);
        vbox->addLayout(row2);
        vbox->addWidget(errLbl);

        if (dev.permissionDenied && !dev.permissionHint.isEmpty()) {
            auto *warn = new QLabel(
                QStringLiteral("Немає прав доступу до /dev/hidraw. Додайте udev-правило:\n%1")
                    .arg(dev.permissionHint),
                card);
            warn->setWordWrap(true);
            warn->setTextInteractionFlags(Qt::TextSelectableByMouse);
            warn->setStyleSheet(QStringLiteral("color: #e6a23c; font-size: 11px;"));
            vbox->addWidget(warn);
        }

        m_discoveredLayout->addWidget(card);
    }
}

void AddDeviceDialog::populateTracked() {
    clearLayout(m_trackedLayout);

    const QList<DeviceConfig> tracked = m_deviceManager->trackedDevices();
    if (tracked.isEmpty()) {
        auto *emptyLbl = new QLabel(QStringLiteral("Список порожній."), this);
        emptyLbl->setEnabled(false);
        m_trackedLayout->addWidget(emptyLbl);
        return;
    }

    for (const DeviceConfig &dc : tracked) {
        auto *card = new QFrame(this);
        card->setFrameShape(QFrame::StyledPanel);
        auto *vbox = new QVBoxLayout(card);
        vbox->setContentsMargins(8, 6, 8, 6);
        vbox->setSpacing(5);

        auto *row1 = new QHBoxLayout();
        auto *nameEdit = new QLineEdit(dc.displayName, card);
        auto *iconCombo = createIconCombo(dc.icon, card);
        auto *badgeLbl = new QLabel(providerBadge(dc), card);
        badgeLbl->setEnabled(false);
        auto *saveBtn = new QPushButton(QStringLiteral("Зберегти"), card);
        auto *removeBtn = new QPushButton(QStringLiteral("Видалити"), card);

        auto *row2 = new QHBoxLayout();
        auto *hubLbl = new QLabel(QStringLiteral("Веб-хаб (Chrome):"), card);
        hubLbl->setEnabled(false);
        auto *hubEdit = new QLineEdit(dc.hubUrl, card);
        hubEdit->setPlaceholderText(QStringLiteral("https://... — клік по девайсу відкриє у Chrome"));
        row2->addWidget(hubLbl);
        row2->addWidget(hubEdit, 1);

        auto *errLbl = new QLabel(card);
        errLbl->setStyleSheet(QStringLiteral("color: #e6a23c; font-size: 11px;"));
        errLbl->setVisible(false);

        const QString devId = dc.id;
        connect(saveBtn, &QPushButton::clicked, this, [this, devId, nameEdit, iconCombo, hubEdit, errLbl]() {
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
            if (m_deviceManager->updateDeviceMeta(
                    devId,
                    nameEdit->text(),
                    static_cast<IconType>(iconCombo->currentData().toInt()),
                    normalizedUrl,
                    true)) {
                hubEdit->setText(normalizedUrl);
            }
        });
        connect(removeBtn, &QPushButton::clicked, this, [this, devId]() {
            if (m_deviceManager->removeDevice(devId)) {
                refreshLists();
            }
        });

        row1->addWidget(nameEdit, 2);
        row1->addWidget(iconCombo, 1);
        row1->addWidget(badgeLbl);
        row1->addWidget(saveBtn);
        if (!isWiredOnlyProvider(dc.provider)) {
            auto *resetBtn = new QPushButton(QStringLiteral("Скинути цикл"), card);
            connect(resetBtn, &QPushButton::clicked, this, [this, devId]() {
                m_deviceManager->resetDeviceCycle(devId);
            });
            row1->addWidget(resetBtn);
        }
        row1->addWidget(removeBtn);

        vbox->addLayout(row1);
        vbox->addLayout(row2);
        vbox->addWidget(errLbl);
        m_trackedLayout->addWidget(card);
    }
}

} // namespace bw
