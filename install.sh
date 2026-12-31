#!/bin/sh
# Install an opt-in session. Leave existing River startup files alone.
set -eu
cd "$(dirname "$0")"
# Print the same package list that setup passes to the native package manager.
dependencies() {
    case "$1" in
        debian|ubuntu)
            manager=apt-get
            packages='build-essential ca-certificates pkg-config cargo rustc libwayland-dev libwayland-bin
                libxkbcommon-dev libinput-dev libudev-dev libsystemd-dev libjson-c-dev libgtk-3-dev
                libglib2.0-dev libcairo2-dev libpango1.0-dev dbus-user-session dbus-daemon python3
                python3-gi python3-gi-cairo python3-cairo python3-pil gir1.2-gtk-4.0
                gir1.2-gtk4layershell-1.0 adwaita-icon-theme papirus-icon-theme sway-notification-center
                swayidle swaylock wlr-randr libnotify-bin xdg-utils xdg-user-dirs grim slurp
                wl-clipboard thunar gvfs network-manager-gnome pavucontrol pulseaudio-utils foot'
            ;;
        fedora)
            manager=dnf
            packages='git gcc make pkgconf-pkg-config rust cargo wayland-devel libxkbcommon-devel
                libinput-devel systemd-devel json-c-devel gtk3-devel glib2-devel cairo-devel pango-devel
                river dbus-daemon python3 python3-gobject python3-cairo python3-pillow gtk4
                gtk4-layer-shell adwaita-cursor-theme papirus-icon-theme cascadia-code-nf-fonts
                SwayNotificationCenter swayidle swaylock wlr-randr libnotify xdg-utils xdg-user-dirs
                grim slurp wl-clipboard Thunar gvfs nm-connection-editor pavucontrol pulseaudio-utils
                foot'
            ;;
        arch)
            manager=pacman
            packages='base-devel git rust pkgconf wayland libxkbcommon libinput systemd-libs json-c gtk3 glib2
                cairo pango river dbus python python-gobject python-cairo python-pillow gtk4
                gtk4-layer-shell adwaita-cursors papirus-icon-theme ttf-nerd-fonts-symbols swaync
                swayidle gtklock swaylock wlr-randr libnotify xdg-utils xdg-user-dirs grim slurp
                wl-clipboard thunar gvfs nm-connection-editor pavucontrol libpulse foot'
            ;;
        *) echo "Unsupported distribution $1. See README.md for manual installation." >&2; exit 1 ;;
    esac
}

case ${1:-} in
    --print-deps|--setup)
        if [ "$1" = --print-deps ] && [ "$#" = 2 ]; then
            distro=$2
        else
            [ "$#" = 1 ] || exit 2
            # shellcheck disable=SC1091
            . /etc/os-release
            distro=$ID
        fi
        dependencies "$distro"
        action=$1
        # Lists above contain only literal package names.
        # shellcheck disable=SC2086
        set -- $packages
        if [ "$action" = --print-deps ]; then
            printf '%s\n' "$*"
            exit
        fi
        if [ "$(id -u)" = 0 ]; then
            echo 'Run --setup as your normal user. Only the package manager needs sudo.' >&2
            exit 1
        fi
        case "$manager" in
            apt-get) sudo apt-get update && sudo apt-get install "$@" || exit 1 ;;
            dnf) sudo dnf install "$@" ;;
            pacman) sudo pacman -Syu --needed "$@" ;;
        esac
        ;;
    '') ;;
    *) echo 'Usage: ./install.sh [--setup | --print-deps [arch|fedora|debian|ubuntu]]' >&2; exit 2 ;;
esac
export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$PWD/river-seat-config/target}"
prefix=${HOME}/.local
lib=$prefix/lib/seatwave
config=${XDG_CONFIG_HOME:-$HOME/.config}/river
make -C jrwm check
python3 session/test_displays.py
python3 session/test_appearance.py
python3 session/test_default_apps.py
python3 session/test_power.py
python3 session/test_launch.py
python3 session/test_tray.py
python3 session/test_screenshot.py
python3 session/test_cursors.py
cargo build --manifest-path river-seat-config/Cargo.toml --release --locked
install -d "$lib" "$prefix/bin" "$config"
install -m755 jrwm/jrwm session/river-init session/river-outputs session/seatwave-lock \
    session/seatwave-settings session/seatwave-launch session/seatwave-tray session/seatwave-activity session/seatwave-quick session/seatwave-devices session/seatwave-volume session/seatwave-power session/seatwave-desktop session/make-seat-cursors "$lib/"
install -m755 "$CARGO_TARGET_DIR/release/river-multi-seat-configurator" \
    "$lib/river-seat-config"
install -m644 session/displays.py session/canvas.py session/power.py session/appearance.py session/wallpaper.py session/touchpad.py session/personalize.py session/default_apps.py session/settings.css session/lock.ini session/lock.css session/notifications.py session/notifications.css session/panel_status.py session/popup.py "$lib/"
apps=${XDG_DATA_HOME:-$prefix/share}/applications
install -Dm644 session/org.seatwave.Settings.desktop "$apps/org.seatwave.Settings.desktop"
if [ ! -e "$config/seats.conf" ]; then
    install -m644 session/seats.conf "$config/"
fi
"$lib/make-seat-cursors"
install -m755 session/seatwave session/seatwave-screenshot "$prefix/bin/"
ln -sfn ../lib/seatwave/seatwave-settings "$prefix/bin/seatwave-settings"

# Existing River init files and saved keybindings may still use the old names.
legacy=$prefix/lib/mpx-river
if [ -d "$legacy" ] && [ ! -L "$legacy" ]; then
    if [ -f "$legacy/river-init" ] && [ ! -L "$legacy/river-init" ] &&
            grep -qx 'mpx-desktop &' "$legacy/river-init"; then
        ln -sfn ../seatwave/river-init "$legacy/river-init"
    fi
    ln -sfn seatwave "$prefix/bin/mpx-river"
    ln -sfn seatwave-screenshot "$prefix/bin/mpx-screenshot"
    for helper in "$lib"/seatwave-*; do
        ln -sfn "${helper##*/}" "$lib/mpx-${helper##*seatwave-}"
    done
fi
# Keep old pinned desktop IDs launchable without a second Settings menu entry.
old_settings=$apps/org.mpx.Settings.desktop
if [ -f "$old_settings" ] && [ ! -L "$old_settings" ] && grep -qx 'Exec=mpx-settings' "$old_settings"; then
    sed '/^Type=Application$/a NoDisplay=true' session/org.seatwave.Settings.desktop > "$old_settings"
fi
state=${XDG_STATE_HOME:-$HOME/.local/state}
if [ -d "$state/mpx-river/activities" ] && [ ! -e "$state/seatwave/activities" ]; then
    install -d "$state/seatwave"
    cp -R "$state/mpx-river/activities" "$state/seatwave/"
fi
if ! command -v "${RIVER_BIN:-river}" >/dev/null && [ ! -x "$lib/river-package/bin/river" ]; then
    echo 'Install River 0.5.x before launch. See README.md for Debian and Ubuntu options.' >&2
fi
echo "Start from a TTY with $prefix/bin/seatwave"
