# BatteryWidget

Нативний настільний віджет заряду бездротових пристроїв для **CachyOS / KDE Plasma 6 (Wayland)**, написаний на **C++20 + Qt6/QML + `LayerShellQt` + `KWindowEffects`**.

## Можливості
- **Жива телеметрія VGN Dragonfly 4K (`3554:f505`):** заряд (`%`), напруга (`В`), частота опитування (`Hz`), активний `DPI`, коректне збереження кешу в режимі сну.
- **Трекер циклу розряду:** чистий активний час роботи миші на картці + календарний час, дата старту циклу й дельта `%` у підказці при наведенні. Захищений від стрибків часу при сні ПК та відскоку напруги батареї (+2…4%).
- **Адаптивний вигляд у стилі macOS (Варіант A):**
  - 1 девайс — горизонтальна скляна капсула з кільцем і параметрами праворуч;
  - 2+ девайсів — компактна горизонтальна смуга кругових кілець.
- **Просте додавання нових девайсів без перекомпіляції:**
  - стандартні Bluetooth / `UPower` девайси (навушники, клавіатури, геймпади, миші) — через пункт меню в треї **«Додати девайс…»**;
  - нестандартні OEM HID-миші (VGN, VXE, ATK, Lamzu тощо) — через JSON-профілі в `~/.config/battery-widget/profiles/`.
- **Нативна поведінка на KDE Wayland:** закріплений на шпалерах позаду вікон (`LayerBottom`), перетягується мишею із запам'ятовуванням позиції, не потрапляє в `Alt+Tab`, повністю закривається через **«Вийти»** в треї.

---

## Збірка та запуск

```bash
cmake -B build -G Ninja
cmake --build build
./build/battery-widget
```

### Запуск unit-тестів
```bash
ctest --test-dir build --output-on-failure
```

### Встановлення (опційно)
```bash
cmake --install build --prefix ~/.local
```

### Автозапуск у KDE Plasma (опційно)
```bash
mkdir -p ~/.config/autostart
cp build/battery-widget.desktop ~/.config/autostart/
```

---

## Права `udev` (опційно для дротової зарядки VGN)

Для бездротового приймача `3554:f505` достатньо вашого правила `/etc/udev/rules.d/99-vgn-dragonfly.rules`. Якщо хочете, щоб віджет також бачив статус **«Заряджається»**, коли миша підключена по кабелю (`3554:f506`), можна додати правило для всіх пристроїв Compx (`3554`):

```udev
KERNEL=="hidraw*", SUBSYSTEM=="hidraw", ATTRS{idVendor}=="3554", MODE="0666"
```

Після зміни виконайте:
```bash
sudo udevadm control --reload-rules && sudo udevadm trigger
```

---

## Додавання власних HID-девайсів через JSON-профілі

Покладіть `.json`-файл у `~/.config/battery-widget/profiles/` (папку можна відкрити прямо з діалогу **«Додати девайс…»**) і перезапустіть віджет.

### 1. Пристрій на базі Compx 17-byte (`compx_17b`: VGN / VXE / ATK / Lamzu)
```json
{
  "id": "vxe-r1-pro",
  "name": "VXE R1 Pro",
  "icon": "mouse",
  "protocol": "compx_17b",
  "match": [
    { "vendor_id": "3554", "product_ids": ["f58a"], "report_id": 8, "wired": false }
  ],
  "capabilities": ["battery", "voltage", "polling_rate", "dpi"],
  "poll_battery_sec": 5,
  "poll_settings_sec": 15
}
```

### 2. Довільний простий HID-пристрій (`hid_template`)
Підтримує `"transport": "output"` (Output/Input репорти) та `"transport": "feature"` (`HIDIOCSFEATURE`/`HIDIOCGFEATURE`), чексуми `"none"`, `"compx_55"`, `"xor"`:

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
