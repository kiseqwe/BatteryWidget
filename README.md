# BatteryWidget

Нативний настільний віджет заряду та периферійних девайсів для **Linux / KDE Plasma 6 (Wayland)**, написаний на **C++20 + Qt6/QML + `LayerShellQt` + `KF6WindowSystem`**.

## Можливості

- **Бездротові девайси з телеметрією:**
  - OEM HID-миші на протоколі `compx_17b` (VGN Dragonfly 4K, VXE, ATK, Lamzu тощо) — заряд (`%`), напруга (`В`), частота опитування (`Hz`), активний `DPI`, анімація зарядки при підключенні по кабелю.
  - Стандартні **Bluetooth / UPower** пристрої (миші, клавіатури, навушники, геймпади, ноутбуки) — автоматично через D-Bus `UPower`.
  - Довільні HID-девайси через JSON-профілі у `~/.config/battery-widget/profiles/` без перекомпіляції.
- **Провідні USB / HID девайси та веб-хаби:**
  - Автоматичний список усіх підключених USB та HID пристроїв у системі (із назвами з `usb.ids`, автовизначенням іконок миші, клавіатури, навушників, мікрофону, вебкамери, геймпада).
  - Живе відстеження статусу підключення (`Підключено` / `Відключено`).
  - Клік по девайсу на віджеті відкриває його веб-хаб (наприклад `https://hub.atk.pro/`, `https://luminkey.club/`) **виключно у Chromium-браузері** (Chrome / Chromium / Brave / Vivaldi / Edge) для коректної роботи WebHID.
- **Трекер циклу розряду:**
  - Чистий активний час роботи від заряду + календарний час, дата старту циклу та дельта `%` у підказці при наведенні.
- **Два режими відображення:**
  - **Детальний** — кільце + назва, `Hz`/`DPI` або `USB`/хаб, активний час.
  - **Мінімалізм** — компактні кільця з іконками та відсотками/статусом.
- **Гнучке оформлення (вкладка «Вигляд»):**
  - Теми: **Система (KDE)**, **Під шпалери** (автоматично аналізує поточне фото робочого столу й підбирає темну/світлу основу та кольори), **Темна**, **Світла**.
  - Градієнтна обводка (**Вимкнено / Тонка / Яскрава**): 7 пресетів, автоматичні кольори зі шпалер, системний акцент KDE або 2 власні кольори.
  - Регулювання щільності скла (`30%–90%`) та автоматична реакція на зміну теми/шпалер KDE.
- **Нативна інтеграція в KDE Wayland:**
  - Закріплений на шпалерах позаду вікон (`LayerBottom`), перетягується мишею без заїзду під панель завдань, зберігає позицію, керується із системного трею та ПКМ.

---

## Залежності (Arch Linux / CachyOS)

```bash
sudo pacman -S --needed cmake ninja gcc qt6-base qt6-declarative qt6-svg layer-shell-qt kwindowsystem hwdata
```

---

## Швидке встановлення (збірка + встановлення + автозапуск)

```bash
git clone https://github.com/kiseqwe/BatteryWidget.git
cd BatteryWidget
chmod +x install.sh
./install.sh
```

Скрипт збере Release-версію, прожене unit-тести, встановить `battery-widget`, іконки й `.desktop` у `~/.local`, додасть програму в автозапуск KDE (`~/.config/autostart/battery-widget.desktop`) і одразу запустить віджет.

Опції:
- `./install.sh --no-autostart` — встановити без додавання в автозапуск;
- `./install.sh --no-start` — встановити без автоматичного запуску.

---

## Ручна збірка та тести

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build -j
ctest --test-dir build --output-on-failure
cmake --install build
```

---

## Права `udev` (для HID-мишок на кшталт VGN / VXE / ATK)

Щоб віджет міг читати заряд та статус зарядки з `/dev/hidraw*` без `root`, додайте правило `/etc/udev/rules.d/99-compx-mouse.rules`:

```udev
KERNEL=="hidraw*", SUBSYSTEM=="hidraw", ATTRS{idVendor}=="3554", MODE="0666"
```

Застосуйте правило:
```bash
sudo udevadm control --reload-rules && sudo udevadm trigger
```

---

## Додавання власних HID-девайсів через JSON-профілі

Покладіть `.json`-файл у `~/.config/battery-widget/profiles/` (папку можна відкрити прямо з діалогу **Налаштування → Папка профілів…**) і перезапустіть віджет.

### 1. Пристрій на базі Compx 17-byte (`compx_17b`: VGN / VXE / ATK / Lamzu)
```json
{
  "id": "vxe-r1-pro",
  "name": "VXE R1 Pro",
  "icon": "mouse",
  "protocol": "compx_17b",
  "hub_url": "https://hub.atk.pro/",
  "match": [
    { "vendor_id": "3554", "product_ids": ["f58a"], "report_id": 8, "wired": false }
  ],
  "capabilities": ["battery", "voltage", "polling_rate", "dpi"],
  "poll_battery_sec": 5,
  "poll_settings_sec": 15
}
```

### 2. Довільний простий HID-пристрій (`hid_template`)
Підтримує `"transport": "output"` та `"transport": "feature"`, чексуми `"none"`, `"compx_55"`, `"xor"`:

```json
{
  "id": "my-hid-headset",
  "name": "Wireless Headset",
  "icon": "headphones",
  "protocol": "hid_template",
  "transport": "feature",
  "match": [
    { "vendor_id": "1234", "product_ids": ["5678"], "report_id": 6 }
  ],
  "request_hex": "06 01 00 00",
  "checksum": "none",
  "response_min_len": 8,
  "response_match_bytes": { "0": 6 },
  "battery_offset": 3,
  "charging_offset": 4,
  "charging_mask": 1,
  "poll_battery_sec": 10
}
```
