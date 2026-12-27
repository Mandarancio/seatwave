# MPX River desktop

MPX River is a window manager and desktop shell for the River compositor.
It provides a stacking desktop with independent keyboard focus
for up to six named mouse and keyboard pairs. Everyone shares the same applications,
files, workspace layout and session lock. Use it with trusted participants.

![Seat 1 focused on GTK4 Settings and seat 2 focused on a terminal, tiled side by side.](two-seats.png)

## Find and open apps

Click **Apps** and choose a category, or start typing to search all apps by name,
keyword or executable. Use the wheel or page buttons to browse. Click a result
or use the arrow keys and **Enter**. **Backspace** removes a character and
**Esc** closes the launcher. The badge in the search bar identifies the seat
whose keyboard controls it. Click the field with another pointer to take over.

![The Apps menu with Internet selected and seat 1 ready to search](launcher.png)

## Personalize the desktop

Click the gear on the status panel or right-click empty desktop space.
All seats share the desktop. Each display can have its own panels.

![MPX desktop with the wallpaper settings open](desktop.png)

- **Wallpaper** offers three colour presets and a local image picker. Choose
  Fill screen to crop, Fit image to keep the whole picture or Stretch to cover
  the screen without cropping. Toggle desktop icons and click **Apply wallpaper**.
- **Panels** lets you edit shared defaults or select a display by connector.
  Click **Apply panels** to save changes across all displays. **Use defaults**
  removes the selected display’s override when you apply.
- **Shortcuts** lets you search installed applications, pin them to the panel
  or desktop and reorder pinned apps. Click **Save shortcuts**. Home, Trash,
  Settings and the contents of the XDG Desktop folder appear automatically.
- Click the bell to open notification history, dismiss alerts and
  manage Do Not Disturb. Right-click the widget to toggle Do Not Disturb.
  Hover over the clock for a calendar. Right-click the gear to edit panels.

![Panel settings with a display-specific taskbar](panels.png)

Choose **Taskbar** to move it to the top or bottom, resize it, switch to
icon-only tasks or hide individual controls. Choose **Widget panel 1** to
customize the status panel. **+ Add panel** creates another widget panel.
Use the section selectors and arrows to arrange widgets. Panels on the same
edge stack, with the taskbar closest to the windows. The pinned app list
is shared by panels that include the Pinned apps widget. Hover over status
icons for details. Right-click the desktop to reopen Settings if all panels
are hidden.

Preferences live in `~/.config/river/desktop.json` (or under `$XDG_CONFIG_HOME`).
Image files stay in their original location. If a wallpaper disappears, the
desktop uses the last selected preset.

## Install and start

Use a River build exposing `river_window_manager_v1` version 4 or later,
`river_layer_shell_v1`, `river_xkb_bindings_v1` and `river_input_manager_v1`.
The desktop was tested with River 0.5.2. River 0.3.x cannot run this WM.

- Build with a C compiler, Make, pkg-config, wayland-scanner, Wayland client,
  xkbcommon, json-c, GTK 3, Cairo, Pango and GLib/GIO development files, and Rust with Cargo.
- Install Python 3, PyGObject with Cairo support, GTK 4.12+, gtk4-layer-shell
  with introspection bindings, an Xcursor theme such as Adwaita, Waybar with
  image support, SwayNotificationCenter (swaync), swayidle and swaylock or
  swaylock-effects. Use a single notification daemon. Install JetBrainsMono Nerd Font or Symbols Nerd Font for the status icons.
  Papirus icons are recommended.
- For display setup install wlr-randr with JSON support. For panel actions
  install xdg-utils, a default file manager,
  nm-connection-editor, pavucontrol and pactl. The optional Super+Return and
  Super+D shortcuts use Ghostty and Fuzzel.

From the repository root, run `./install.sh` as your normal user. This
builds and tests jrwm, installs the session under `~/.local/lib/mpx-river/`,
generates cursor themes and adds `~/.local/bin/mpx-river`. It preserves your
existing River init and seat mapping. Re-run after changing the build or cursor theme.

Start `~/.local/bin/mpx-river` from a TTY with a user D-Bus session. To select a
different River build, run `RIVER_BIN=/path/to/river ~/.local/bin/mpx-river`.
Set `MPX_WALLPAPER` for the initial image before saving preferences. To leave,
click **Apps → Log out → End session?**. This closes the session for everyone.

## Pair devices

Open **Settings → Seats**. Give each mouse and its keyboard the same
number, save, then log out and back in. Unmapped devices stay on River's
default seat, marked **D**. The configurator matches exact device names.
Identically named devices share a mapping. Unplugging a mouse leaves its
keyboard assigned.

For manual setup, run `~/.local/lib/mpx-river/river-seat-config --list` inside
River. Edit `~/.config/river/seats.conf` (or use `$XDG_CONFIG_HOME/river/`).
The file uses one assignment per line, from `seat-a` through `seat-f`.

```text
seat-a=Logitech Wireless Mouse
seat-a=Logitech Wireless Keyboard PID:4023
seat-b=KB150 KB & MS Mouse
seat-b=KB150 KB & MS
```

The cursor badge sits beside the visible pointer. Its colour matches the
window outline, title bar tint and taskbar badge. When seats share focus,
the outline blends their colours and the taskbar shows each seat number.
Applications that draw their own cursor can override the badge.

Floating windows have rounded frames and click-through shadows. Snapped and
maximized windows sit flush. Apps that request client-side decorations keep
their own header bar and controls. Drag that header to snap the window.

## Arrange displays

Open **Settings → Displays**.
Select a connector in the list or click its rectangle. Set resolution, refresh,
rotation and scale, then drag the displays into position. **Row**, **Column** and
**Grid** arrange them automatically. Horizontal and vertical offsets use logical
pixels. Click **Refresh** after plugging in a monitor.

**Try layout** checks for overlaps, keeps at least one display active and asks
River to test the changes. Choose **Keep and save** within 15 seconds or the
tool requests the previous layout. Closing the window during a trial also
reverts the changes. If a monitor disconnects during a trial, refresh the list.

The session restores confirmed layouts from `~/.config/river/outputs.json`
(or `$XDG_CONFIG_HOME/river/`) at login and when connectors change. Existing
`[x, y]` entries are supported. New connectors go to the right of known ones.
To reset a bad profile, rename that file before starting River.

## Mouse controls

| Gesture | Result |
| --- | --- |
| Click a window or task | Raise and focus it for your seat. Restore it if minimized. |
| Drag the title bar | Move the window, including between outputs. Drag a border or corner to resize. |
| Drop near a side, corner, top or bottom | Snap to a half, quarter, maximized area or lower half. A tinted preview shows the destination. |
| Double-click the title or click the square | Maximize or restore. The other buttons minimize and close. |
| Right-click a title or task | Pick a layout, restore, enter full screen, close or send to another desktop. Exit full screen at the top centre. |
| Click Apps | Browse installed programs with the wheel or arrows. Click a number to change desktops. |
| Click the taskbar desktop number | Hide visible windows or bring them back. |
| Click Home, Settings, network, audio or Lock | Open the corresponding tool. Right-click audio to mute. |

Each output starts with a taskbar and a status panel. The desktop visible on an output is shared.
Two seats can drag different windows at once. The first drag owns that window
until release. New windows use the last interacting seat as a placement hint.

## Development and verification

Run `make` to build both native components or `make check` to run the C, Rust
and Python tests. Run `make install` as your normal user to install the full
desktop. The River compositor is a separate runtime dependency.

- `make -C jrwm check` builds the WM and tests geometry, focus, dragging, app categories and search ranking.
- `cargo test --locked --manifest-path river-seat-config/Cargo.toml` tests device mapping.
- For a live check, snap two terminals to opposite halves and type into each
  from its own keyboard. Select one terminal with both pointers, verify both
  badges, then minimize it and restore it from the taskbar.
- `jrwm/desktop.c` draws decorations and shell surfaces. `layout.c` manages focus
  and grabs. `geometry.c` computes logical screen rectangles. The default build
  uses `config-mpx.c`. See `jrwm/CONTRIBUTING.md` before contributing upstream.
- `python3 session/test_launch.py` checks D-Bus fallback and duplicate launch prevention.
- `python3 session/test_cursors.py` checks badge placement, cursor pixels,
  hotspots and animation timing.
- `python3 session/test_displays.py` checks scaled and rotated layouts,
  compatibility with older profiles, validation and the display dry run.
- `python3 session/test_appearance.py` checks preference merging, widget order,
  per-display layouts, hidden panels, notification controls and missing applications.

## Project origins

This repository preserves the River-specific history from the
`wayland-multipointer` project. The window manager is a fork of JrWM.
The [seat configurator](river-seat-config/README.md) is derived from
river-seat-configurator. See [LICENSE](LICENSE), [JrWM licensing](jrwm/LICENSE)
and the [component license texts](river-seat-config/LICENSES/) for details.
Keep the copyright and license notices in the Wayland protocol files.
