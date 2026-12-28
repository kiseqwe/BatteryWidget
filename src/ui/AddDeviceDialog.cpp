#include "ui/AddDeviceDialog.h"

#include "core/ProfileRegistry.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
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

} // namespace

AddDeviceDialog::AddDeviceDialog(DeviceManager *deviceManager, QWidget *parent)
    : QDialog(parent), m_deviceManager(deviceManager) {
    setWindowTitle(QStringLiteral("Керування девайсами — BatteryWidget"));
    resize(560, 460);

    auto *root = new QVBoxLayout(this);
    root->setSpacing(12);

    // Top section: Discovered devices
    auto *discHeader = new QHBoxLayout();
    auto *discTitle = new QLabel(QStringLiteral("<b>Знайдені пристрої</b>"), this);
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
    for (const DeviceConfig &dc : tracked) {
        trackedIds.insert(dc.id);
    }

    if (discovered.isEmpty()) {
        auto *emptyLbl = new QLabel(
            QStringLiteral("Нових підключених бездротових пристроїв не знайдено.\n"
                           "Підключіть Bluetooth/UPower девайс або додайте JSON-профіль у папку профілів."),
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

        auto *row = new QHBoxLayout();
        const QString sourceTag = (dev.provider == QLatin1String("upower"))
                                      ? QStringLiteral("UPower")
                                      : QStringLiteral("HID (%1)").arg(dev.provider);
        QString statusInfo = sourceTag;
        if (dev.batteryPercent.has_value()) {
            statusInfo += QStringLiteral(" · %1%").arg(*dev.batteryPercent);
        }

        auto *nameEdit = new QLineEdit(dev.defaultName, card);
        auto *iconCombo = createIconCombo(dev.icon, card);
        auto *metaLbl = new QLabel(statusInfo, card);
        metaLbl->setEnabled(false);

        const bool alreadyAdded = trackedIds.contains(dev.id);
        auto *addBtn = new QPushButton(
            alreadyAdded ? QStringLiteral("Додано") : QStringLiteral("Додати"), card);
        addBtn->setEnabled(!alreadyAdded && !dev.permissionDenied);

        connect(addBtn, &QPushButton::clicked, this, [this, dev, nameEdit, iconCombo]() {
            DeviceConfig cfg;
            cfg.id = dev.id;
            cfg.provider = dev.provider;
            cfg.sourceId = dev.sourceId;
            cfg.displayName = nameEdit->text().trimmed().isEmpty() ? dev.defaultName : nameEdit->text().trimmed();
            cfg.icon = static_cast<IconType>(iconCombo->currentData().toInt());
            if (m_deviceManager->addDevice(cfg)) {
                refreshLists();
            }
        });

        row->addWidget(nameEdit, 2);
        row->addWidget(iconCombo, 1);
        row->addWidget(metaLbl);
        row->addWidget(addBtn);
        vbox->addLayout(row);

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
        auto *row = new QHBoxLayout(card);
        row->setContentsMargins(8, 6, 8, 6);

        auto *nameEdit = new QLineEdit(dc.displayName, card);
        auto *iconCombo = createIconCombo(dc.icon, card);
        auto *saveBtn = new QPushButton(QStringLiteral("Зберегти"), card);
        auto *resetBtn = new QPushButton(QStringLiteral("Скинути цикл"), card);
        auto *removeBtn = new QPushButton(QStringLiteral("Видалити"), card);

        const QString devId = dc.id;
        connect(saveBtn, &QPushButton::clicked, this, [this, devId, nameEdit, iconCombo]() {
            m_deviceManager->updateDeviceMeta(
                devId, nameEdit->text(), static_cast<IconType>(iconCombo->currentData().toInt()));
        });
        connect(resetBtn, &QPushButton::clicked, this, [this, devId]() {
            m_deviceManager->resetDeviceCycle(devId);
        });
        connect(removeBtn, &QPushButton::clicked, this, [this, devId]() {
            if (m_deviceManager->removeDevice(devId)) {
                refreshLists();
            }
        });

        row->addWidget(nameEdit, 2);
        row->addWidget(iconCombo, 1);
        row->addWidget(saveBtn);
        row->addWidget(resetBtn);
        row->addWidget(removeBtn);
        m_trackedLayout->addWidget(card);
    }
}

} // namespace bw
