#include "ui/AddDeviceDialog.h"

#include "core/ProfileRegistry.h"
#include "core/WebHubLauncher.h"
#include "providers/UsbWiredProvider.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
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

} // namespace

AddDeviceDialog::AddDeviceDialog(DeviceManager *deviceManager, QWidget *parent)
    : QDialog(parent), m_deviceManager(deviceManager) {
    setWindowTitle(QStringLiteral("Керування девайсами — BatteryWidget"));
    resize(660, 580);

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

    // Middle section: Manual wired USB device entry
    auto *manualGroup = new QGroupBox(QStringLiteral("Додати провідний девайс вручну"), this);
    auto *manualVBox = new QVBoxLayout(manualGroup);
    manualVBox->setSpacing(6);

    auto *manualRow1 = new QHBoxLayout();
    auto *manualNameEdit = new QLineEdit(manualGroup);
    manualNameEdit->setPlaceholderText(QStringLiteral("Назва (напр. Magger 68HE)"));
    auto *manualIconCombo = createIconCombo(IconType::Keyboard, manualGroup);
    auto *manualVidPidEdit = new QLineEdit(manualGroup);
    manualVidPidEdit->setPlaceholderText(QStringLiteral("USB VID:PID (необов'язково, напр. 19f5:fe24)"));
    manualVidPidEdit->setMaximumWidth(230);
    manualRow1->addWidget(manualNameEdit, 2);
    manualRow1->addWidget(manualIconCombo, 1);
    manualRow1->addWidget(manualVidPidEdit, 2);
    manualVBox->addLayout(manualRow1);

    auto *manualRow2 = new QHBoxLayout();
    auto *manualUrlEdit = new QLineEdit(manualGroup);
    manualUrlEdit->setPlaceholderText(QStringLiteral("URL веб-хабу (Chrome), напр. https://luminkey.club/"));
    auto *manualAddBtn = new QPushButton(QStringLiteral("Додати"), manualGroup);
    manualRow2->addWidget(manualUrlEdit, 1);
    manualRow2->addWidget(manualAddBtn);
    manualVBox->addLayout(manualRow2);

    auto *manualStatusLbl = new QLabel(manualGroup);
    manualStatusLbl->setStyleSheet(QStringLiteral("color: #e6a23c; font-size: 11px;"));
    manualStatusLbl->setVisible(false);
    manualVBox->addWidget(manualStatusLbl);

    connect(manualAddBtn, &QPushButton::clicked, this, [this, manualNameEdit, manualIconCombo,
                                                         manualVidPidEdit, manualUrlEdit, manualStatusLbl]() {
        manualStatusLbl->setVisible(false);
        const QString name = manualNameEdit->text().trimmed();
        if (name.isEmpty()) {
            manualStatusLbl->setText(QStringLiteral("Вкажіть назву пристрою."));
            manualStatusLbl->setVisible(true);
            return;
        }

        const QString rawUrl = manualUrlEdit->text().trimmed();
        QString normalizedUrl;
        if (!rawUrl.isEmpty()) {
            normalizedUrl = WebHubLauncher::normalizeHubUrl(rawUrl);
            if (normalizedUrl.isEmpty()) {
                manualStatusLbl->setText(QStringLiteral("Некоректний URL (використовуйте http:// або https://)."));
                manualStatusLbl->setVisible(true);
                return;
            }
        }

        const QString rawVidPid = manualVidPidEdit->text().trimmed();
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
        cfg.icon = static_cast<IconType>(manualIconCombo->currentData().toInt());
        cfg.hubUrl = normalizedUrl;

        if (m_deviceManager->addDevice(cfg)) {
            manualNameEdit->clear();
            manualVidPidEdit->clear();
            manualUrlEdit->clear();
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
    populateTracked();
    m_deviceManager->requestDiscovery();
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
                           "Підключіть Bluetooth/USB девайс або додайте провідний пристрій вручну нижче."),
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
