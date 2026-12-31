# Troubleshooting

## The session will not start

Run `"${RIVER_BIN:-river}" -version` and confirm River 0.5.x. Launch `~/.local/bin/seatwave` from a text console and keep any error messages. If the console lacks a D-Bus session, use `dbus-run-session -- ~/.local/bin/seatwave`.

Use the system Python for GTK. Check `python3 -c 'import gi, cairo'`. See the [distribution instructions](Installation.md) for missing libraries.

## The second keyboard types in the wrong window

Check the seat badge. **D** means the default seat. Run `~/.local/lib/seatwave/river-seat-config --list` inside River and compare the names with your [seat assignments](Seats.md). Log out and back in after changes.

## I lost a window or a panel

- Press **Meta+W** and type the application or window title. The overview includes minimized windows. If a preview is unavailable you may see an app icon.
- In Canvas, press **Meta+Z** then **0** to fit every window on the map. Click the missing window.
- Right-click the background and open **Seatwave Settings → Panels**. Check **Visible** and the selected display, then apply the layout.

## A new shortcut does nothing

A saved `~/.config/river/jrwm.conf` replaces the default shortcuts. Check **Settings → Edit config**. For Canvas zoom, try **Meta+P** and search for `zoom`. Check that `wlr-randr --json` lists the display. For gestures, check touchpad access and the configured finger count.

## Report a problem

Include the distribution, River version, Seatwave commit, window mode, number of displays and seats, and steps to reproduce it. Remove personal data from logs and screenshots before opening an [issue](https://github.com/Mandarancio/seatwave/issues).

[Handbook](Home.md) · [Additional checks](https://github.com/Mandarancio/seatwave#troubleshooting)
