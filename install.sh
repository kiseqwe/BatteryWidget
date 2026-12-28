#!/usr/bin/env bash
set -euo pipefail

PREFIX="${PREFIX:-$HOME/.local}"
AUTOSTART=1
START_AFTER=1
INSTALL_UDEV=0

for arg in "$@"; do
    case "$arg" in
        --no-autostart) AUTOSTART=0 ;;
        --no-start)     START_AFTER=0 ;;
        --udev)         INSTALL_UDEV=1 ;;
        --prefix=*)     PREFIX="${arg#*=}" ;;
        -h|--help)
            echo "Використання: ./install.sh [--prefix=~/.local] [--udev] [--no-autostart] [--no-start]"
            exit 0
            ;;
        *)
            echo "Невідомий параметр: $arg" >&2
            exit 1
            ;;
    esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

for cmd in cmake ninja g++; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "Помилка: не знайдено '$cmd'. Встановіть залежності збірки (див. README.md)." >&2
        exit 1
    fi
done

echo "==> Конфігурація Release-збірки (prefix: $PREFIX)..."
cmake -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX"

echo "==> Компіляція..."
cmake --build build -j"$(nproc)"

if [[ -d "$SCRIPT_DIR/tests" ]]; then
    echo "==> Перевірка unit-тестів..."
    ctest --test-dir build --output-on-failure
fi

echo "==> Встановлення у $PREFIX..."
cmake --install build

if [[ "$AUTOSTART" -eq 1 ]]; then
    mkdir -p "$HOME/.config/autostart"
    cp "$PREFIX/share/applications/battery-widget.desktop" \
       "$HOME/.config/autostart/battery-widget.desktop"
    echo "==> Додано в автозапуск: $HOME/.config/autostart/battery-widget.desktop"
fi

if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "$PREFIX/share/icons/hicolor" >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
fi
if command -v kbuildsycoca6 >/dev/null 2>&1; then
    kbuildsycoca6 --noincremental >/dev/null 2>&1 || true
fi

if [[ "$INSTALL_UDEV" -eq 1 ]]; then
    echo "==> Встановлення udev-правил для HID-донглів (потрібен sudo)..."
    sudo cp "$SCRIPT_DIR/packaging/70-battery-widget.rules" /etc/udev/rules.d/70-battery-widget.rules
    sudo udevadm control --reload-rules
    sudo udevadm trigger --action=change --subsystem-match=hidraw
else
    echo "Підказка: для бездротових донглів (Logitech/Razer/HyperX/ATK/WLmouse/Lamzu) встановіть udev-правила:"
    echo "  ./install.sh --udev"
    echo "  або: sudo cp packaging/70-battery-widget.rules /etc/udev/rules.d/ && sudo udevadm control --reload-rules && sudo udevadm trigger --action=change --subsystem-match=hidraw"
fi

if [[ "$START_AFTER" -eq 1 ]]; then
    pkill -x -TERM battery-widget >/dev/null 2>&1 || true
    sleep 0.3
    nohup "$PREFIX/bin/battery-widget" >/dev/null 2>&1 </dev/null &
    echo "==> Запущено: $PREFIX/bin/battery-widget"
fi

echo "Готово! Запускайте з меню програм (BatteryWidget) або командою: battery-widget"
