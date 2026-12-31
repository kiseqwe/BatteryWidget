# BatteryWidget

Нативний настільний віджет заряду та периферійних девайсів для **Linux (KDE Plasma 6 / Wayland)** та **Windows 10 / 11**, написаний на **C++20 + Qt6 (`QPainter` / `QRasterWindow`)**.

## Можливості

- **Бездротові девайси з телеметрією (з коробки):**
  - **Logitech:**
    - Універсальний **HID++ 2.0** (`logitech_hidpp`) — миші, клавіатури та гарнітури через Lightspeed / Unifying / Bolt донгли (G Pro X Superlight / 2, G305, G502 X, G703, G903, MX Master / Keys, G535, G733, G533, G933/G935, G Pro X Wireless тощо).
    - **Logitech G435 LIGHTSPEED** (`046d:0acb` і `046d:0adf`) — напруга в `mV` → `%`, із безпечною перевіркою тиші в `/proc/asound` для `0acb`, щоб не переривати звук під час ігор чи дзвінків.
  - **Razer (`razer_hid`):** бездротові миші та донгли (`1532:*` — Viper Ultimate / V2 Pro / V3 Pro / Mini SE, DeathAdder V2/V3/V4 Pro, Basilisk Ultimate / V3 Pro / X HyperSpeed, Orochi V2, Naga Pro, Cobra Pro, HyperPolling 8K тощо) — заряд (`%`) і статус зарядки.
  - **HyperX (`hyperx_hid`):** бездротові гарнітури Cloud II Wireless (HP & Kingston), Cloud III S Wireless, Cloud Alpha Wireless, Cloud Alpha 2 Wireless, Cloud Flight Wireless — заряд (`%`), напруга та статус зарядки.
  - **SteelSeries (`steelseries_hid`):** гарнітури Arctis 1 / 7 / 7+ / 7P / 7X / 9 / Pro Wireless / Nova 3P / 3X / 5 / 5X / 7 (Gen 1 & Gen 2) / Nova Pro Wireless / Omni GameHub та бездротові миші Aerox 3 / 5 / 9, Prime / Prime Mini, Rival 3 / Gen 2, Rival 650 (`1038:*`).
  - **Corsair (`corsair_hid`):** гарнітури VOID / VOID Pro / VOID Elite / HS70 / HS70 Pro, Virtuoso XT / SE, HS80 MAX / VOID V2 / Virtuoso MAX та бездротові миші/клавіатури Slipstream Bragi (`1b1c:*`).
  - **ASUS ROG / TUF (`asus_rog_hid`):** ROG Omni Receiver та бездротові миші Harpe Ace / Mini / Extreme / II Ace, Keris / Aimpoint / II Ace / II Origin, Gladius III / Aimpoint, Chakram / X, Spatha X, Pugio II, Strix Impact II, TUF M4 / Mini (`0b05:*`).
  - **Glorious та Endgame Gear (`glorious_egg_hid`):** Glorious Model O / D / O- / D- Wireless (`258a:*`) та Endgame Gear XM2we / OP1we (`3367:*`).
  - **Sony 2.4 GHz (`sony_hid`):** гарнітури INZONE H5 (`0ebf`), INZONE H9 II (`0fa8`), PULSE 3D (`0d5e`) та INZONE Buds (`0ec2`).
  - **Китайські та boutique-бренди (миші та клавіатури):**
    - **CompX (`compx_17b` + автопошук):** VGN Dragonfly 4K/F1, VXE R1 / MAD R, ATK F1 / A9 / Zero (включно з Nordic 54L15 Protocol 2), Lamzu (CompX), Pulsar X2 / Xlite / 8K, Attack Shark, Ajazz, Delux, Kysona, Phylina, Inphic, MCHOSE, Darmoshark, Incott, RAWM, Waizowl, Zaopin, Scyrox, Hitscan — заряд (`%`), напруга, `Hz`, `DPI` та анімація зарядки.
    - **WLmouse та Lamzu Aurora (`aurora_hid`):** Beast X / Beast X Mini Pro (`36a7:*`) та Lamzu Aurora (`373e:*`, `37b0:*`) — заряд (`%`) і статус зарядки + швидкий перехід у веб-хаб.
    - **Keychron та Lemokey (`keychron_hid`):** 2.4GHz Link-приймачі (`3434:d030`, `362d:d030`) та бездротові клавіатури/миші (Feature Reports `0x51`/`0x52`/`0x54`) — заряд (`%`), статус зарядки, визначення сну + хаби `launcher.keychron.com` / `launcher.lemokey.com`.
    - **Akko та MonsGeek (`rongyuan_hid`):** 2.4GHz RongYuan-приймачі та клавіатури (`3151:*`, протокол `0xF7` → `0x05`) — заряд (`%`), статус зарядки + хаби `app.monsgeek.com` / `en.akkogear.com`.
    - **MCHOSE (`mchose_hid`):** бездротові й дротові клавіатури X75, X75 V2, G75 Pro/V2, G87/V2, G98/Pro/V2/V3, GX87/V2, K87/V3, K99/V2/V3, KX75, UT98, Z75/Z75S, Mix 87-III (2.4GHz приймачі `41e4:2001`, GLW `3837:3033`/`300d`/`2015`/`2020`/`2021`, QHW `3837:1015`, USB-C `258a:010c`) та сучасні миші `3837:*` (K7 V2 Ultra+, A7 V3 Pro, V7 Pro) — автовизначення моделі, заряд (`%`) і статус зарядки.
  - Стандартні **Bluetooth / UPower / Windows** пристрої (миші, клавіатури Keychron/Akko/Aula/Royal Kludge/Epomaker/Cidoo/Leobog/MelGeek/Lofree/Angry Miao/Qwertykeys/Wuque, TWS/BT-ЦАП Moondrop/FiiO/KZ/CCA, геймпади, ноутбуки) — автоматично через D-Bus `UPower` на Linux та `GetSystemPowerStatus` + Windows PnP Bluetooth Battery (`DEVPKEY_Bluetooth_Battery`) на Windows 10/11.
  - Довільні HID-девайси через JSON-профілі у `~/.config/battery-widget/profiles/` без перекомпіляції.
- **Провідні USB / HID / Audio девайси та веб-хаби:**
  - Автоматичний список усіх підключених USB, HID та аудіо-пристроїв (клавіатури Keychron, Lemokey, Akko, MonsGeek, Aula, Royal Kludge, Epomaker, Cidoo, Xinmeng, Leobog, KBDFans, Qwertykeys, Wuque Studio, Meletrix, Owlab, Graystudio, Angry Miao, MelGeek, Lofree, DrunkDeer, Everglide, Irok, Madlions; USB-мікрофони Fifine, Maono, Boya, Comica; USB-ЦАП та DSP-навушники FiiO, Moondrop, Truthear, 7Hz, Simgot, Kiwi Ears, Dunu, Aful) із автовизначенням іконок та офіційних WebHID/VIA/PEQ-хабів.
  - Живе відстеження статусу підключення (`Підключено` / `Відключено`).
  - Клік по девайсу на віджеті відкриває його веб-хаб (наприклад `https://hub.atk.pro/`, `https://luminkey.club/`) **виключно у Chromium-браузері** (Chrome / Chromium / Brave / Vivaldi / Edge) для коректної роботи WebHID.
- **Трекер циклу розряду:**
  - Чистий активний час роботи від заряду + календарний час, дата старту циклу та дельта `%` у підказці при наведенні.
- **Два режими відображення:**
  - **Детальний** — кільце + назва, `Hz`/`DPI` або `USB`/хаб, активний час.
  - **Мінімалізм** — компактні кільця з іконками та відсотками/статусом.
- **Оптичний стиль Liquid Glass і гнучке оформлення (вкладка «Вигляд»):**
  - **Матеріал скла:** **Liquid Glass** (реальне оптичне заломлення фону шпалер уздовж фаски за законом Снеліуса, делікатна хроматична дисперсія, подвійний Fresnel-блік по кутах, реакція нахилу світла на курсор, рідка хвиля при кліку та скляні пігулки-чіпи) або **Класичне** матове скло.
  - Регулювання **Заломлення** (`0%–100%`) і **Щільності скла** (`15%–90%`) з інтерактивним живим прев'ю (наведення нахиляє світло, клік запускає хвилю).
  - Теми: **Система (KDE)**, **Під шпалери** (автоматично аналізує поточне фото робочого столу й підбирає темну/світлу основу та кольори), **Темна**, **Світла**.
  - Градієнтна обводка (**Вимкнено / Тонка / Яскрава**): 7 пресетів, автоматичні кольори зі шпалер, системний акцент KDE або 2 власні кольори.
- **Макет, масштаб і блокування позиції:**
  - 3 макети віджета: **Горизонтальний**, **Вертикальний** (детальні рядки або вузька мінімалістична смужка) та **Сітка 2×N** — перемикаються у «Вигляді», контекстному меню віджета та в треї.
  - Масштабування **80%–140%** та режим **«Заблокувати позицію»** (блокує перетягування вікна, залишаючи кліки по веб-хабах активними).
  - Інтерактивне прев'ю у вкладці «Вигляд» у реальному часі віддзеркалює поточний макет, масштаб, девайси й статус блокування користувача.
- **Живий індикатор `%` у системному треї:**
  - Кільце з відсотком заряду всередині, кольорова індикація рівня й зарядки та вибір режиму (**Стандартна іконка**, **Найменший заряд**, **Обраний девайс**) у налаштуваннях і меню трею.
- **Профілі конфігурації та автоперемикання (вкладка «Профілі» та меню віджета/трею):**
  - Збереження поточного набору девайсів разом із режимом (`Детальний` / `Мінімалізм`), макетом, масштабом, темою й градієнтом під власною назвою (наприклад «Дім», «Робота», «Ігровий»).
  - **Автоперемикання профілів** за підключеними **USB/HID-девайсами** (`VID:PID`) та **моніторами** (режими `АБО` / `І`, профіль за замовчуванням `fallback`, захист ручного вибору та коротке сповіщення в треї; реалізовано через `QScreen` + Linux `netlink` / Windows `WM_DEVICECHANGE` без фонового опитування).
  - Перегляд збережених девайсів прямо на картці профілю, швидке застосування в 1 клік, оновлення та видалення з підтвердженням.
- **Нативна інтеграція в робочий стіл (KDE Wayland та Windows 10 / 11):**
  - Закріплений на шпалерах позаду вікон (`LayerBottom` на Wayland / `HWND_BOTTOM` + `WS_EX_TOOLWINDOW` на Windows), перетягується мишею (включно з перенесенням між моніторами на Windows) без заїзду під панель завдань, зберігає позицію, керується із системного трею та ПКМ.
  - На Windows 10/11 підтримується автосинхронізація зі світлою/темною темою Windows, акцентом DWM, живим заломленням шпалер (`SPI_GETDESKWALLPAPER` / `TranscodedWallpaper`), автозапуском (`HKCU\...\Run`) і перевіркою оновлень із GitHub Releases.

---

## Встановлення на Windows 10 / 11

### Варіант 1 — Готова збірка (рекомендовано)

Завантажте `BatteryWidget-Windows-x64-Setup.exe` (інсталятор) або `BatteryWidget-Windows-x64.zip` (портативна версія) зі сторінки **[GitHub Releases](https://github.com/kiseqwe/BatteryWidget/releases)** або з артефактів останньої збірки у вкладці **Actions**.

- **Драйвери / `udev` не потрібні:** HID-пристрої працюють одразу після запуску (якщо фірмове ПЗ на кшталт G HUB / Synapse ексклюзивно блокує пристрій, закрийте його або перевірте діагностику через `battery-widget.exe --once --debug`).
- Конфігурація зберігається у `%LOCALAPPDATA%\battery-widget\` (не зачіпається при оновленні).

### Варіант 2 — Локальна збірка з вихідного коду (MSVC + Qt6)

Встановіть **Visual Studio 2022** (Desktop development with C++), **CMake**, **Ninja** та **Qt 6.8+ (`msvc2022_64` + `QtSvg`)**, відкрийте *x64 Native Tools Command Prompt* або PowerShell із середовищем MSVC і запустіть:

```powershell
.\packaging\windows\build-windows.ps1 -QtDir "C:\Qt\6.8.3\msvc2022_64" -PackageZip
```

Додатково можна передати `-BuildInstaller` (якщо встановлено **Inno Setup 6**), щоб зібрати `BatteryWidget-Windows-x64-Setup.exe`.

---

## Залежності (Arch Linux / CachyOS)

```bash
sudo pacman -S --needed cmake ninja gcc qt6-base qt6-svg layer-shell-qt kwindowsystem hwdata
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
- `./install.sh --udev` — додатково встановити `udev`-правила для бездротових HID-донглів (Logitech, Razer, HyperX, ATK, WLmouse, Lamzu тощо);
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

## Права `udev` (для бездротових HID-донглів)

Щоб віджет міг читати заряд та статус зарядки з `/dev/hidraw*` без `root` (Logitech G435/HID++, Razer, HyperX, VGN/VXE/ATK, WLmouse, Lamzu, Pulsar, Attack Shark тощо), встановіть готове правило з репозиторію:

```bash
sudo cp packaging/70-battery-widget.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger --action=change --subsystem-match=hidraw
```

Або запустіть `./install.sh --udev`. Після цього достатньо перепідключити донгл (або перезапустити віджет).

---

## Перевірка заряду з терміналу (CLI) та діагностика

Можна перевірити всі знайдені бездротові пристрої (відсоток, напругу в мВ, статус, частоту, DPI) прямо в терміналі, навіть коли сам віджет уже запущений:

```bash
battery-widget --once
```

Детальний протокольний трас (усі `/dev/hidraw*` вузли, TX/RX байти, `errno` та кроки G435/HID++):

```bash
battery-widget --once --debug
# або
BW_DEBUG=1 battery-widget --once
```

У GUI також додано пункт **«Оновити зараз»** у меню трею та в контекстному меню віджета (примусово оновлює заряд в обхід 15-хвилинного таймера G435).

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
