#!/bin/sh
# Install an opt-in session. Leave existing River startup files alone.
set -eu
cd "$(dirname "$0")"
export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$PWD/river-seat-config/target}"
prefix=${HOME}/.local
lib=$prefix/lib/mpx-river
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
install -m755 jrwm/jrwm session/river-init session/river-outputs session/mpx-lock \
    session/mpx-settings session/mpx-launch session/mpx-tray session/mpx-activity session/mpx-quick session/mpx-devices session/mpx-volume session/mpx-desktop session/make-seat-cursors "$lib/"
install -m755 "$CARGO_TARGET_DIR/release/river-multi-seat-configurator" \
    "$lib/river-seat-config"
install -m644 session/displays.py session/canvas.py session/power.py session/appearance.py session/wallpaper.py session/touchpad.py session/personalize.py session/default_apps.py session/settings.css session/lock.ini session/lock.css session/notifications.py session/notifications.css session/panel_status.py session/popup.py "$lib/"
apps=${XDG_DATA_HOME:-$prefix/share}/applications
install -Dm644 session/org.mpx.Settings.desktop "$apps/org.mpx.Settings.desktop"
if [ ! -e "$config/seats.conf" ]; then
    install -m644 session/seats.conf "$config/"
fi
"$lib/make-seat-cursors"
install -m755 session/mpx-river session/mpx-screenshot "$prefix/bin/"
echo "Start from a TTY with $prefix/bin/mpx-river"
