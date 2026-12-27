# MPX River desktop

MPX River is a window manager and desktop shell for the River compositor.
It provides a stacking desktop with independent keyboard focus
for up to six named mouse and keyboard pairs. Everyone shares the same applications,
files, workspace layout and session lock. Use it with trusted participants.

[Arch Linux](#arch-linux) · [Fedora](#fedora) · [Build and launch](#build-and-launch) · [X11 apps](#run-x11-apps) · [Seats](#pair-devices) · [Displays](#arrange-displays)

![Seat 1 focused on GTK4 Settings and seat 2 focused on a terminal, tiled side by side.](two-seats.png)

## Install and start

Use **River 0.5.x** with the separate MPX window manager. River Classic
0.3.x cannot run MPX. The compositor must expose `river_window_manager_v1`
version 4 or later, `river_layer_shell_v1`, `river_xkb_bindings_v1` and
`river_input_manager_v1`. The screenshots come from a nested River 0.5.2
session on Arch Linux. The Fedora package list was checked against Fedora's
index, but the session has not been tested on Fedora.

Choose your distribution below. These instructions assume a working graphics
stack and a normal user account. Keep your existing desktop available for
the first test. The commands include Foot as a native Wayland terminal
and Thunar for desktop folders. You can keep another default file manager.

### Arch Linux

Check which compositor owns the command if you already have River installed.

```sh
pacman -Q river river-classic
```

A missing package is expected. Arch's [river](https://archlinux.org/packages/extra/x86_64/river/)
conflicts with [river-classic](https://archlinux.org/packages/extra/x86_64/river-classic/).
Review Pacman's proposed changes before accepting a replacement. If you need
to keep Classic, use a separate compatible River build with `RIVER_BIN` below
and omit `river` from the package command.

```sh
sudo pacman -Syu --needed base-devel git rust pkgconf wayland libxkbcommon \
  json-c gtk3 glib2 cairo pango river dbus python python-gobject python-cairo \
  gtk4 gtk4-layer-shell adwaita-cursors papirus-icon-theme ttf-nerd-fonts-symbols \
  waybar swaync swayidle swaylock wlr-randr libnotify xdg-utils thunar gvfs \
  nm-connection-editor pavucontrol libpulse foot
```

If you already use rustup with a recent stable toolchain, omit `rust` to
keep that toolchain. Continue to [Build and launch](#build-and-launch).

### Fedora

Use a DNF-based Fedora installation such as Fedora 44 or 45. Check the
[River package](https://packages.fedoraproject.org/pkgs/river/river/)
for your release. If DNF only offers an older version, update the repositories
or omit `river` from the DNF command and select a separate 0.5.x build with
`RIVER_BIN`. Fedora names the notification package
[SwayNotificationCenter](https://packages.fedoraproject.org/pkgs/SwayNotificationCenter/SwayNotificationCenter/)
and the layer-shell bindings ship with
[gtk4-layer-shell](https://packages.fedoraproject.org/pkgs/gtk4-layer-shell/gtk4-layer-shell/).

```sh
dnf --refresh info river
sudo dnf install git gcc make pkgconf-pkg-config rust cargo wayland-devel \
  libxkbcommon-devel json-c-devel gtk3-devel glib2-devel cairo-devel pango-devel \
  river dbus-daemon python3 python3-gobject python3-cairo gtk4 gtk4-layer-shell \
  adwaita-cursor-theme papirus-icon-theme cascadia-code-nf-fonts waybar \
  SwayNotificationCenter swayidle swaylock wlr-randr libnotify xdg-utils \
  Thunar gvfs nm-connection-editor pavucontrol pulseaudio-utils foot
```

### Build and launch

1. Open a terminal in the extracted or cloned `mpx-river` directory, beside
   `install.sh`. Use the system Python outside a virtual environment. Check
   the compositor and build tools.

   ```sh
   river -version
   cargo --version
   pkg-config --modversion wayland-client xkbcommon json-c gtk+-3.0 pangocairo gio-unix-2.0
   ```

2. Run the tests and install as your regular user. The first Cargo build
   needs access to the dependencies in `river-seat-config/Cargo.lock`.

   ```sh
   make check
   make install
   ```

   The installer writes `~/.local/lib/mpx-river/`, `~/.local/bin/mpx-river`
   and six cursor themes under `~/.local/share/icons/`. It creates
   `~/.config/river/seats.conf` only if absent and keeps your River init.
   Re-run both commands after updating the source.

3. Save your work, log out of the graphical session and switch to a text
   console, for example with **Ctrl+Alt+F3**. Log in locally and run the
   launcher as the same user. Starting plain `river` uses its own init.

   ```sh
   ~/.local/bin/mpx-river
   ```

   If the console has no user D-Bus session, use
   `dbus-run-session -- ~/.local/bin/mpx-river`. To select a separate
   compositor, check its version and launch with
   `RIVER_BIN=/path/to/river ~/.local/bin/mpx-river`.

4. Look for an **Apps** button and a gear icon. Open **Apps → Foot** and
   **Settings → Seats**. Pair your devices, then log out and start MPX
   again to apply the assignments. **Apps → Log out → End session?**
   ends the shared session for everyone.

The optional **Super+Return** and **Super+D** bindings launch Ghostty and
Fuzzel. Use the Apps menu if those programs are absent.

## Run X11 apps

River runs legacy X11 programs through [Xwayland](https://man.archlinux.org/man/Xwayland.1).
Install the server and XTerm for a quick test. If River is running, log out
and restart MPX after installing the server.

**Arch Linux** uses [xorg-xwayland](https://archlinux.org/packages/extra/x86_64/xorg-xwayland/).

```sh
sudo pacman -S --needed xorg-xwayland xterm
```

**Fedora** uses [xorg-x11-server-Xwayland](https://packages.fedoraproject.org/pkgs/xorg-x11-server-Xwayland/xorg-x11-server-Xwayland/).

```sh
sudo dnf install xorg-x11-server-Xwayland xterm
```

Open **Apps → Foot** inside MPX and run the following checks there. If
you launched with a custom `RIVER_BIN`, check that same binary.

```sh
"${RIVER_BIN:-river}" -version
command -v Xwayland
printf 'Wayland=%s  X11=%s\n' "$WAYLAND_DISPLAY" "$DISPLAY"
xterm
```

If your build lacks Xwayland support, installing the server alone cannot
enable it. Select a River build with Xwayland compiled in before testing.

On River 0.5.2, look for `+xwayland` in the version output and a nonempty
`DISPLAY`. Type in XTerm to confirm keyboard input. Other X11 apps launch
normally through **Apps** or their executable. Let River assign the display
number. Hard-coding `:0` can send windows to another X server.

![XTerm receiving keyboard input through Xwayland on River](x11.png)

For an app with both backends, try one of these per-process overrides,
replacing the example command with the installed executable. The app must
include the relevant [GTK X11 backend](https://docs.gtk.org/gtk3/x11.html)
or [Qt xcb plugin](https://doc.qt.io/qt-6/qpa.html).

```sh
GDK_BACKEND=x11 your-gtk-app
QT_QPA_PLATFORM=xcb your-qt-app
```

Keep these overrides local to the application. The MPX shell needs Wayland.
For simultaneous input, test each program with both seats. The XTerm check
verified one keyboard. Independent focus and numbered cursors in X11 apps
can vary. Prefer native Wayland clients for shared work.

If XTerm reports **Can't open display**, confirm you ran it inside MPX and
that the selected River build supports Xwayland. The installed launcher
uses River's default behavior. Remove [`-no-xwayland`](https://man.archlinux.org/man/extra/river/river.1.en)
from any custom preview wrapper and restart the session.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Missing desktop or unsupported protocol | Check the selected compositor with `"${RIVER_BIN:-river}" -version` and read the startup output on the console. Use the MPX launcher. |
| Missing GTK or Cairo imports | Run `python3 -c 'import gi, cairo'` with the distribution Python. Check the install commands for PyGObject, GTK 4.12+ and gtk4-layer-shell. |
| Missing panel glyphs | Install the Nerd Font package for your distribution and restart the session. |
| No display controls | Run `wlr-randr --json` inside MPX. The display editor needs JSON output. |
| Missing notifications | Run only one notification daemon. MPX starts `swaync` itself. |
| Input remains on seat D | Compare exact device names with [Pair devices](#pair-devices) and check `~/.cache/river-seat-config.log`. |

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

## Pair devices

Open **Settings → Seats**. Give each mouse and its keyboard the same
number, save, then log out and back in. Unmapped devices stay on River's
default seat, marked **D**. The configurator matches exact device names.
Identically named devices share a mapping. Unplugging a mouse leaves its
keyboard assigned.

![Seats settings showing a virtual keyboard and pointer assigned to seat 1](seats.png)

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

![Displays settings showing two virtual outputs arranged side by side](displays.png)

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
