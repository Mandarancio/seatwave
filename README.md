# Seatwave

Seatwave is a window manager and desktop shell for the River compositor.
It provides a stacking desktop with independent keyboard focus
for up to six named mouse and keyboard pairs. Everyone shares the same applications,
files, workspace layout and session lock. Use it with trusted participants.

[Project website](https://mandarancio.github.io/seatwave/) · [Handbook](https://mandarancio.github.io/seatwave/wiki/) · [GitHub Wiki](https://github.com/Mandarancio/seatwave/wiki) · [Install](#install-and-start) · [Debian and Ubuntu](#debian-and-ubuntu) · [Arch Linux](#arch-linux) · [Fedora](#fedora) · [Build and launch](#build-and-launch) · [X11 apps](#run-x11-apps) · [Panels](#configure-panels) · [Seats](#pair-devices) · [Displays](#arrange-displays) · [Roadmap](ROADMAP.md)

[![Two seats type in separate windows, drag them simultaneously and exchange focus](media/seatwave.webp)](media/seatwave.mp4?raw=true)

**[Watch the desktop walkthrough](media/seatwave.mp4?raw=true)** · 5 min 41 s · MP4 · 1440 × 900 · Silent with on-screen instructions

The preview shows two virtual keyboards and pointers driving independent seats
in a nested River session. The full video includes 12 chapters. The swipes replay simulated
three-finger input through Seatwave’s gesture handler.

<details>
<summary>Walkthrough chapters</summary>

| Start | Demonstration |
| --- | --- |
| 0:00 | Type, move windows and exchange focus on two seats |
| 0:20 | Pair a keyboard and mouse in Settings |
| 0:28 | Launch apps, stack tabs, tile and link windows, then open a parent-centered dialog |
| 1:02 | Swipe horizontally with three fingers, Ctrl-drag to another workspace and search the map |
| 1:21 | Save an activity, undo a move and restore a layout |
| 1:39 | Choose a window mode |
| 1:43 | Swap windows in Mosaic and see overflow move to a new workspace |
| 2:14 | Stack tabs, split columns, resize rows and swipe vertically in Scroll |
| 2:57 | Explore Canvas placement and the live map, then swipe, zoom, maximize and resize linked tabs |
| 4:24 | Change the wallpaper and add a panel |
| 4:37 | Configure defaults, gestures, displays, power and keybindings |
| 5:00 | Use the power menu, panel controls, notifications and shared lock |

</details>

## Install and start

Use **River 0.5.x** with Seatwave. River Classic
0.3.x cannot run Seatwave. The compositor must expose `river_window_manager_v1`
version 4 or later, `river_layer_shell_v1`, `river_xkb_bindings_v1` and
`river_input_manager_v1`. The screenshots come from a nested River 0.5.2
session on Arch Linux. A clean Debian 13 container passed the build, tests
and user installation. Ubuntu 26.04 resolved the package list in an APT
simulation. The Fedora list was checked against the package index. Full
desktop sessions on those three distributions are still untested.

Choose your distribution below. These instructions assume a working graphics
stack and a normal user account. Keep your existing desktop available for
the first test. The commands include Foot as a native Wayland terminal
and Thunar for desktop folders. You can keep another default file manager.

Run the following as your regular user on Arch, Fedora 44+,
Debian 13 or Ubuntu 26.04. Install Git and sudo first if needed.

```sh
git clone https://github.com/Mandarancio/seatwave.git
cd seatwave
./install.sh --print-deps
./install.sh --setup
```

Setup requests sudo for the distribution package manager, then builds,
tests and installs Seatwave under your home directory. On Arch this includes
a full system update. Review package conflicts before confirming. For a
manual installation, run `./install.sh --print-deps fedora` (or `arch`,
`debian`, `ubuntu`) and install the listed packages yourself, then follow
[Build and launch](#build-and-launch). Use Rust 1.85+ and system Python.

### Debian and Ubuntu

The APT list includes [GTK4 layer shell](https://packages.debian.org/trixie/introspection/gir1.2-gtk4layershell-1.0).
Enable Universe on Ubuntu. Install **River separately** on these releases.
Use an existing River 0.5.x with `RIVER_BIN`, or, if you already use Nix,
[build](https://nix.dev/manual/nix/stable/command-ref/new-cli/nix3-build)
the [River package](https://github.com/NixOS/nixpkgs/blob/nixos-unstable/pkgs/by-name/ri/river/package.nix)
after setup. The launcher detects this local link automatically.

```sh
nix --extra-experimental-features 'nix-command flakes' build \
  --out-link "$HOME/.local/lib/seatwave/river-package" github:NixOS/nixpkgs/nixos-unstable#river
~/.local/lib/seatwave/river-package/bin/river -version
```

Continue with step 3 of [Build and launch](#build-and-launch).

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

With rustup and a recent stable toolchain, omit `rust` from the manual list.

### Fedora

Use a DNF-based Fedora installation such as Fedora 44 or 45. Check the
[River package](https://packages.fedoraproject.org/pkgs/river/river/)
for your release. If DNF only offers an older version, update the repositories
or omit `river` from the DNF command and select a separate 0.5.x build with
`RIVER_BIN`. Fedora names the notification package
[SwayNotificationCenter](https://packages.fedoraproject.org/pkgs/SwayNotificationCenter/SwayNotificationCenter/)
and the layer-shell bindings ship with
[gtk4-layer-shell](https://packages.fedoraproject.org/pkgs/gtk4-layer-shell/gtk4-layer-shell/).

### Build and launch

1. Open a terminal in the Seatwave repository, beside
   `install.sh`. Use the system Python outside a virtual environment. Check
   the compositor and build tools.

   ```sh
   river -version
   cargo --version
   pkg-config --modversion wayland-client wayland-cursor xkbcommon json-c gtk+-3.0 pangocairo gio-unix-2.0 libinput libudev libsystemd
   ```

2. Run the tests and install as your regular user. The first Cargo build
   needs access to the dependencies in `river-seat-config/Cargo.lock`.

   ```sh
   make check
   make install
   ```

   The installer writes `~/.local/lib/seatwave/`, `~/.local/bin/seatwave`
   and six cursor themes under `~/.local/share/icons/`. It creates
   `~/.config/river/seats.conf` only if absent and keeps your River init.
   Re-run both commands after updating the source.

3. Save your work, log out of the graphical session and switch to a text
   console, for example with **Ctrl+Alt+F3**. Log in locally and run the
   launcher as the same user. Starting plain `river` uses its own init.

   ```sh
   ~/.local/bin/seatwave
   ```

   If the console has no user D-Bus session, use
   `dbus-run-session -- ~/.local/bin/seatwave`. To select a separate
   compositor, check its version and launch with
   `RIVER_BIN=/path/to/river ~/.local/bin/seatwave`.

4. On the bottom panel, click **Apps** to open Foot. Click the gear for
   **Settings → Seats**. Pair your devices, then log out and start Seatwave
   again to apply the assignments. **Apps → Log out → Log out**
   ends the shared session for everyone.

The optional **Super+Return** and **Super+D** bindings launch Ghostty and
Fuzzel. Use the Apps menu if those programs are absent.

### Upgrading from MPX River

Run `make install` as the same user. The launcher is now `~/.local/bin/seatwave`.
Existing River configuration, device pairings and shortcuts still work. The
installer keeps the old launcher and helper names available and copies saved
activities to the Seatwave state directory on the first upgrade. You can
update a custom River init to run `~/.local/lib/seatwave/river-init`.

## Run X11 apps

River runs legacy X11 programs through [Xwayland](https://man.archlinux.org/man/Xwayland.1).
Install the server and XTerm for a quick test. If River is running, log out
and restart Seatwave after installing the server.

**Arch Linux** uses [xorg-xwayland](https://archlinux.org/packages/extra/x86_64/xorg-xwayland/).

```sh
sudo pacman -S --needed xorg-xwayland xterm
```

**Fedora** uses [xorg-x11-server-Xwayland](https://packages.fedoraproject.org/pkgs/xorg-x11-server-Xwayland/xorg-x11-server-Xwayland/).

```sh
sudo dnf install xorg-x11-server-Xwayland xterm
```

On **Debian and Ubuntu**, install both packages with APT.

```sh
sudo apt-get install xwayland xterm
```

Open **Apps → Foot** inside Seatwave and run the following checks there. If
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

![XTerm receiving keyboard input through Xwayland on River](screenshots/x11.png)

For an app with both backends, try one of these per-process overrides,
replacing the example command with the installed executable. The app must
include the relevant [GTK X11 backend](https://docs.gtk.org/gtk3/x11.html)
or [Qt xcb plugin](https://doc.qt.io/qt-6/qpa.html).

```sh
GDK_BACKEND=x11 your-gtk-app
QT_QPA_PLATFORM=xcb your-qt-app
```

Keep these overrides local to the application. The Seatwave shell needs Wayland.
For simultaneous input, test each program with both seats. The XTerm check
verified one keyboard. Independent focus and numbered cursors in X11 apps
can vary. Prefer native Wayland clients for shared work.

If XTerm reports **Can't open display**, confirm you ran it inside Seatwave and
that the selected River build supports Xwayland. The installed launcher
uses River's default behavior. Remove [`-no-xwayland`](https://man.archlinux.org/man/extra/river/river.1.en)
from any custom preview wrapper and restart the session.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Missing desktop or unsupported protocol | Check the selected compositor with `"${RIVER_BIN:-river}" -version` and read the startup output on the console. Use the Seatwave launcher. |
| Missing GTK or Cairo imports | Run `python3 -c 'import gi, cairo'` with the distribution Python. Check the install commands for PyGObject, GTK 4.12+ and gtk4-layer-shell. |
| Hidden panels or missing gear | Right-click empty desktop space, choose **Seatwave Settings → Panels**, select the display and turn on **Visible**. Choose **Apply panels**. |
| Extra bars after upgrading | Check the selected display and **Shared defaults** in [Panels](#configure-panels). Customized layouts retain their bars. Remove any extra bar with the trash button and apply. |
| Missing panel glyphs | Install the Nerd Font package for your distribution and restart the session. |
| No display controls | Run `wlr-randr --json` inside Seatwave. The display editor needs JSON output. |
| Missing notifications | Run only one notification daemon. Seatwave starts `swaync` itself. |
| Input remains on seat D | Compare exact device names with [Pair devices](#pair-devices) and check `~/.cache/river-seat-config.log`. |

## Find and open apps

[▶ Search the launcher and open X11 apps](media/features/apps.mp4?raw=true) · 0:07

Press **Meta+A** or click **Apps** to open the launcher. Press **Meta+A**
again to close it. The shortcut also works with all panels hidden.
Choose a category or start typing to search all apps by name,
keyword or executable. Use the wheel or page buttons to browse. Click a result
or use the arrow keys and **Enter**. **Backspace** removes a character and
**Esc** closes the launcher. The badge in the search bar identifies the seat
whose keyboard controls it. Click the field with another pointer to take over.

Find **Seatwave Settings** under **System Tools** or search for `wm settings`.

![The Apps menu with All apps selected and Power next to Lock](screenshots/launcher.png)

## Command palette

Press **Meta+P** and type part of a window title, app, Settings page,
desktop action or activity name. Each seat has its own search and recent
selections. Use **↑** and **↓** to select a result, **Enter** to open it
and **Esc** to go back or close. Actions such as locking the session and
capturing every display ask for confirmation.

Try `= 2*(3+4)` for arithmetic. Press **Enter** to keep the result in
the search box. File search checks up to 256 visible entries directly
inside each of Home, Documents, Downloads and Desktop.

![Command palette with window, app and folder matches](screenshots/command-palette.png)

## Window history and saved activities

[▶ Save a layout, undo a move and restore an activity](media/features/activities.mp4?raw=true) · 0:18

Press **Meta+Ctrl+Z** to undo a move, resize, snap, workspace transfer
or grouping change. Each seat keeps up to 40 edits. Undo skips closed
windows and respects later edits by other seats. Search for **Reopen**
to launch the last closed app again if it has a matching desktop entry.
Relaunching an app cannot recover unsaved work.

1. Arrange your windows, open **Meta+P**, enter `save Design` and confirm.
   Saving under the same name replaces the previous activity.
2. Search for `Design` and select **Restore activity Design**. Review which
   apps are open, need launching or are unavailable, then confirm. This
   changes the desktop for all seats.
3. Restore **Before activity** to return to the previous layout. Extra
   apps stay open. **Before disconnect** holds the layout saved before a
   display was removed from a multi-display session.

Activities reuse open windows and can launch missing apps. They save
window titles, app IDs, geometry, groups, workspaces, display positions and
panel visibility under `$XDG_STATE_HOME/seatwave/activities` (normally
`~/.local/state/seatwave/activities`). The current window mode still
applies. Windows from missing displays move to available displays.
Display modes and scaling stay unchanged. Apps handle their own documents.

![Activity preview showing the saved windows and their availability](screenshots/activity-preview.png)

## Personalize the desktop

[▶ Change the wallpaper and animation settings](media/features/appearance.mp4?raw=true) · 0:07

Click the gear on the panel or right-click the background and choose
**Seatwave Settings**. The desktop menu also lets you open the Desktop folder,
show or hide desktop icons, change wallpaper, configure displays, switch
window modes and lock the screen.

![Seatwave desktop menu](screenshots/desktop-menu.png)

All seats share the desktop. Open **Appearance** to choose a colour preset
or a local image. **Fill screen** crops the image, **Fit image** keeps the
whole picture visible and **Stretch** fills the screen without cropping.
Choose [Tab accent color](screenshots/accent-picker.png) to set a custom color for tab strips, drop
previews and linked panel entries. **Follow wallpaper** returns to the
preset color. Use **Apply appearance** to save the wallpaper, tab accent
and desktop icon changes.
**Window decorations**, **Desktop animations**, **Animation speed** and **Workspaces** take effect
immediately. Choose a speed from 50% to 200%. The default is 100%.
Open **Animation effects** to control launch and minimize motion, layout
changes, overview transitions, swipe feedback and Canvas momentum separately.
The global switch overrides all five. Minimize and restore use the task button
when it is visible. Launches from Apps or a pinned icon use the pointer
position as their starting point. Dragging a window interrupts its transition.

Choose 1 to 9 workspaces (default 9). **1 (off)** hides workspace controls
and disables workspace shortcuts and gestures. Each display keeps an active
desktop. Reducing the count moves windows from removed workspaces onto a
remaining desktop.

![Appearance settings with a custom tab accent](screenshots/desktop.png)

### Default apps

[▶ Choose defaults and pin shortcuts](media/features/defaults.mp4?raw=true) · 0:06

Open **Settings → Default apps** or run `seatwave-settings --defaults`. Search
for an application, then choose **Apply defaults**. Only the categories
you change are saved. The page uses your account’s desktop associations
for web links and HTML, email links, calendars, folders, plain text, PDFs,
images, music and video. Hover over **Multiple apps** to see how individual
formats are currently assigned. Choosing an app sets all listed formats
in that row.

**Terminal** changes the Seatwave **Meta+Return** shortcut. Custom commands and
unbound shortcuts stay under **Edit config**. To make the clock follow
the calendar default, choose **System default** in **Panels**.

![Searching for a browser in Default apps](screenshots/default-apps.png)

### Shortcuts

Open **Shortcuts** and search for an application. Check **Panel** to pin it
or **Desktop** to add a shortcut. Use the arrows to reorder pinned apps,
then click **Save shortcuts**. Every **Pinned apps** widget uses this list.
Home, Trash, Settings and files in the XDG Desktop folder appear automatically
when desktop icons are visible.

![Shortcuts settings and pinned apps](screenshots/shortcuts.png)

Preferences live in `~/.config/river/desktop.json` or
`$XDG_CONFIG_HOME/river/desktop.json`. Wallpaper images stay in their
original location. **Settings → Appearance** accepts WebP images for the
desktop, Canvas and lock screen. If GTK cannot decode WebP, Pillow loads
the first frame. If the image disappears, the desktop uses the last
selected preset.

## Configure panels

[▶ Arrange widgets and add a second panel](media/features/panels.mp4?raw=true) · 0:07

Each display starts with **one bottom panel**. Right-click the gear or open
**Settings → Panels**. Every panel offers the same widgets and controls.

![Panel settings with the workspace switcher immediately after Apps and the clock at the far right](screenshots/panels.png)

| Default position | Widgets |
| --- | --- |
| Left | Applications menu, Workspace switcher, Pinned apps, Running windows |
| Right | System tray, Network, Bluetooth, Brightness, Volume, Battery, Notifications, Quick settings, Settings, Lock, Show desktop, Date and time |

The number after **Apps** is the active workspace. Left-click for the next
workspace, right-click for the previous one, or scroll in either direction.
The switcher skips workspaces visible on other displays. The monitor icon
next to the clock hides or restores windows on the current workspace.

Hover over the clock to see the month. Left-click to launch your calendar.
Right-click the clock, choose **Calendar app for all panels**, then click
**Apply panels**. The system default uses the handler for calendar files,
then GNOME Calendar if installed. If no app is available, clicking opens
Panels settings.

Click the speaker to adjust the volume or mute the default output. Click
outside the popup to dismiss it. Scroll over the speaker for 5% steps or
right-click for the full mixer.

![Volume slider and mute control above the bottom panel](screenshots/volume.png)

In **Settings → Panels**, scroll through the widget rows to choose which
percentages to show for volume and battery. You can also hide the Apps
label, show running windows as icons, and choose a date and time format.
These options apply to the selected panel. Click **Apply panels** to save.

The battery percentage is visible by default. A plug indicates external power, and a
lightning bolt indicates charging. Hover for the charge limit when reached.

Click the bell to open notification history or right-click for Do Not Disturb.
Seatwave starts SwayNC with its own theme. The notification center and popups
leave room for the tallest stack of panels on each edge across active displays.
This leaves your personal SwayNC configuration unchanged.

![Notification center with a Do Not Disturb switch and the bottom panel still visible](screenshots/notifications.png)

### Quick Settings

[▶ Adjust sound, brightness, Wi-Fi, Bluetooth and window modes](media/features/quick-settings.mp4?raw=true) · 0:18

Click the sliders icon to open **Quick Settings** on that display.
Right-click it for Seatwave Settings. On an existing panel, add **Quick settings**
under **Settings → Panels** and apply the panel layout.

The popup controls volume, output and microphone mute, backlight, Wi-Fi,
Bluetooth, night light, notification quiet mode, power profile and window mode.
It shows charge status, opens detailed settings and offers full-screen or
region screenshots. Press **Esc** or click outside to dismiss it.

Unavailable devices or services dim their controls. Audio uses `pactl`,
Wi-Fi uses `nmcli`, Bluetooth uses `bluetoothctl`, and quiet mode uses
`swaync-client`. Night light runs `gammastep` at 3700 K in a systemd user
service named `seatwave-night-light.service` and needs Wayland gamma control.
The detailed sound, network and Bluetooth links use `pavucontrol`,
`nm-connection-editor` and `blueman-manager`.

![Quick Settings above a bottom panel](screenshots/quick-settings.png)

Power profiles and window modes are selected directly inside Quick Settings.
Use **Settings → Panels** to add these widgets to an existing bar.

| Widget | Left click | Right click |
| --- | --- | --- |
| Network | Scan for Wi-Fi, connect or disconnect, toggle Wi-Fi or airplane mode | Network connection editor |
| Bluetooth | Scan, pair, connect, disconnect or toggle Bluetooth | Blueman Manager |
| Brightness | Adjust the backlight with a slider. Scroll on the icon for 5% steps. | Display settings |

For a secured Wi-Fi network, enter the password or leave it blank to reuse
a saved connection. Advanced network authentication and Bluetooth pairing
that requires an external agent may need the full device manager.
Airplane mode uses `rfkill` to block or unblock **all** radios, including
Bluetooth input devices. It requires permission to control the radios.

[Network](screenshots/network.png) · [Bluetooth](screenshots/bluetooth.png) · [Brightness](screenshots/brightness.png)
The device screenshots use simulated hardware.

### Add a second panel

To keep window controls at the bottom and move status widgets to the top,
use this layout.

1. Under **Display**, choose **Shared defaults** or a specific connector.
2. Select **Panel 1**. Keep **Applications menu**, **Workspace switcher** and **Running windows**
   on the left and **Show desktop** on the right. Set the other widgets to
   **Hidden**. Scroll down to see the full list.
3. Click **+ Add panel**. On **Panel 2**, choose **Top**. Place **Pinned
   apps** and **Settings** on the left, **Date and time** in the centre,
   and the tray, network, volume, battery, notifications and lock on the right.
4. Use the arrows beside each widget to change its order. Choose the height,
   clock format and whether running windows show titles. Click **Apply panels**
   to save all edited layouts and see the result immediately.

![Settings with a second panel at the top](screenshots/two-panels.png)

You can repeat a widget on several panels. Panels on the same edge stack
from the screen edge inward in numbered order. The arrows beside **+ Add
panel** change that order. The trash button removes the selected panel
when more than one exists. Turn off **Visible** to hide a panel and keep
its layout. If every panel is hidden, right-click empty desktop space and
choose **Seatwave Settings**.

### Display overrides and upgrades

Editing a specific display gives it its own layout. Changes to **Shared
defaults** then affect only displays without overrides. To return a display
to the shared layout, select its connector, click **Use defaults**, then
**Apply panels**.

JrWM draws every panel. Waybar is no longer required. On upgrade, the old
default pair becomes a single bottom panel. Customized layouts retain their
separate bars, and the former taskbar controls become ordinary widgets.

## Touchpad

[▶ Configure gestures and see horizontal and vertical swipes](media/features/touchpad.mp4?raw=true) · 0:12

Open **Settings → Touchpad** to adjust tap-to-click, natural scrolling,
pointer speed and typing protection. **Apply touchpad** saves the choices
to `~/.config/river/touchpad.conf` and applies them to connected touchpads.
The seat configurator reapplies them at login and when a touchpad connects.

![Touchpad settings with swipe and pinch controls](screenshots/touchpad.png)

- Swipe left with three fingers to advance a workspace, or right to go back.
- Swipe down or pinch to **Show desktop**. Swipe up or spread to **Hide
  desktop** and restore the windows that were visible. Previously minimized
  windows stay minimized.
- Configure left, right, up, down, pinch and spread independently. Each
  can change workspace, show or hide the desktop, open the window overview
  or canvas map, or do nothing. The canvas map requires **Settings → Window modes → Canvas**
  to be enabled.
  Choose three or four fingers for each gesture group, or turn it off.
  In Canvas, swipes pan the desktop and override the four directional actions.
  Two-finger pinch zooms the Canvas map while it is open.
  Applications that handle pinch themselves may respond at the same time.

Global gestures require read access to the touchpad device and use libinput
on the seat assigned in **Settings → Seats**. JrWM opens only devices marked
as touchpads and leaves gesture delivery to applications intact. River's
touchpad settings still work when direct device access is unavailable.

## Multi-seat desktop

[▶ Watch two people type, move windows and swap focus](media/features/multi-seat.mp4?raw=true) · 0:18

Follow the red **1** and green **2** beside the cursors. Each keyboard types
into the window with its matching seat badge.

![Seats 1 and 2 focused on Settings and Foot side by side, with matching badges on the shared bottom panel](screenshots/two-seats.png)

## Pair devices

[▶ Assign a keyboard and mouse to the same seat](media/features/pairing.mp4?raw=true) · 0:08

Configured seats without any attached input devices do not receive keyboard
focus or add a badge to a window. Their assignments remain available when
you reconnect the devices.

Open **Settings → Seats**. Give each mouse and its keyboard the same
number, save, then log out and back in. Unmapped devices stay on River's
default seat, marked **D**. The configurator matches exact device names.
Identically named devices share a mapping. Unplugging a mouse leaves its
keyboard assigned.

![Seats settings with the nested X11 keyboard and pointer assigned to seat 1 and an offline keyboard assigned to seat 2](screenshots/seats.png)

For manual setup, run `~/.local/lib/seatwave/river-seat-config --list` inside
River. Edit `~/.config/river/seats.conf` (or use `$XDG_CONFIG_HOME/river/`).
The file uses one assignment per line, from `seat-a` through `seat-f`.

```text
seat-a=Logitech Wireless Mouse
seat-a=Logitech Wireless Keyboard PID:4023
seat-b=KB150 KB & MS Mouse
seat-b=KB150 KB & MS
```

The cursor badge sits beside the visible pointer. Its colour matches the
window outline, title bar tint and badge in **Running windows**. When seats
share focus, the outline blends their colours and the widget shows each seat
number.
Applications that draw their own cursor can override the badge.

Floating windows have rounded frames and click-through shadows. Snapped and
maximized windows sit flush. Apps that request client-side decorations keep
their own header bar and controls. Drag that header to snap the window.

## Arrange displays

[▶ Position displays in Settings](media/features/displays.mp4?raw=true) · 0:03

Open **Settings → Displays**.
Select a connector in the list or click its rectangle. Set resolution, refresh,
rotation and scale, then drag the displays into position. **Row**, **Column** and
**Grid** arrange them automatically. Horizontal and vertical offsets use logical
pixels. Click **Refresh** after plugging in a monitor.

![Displays settings showing two virtual outputs arranged side by side](screenshots/displays.png)

**Try layout** checks for overlaps, keeps at least one display active and asks
River to test the changes. Choose **Keep and save** within 15 seconds or the
tool requests the previous layout. Closing the window during a trial also
reverts the changes. If a monitor disconnects during a trial, refresh the list.

The session restores confirmed layouts from `~/.config/river/outputs.json`
(or `$XDG_CONFIG_HOME/river/`) at login and when connectors change. Existing
`[x, y]` entries are supported. New connectors go to the right of known ones.
To reset a bad profile, rename that file before starting River.

## Power management

[▶ Configure sleep and battery settings, then open the power menu](media/features/power.mp4?raw=true) · 0:20

Open **Apps → Power** or click the power button beside the lock on the
default panel. Choose **Lock**, **Suspend**, **Hibernate**, **Log out**,
**Reboot** or **Shut down**. Log out, reboot and shutdown ask for confirmation
because they end the session for every seat. Use **Cancel** or **Esc** to
dismiss the dialog. Sleep options depend on system support.

[▶ Open the power menu from Apps or the panel](media/features/power-menu.mp4?raw=true) · 0:13

![Power dialog with six actions and Cancel selected](screenshots/power-menu.png)

Add or move **Power menu** under **Settings → Panels**. Right-click its
button to open **Settings → Power**. The **Active** label follows the hardware. Use the selector
to edit any setup in advance, then click **Apply power settings** to save
all three in `~/.config/river/power.json`.

| Automatic selection | Settings |
| --- | --- |
| Laptop | Separate plugged-in and battery settings for idle lock, sleep, lid close, brightness and power profile. |
| Laptop with external display | Independent plugged-in and battery settings while at least one external display is connected. |
| [Desktop PC](screenshots/power-desktop.png) | One set of lock, sleep, brightness and power profile settings, without lid or battery controls. |

![Power settings showing plugged-in and battery choices](screenshots/power.png)

Use **Sleep now** to suspend, hibernate or suspend then hibernate after
confirmation. Availability depends on systemd-logind and system sleep
configuration. The default locks after ten idle minutes, leaves automatic
sleep off and lets the system handle lid closure.

On laptops, choose a lid-close action for each power source. **External
screen only** turns off the built-in panel if another display is active.
Otherwise it locks the session. Opening the lid or unplugging the last
external screen restores the panel. Each laptop setup also has a lid-open
action to lock, restore the saved display layout, reapply energy settings
or do nothing. These actions run when the system is awake or resumes.
Firmware controls whether opening the lid wakes the computer.

![Battery charge limit, power profiles and brightness](screenshots/power-battery.png)

**Battery and profiles** offers a charge limit per supported battery and
laptop setup. **Unchanged** keeps the current hardware value, including
a limit set in another setup. Choose **100%** to allow a full charge.
The driver must expose a writable `charge_control_end_threshold`. The
session reapplies selected limits at login, on resume and when the setup
changes. Power profiles use `powerprofilesctl` and backlight brightness
uses `brightnessctl`. Both tools are optional.

### Low and critical battery

Under **Settings → Power → Battery alerts**, set two percentages and
choose an action for each one. The laptop and external-display setups have
independent settings. Click **Apply power settings** to save.

| Level | Default threshold | Default action |
| --- | --- | --- |
| Low | 20% | Switch to Power saver |
| Critical | 5% | Suspend |

The battery widget turns red at low charge, even with percentages hidden.
The darker critical warning and the tooltip distinguish the two levels.
Charging keeps the warning visible until the battery recovers. Automatic
actions run only while discharging in the active session. With multiple
batteries, the panel shows each pack and actions use their combined charge.

Choose **Status only** for a visual warning or **Notify only** for a
notification. Other choices include Power saver, Lock screen and supported
sleep modes. Waking at the same critical level does not trigger another
suspend. Plugging in resets both alerts and applies the plugged-in profile.
If that profile is **Unchanged**, Seatwave restores the previous profile when
it can and Power saver is still active.

![Battery alerts and the red panel indicator at a simulated 17%](screenshots/battery-alerts.png)

## Lock screen

[▶ Preview notifications and the shared lock screen](media/features/notifications.mp4?raw=true) · 0:06

Click the padlock or wait for the idle timeout set in **Power**. GTKlock shows
the signed-in username above a masked password field on a dimmed copy of
your wallpaper. Enter your password and press **Enter** or click **Unlock**
to return to the shared session.

Install `gtklock` for this layout. If GTKlock is unavailable, the desktop
falls back to Swaylock with its circular input indicator.

![Lock screen with a sample username, password field and Unlock button](screenshots/lock.png)

## Edit config

[▶ Edit keybindings in Settings](media/features/bindings.mp4?raw=true) · 0:04

Open **Settings → Edit config** to change shortcuts, the gap between tiles,
whether new windows float and how focus works. By default, changing keyboard
focus moves only that seat’s pointer to the focused window. Set
`pointer-follows-focus = false` to disable this. The separate
`focus-follows-pointer` setting controls focus on hover. The editor
starts with the current bindings. The first save creates
`~/.config/river/jrwm.conf` (or `$XDG_CONFIG_HOME/river/jrwm.conf`).

![Edit config page with shortcut definitions and Save config button](screenshots/config.png)

For example, replace `Meta+T = toggle-tile` with `Meta+Y = toggle-tile`,
or add `Meta+Escape = exec seatwave-lock`. Use **Save config** or **Ctrl+S**.
JrWM reloads the file for every seat. Invalid shortcuts and duplicate key
combinations show a line number and leave the working bindings in place.

Each line defines one binding or setting. Remove a shortcut line to unbind it.
Use XKB key names such as `Return`, `Print` or `XF86AudioMute`. The `exec`
action accepts a program and quoted arguments without shell expansion.
**Reload** discards unsaved edits. **Load defaults** puts the built-in
configuration in the editor for review before saving.

## Window shortcuts

Meta is the Super or Windows key. Shortcuts act on the window focused by your seat.

| Shortcut | Action |
| --- | --- |
| Meta+A | Open or close the Apps launcher. |
| Volume Up / Down | Adjust the default audio output in 5% steps. |
| Mute / Mic Mute | Toggle the default output or microphone independently. |
| Brightness Up / Down | Adjust the display backlight in 5% steps with `brightnessctl`. |
| Meta+P | Open the command palette. |
| Meta+G | Group aligned windows or leave a group. |
| Meta+Shift+G | Pause or resume a magnetic group. |
| Meta+Ctrl+G | Stack with the nearest eligible window or detach the current tab. |
| Meta+Tab / Meta+Shift+Tab | Select the next or previous tab in a stack. |
| Meta+Ctrl+Z | Undo a window layout change for this seat. |
| Meta+W | Search all open windows across workspaces and displays. |
| Meta+Z | Open the experimental canvas map or visit its centre. |
| Meta+Ctrl+Arrow | Pan the canvas by half a screen. |
| Meta+= / Meta+minus / Meta+0 | Zoom the Canvas desktop in, out or back to its original scale. |
| Alt+Tab / Alt+Shift+Tab | Cycle forward or backward through windows. |
| Meta+Ctrl+D / Meta+Shift+D | Show or hide the desktop. |
| Meta+1…9 / Meta+Shift+1…9 | Select a configured workspace or send the focused window there. |
| Meta+T | Toggle between tiled and floating. |
| Meta+Arrow | Focus a neighboring tiled, floating or maximized window on the current desktop. Adjacent tiles take priority. |
| Meta+Shift+Left / Right | Tile on the left or right. |
| Meta+Shift+Down | Tile across the bottom. |
| Meta+M or Meta+Shift+Up | Maximize or restore. |
| Meta+F | Enter or leave fullscreen. |
| Meta+Shift+Q | Ask the focused window to close. |
| Meta+Ctrl+M | Toggle monocle mode for tiled windows. |

Hold **Alt** and press **Tab** to preview windows on the current workspace,
including minimized windows. Release Alt to select or press Esc to cancel.
Each seat has its own recent window order.

![Window switcher with the selected window highlighted](screenshots/switcher.png)

If you already maintain a custom `jrwm.conf`, add any missing shortcuts
you want to use.

```ini
Meta+A = launcher
XF86AudioRaiseVolume = volume-up
XF86AudioLowerVolume = volume-down
XF86AudioMute = toggle-mute
XF86AudioMicMute = toggle-mic-mute
XF86MonBrightnessUp = brightness-up
XF86MonBrightnessDown = brightness-down
Meta+P = palette
Meta+Ctrl+Z = undo-layout
Meta+Ctrl+G = toggle-tab
Meta+Tab = tab-next
Meta+Shift+Tab = tab-previous
Meta+G = toggle-group
Meta+Shift+G = pause-group
Meta+W = overview
Meta+Z = canvas
Meta+Ctrl+Left = pan-left
Meta+Ctrl+Right = pan-right
Meta+Ctrl+Up = pan-up
Meta+Ctrl+Down = pan-down
Alt+Tab = switch-next
Alt+Shift+Tab = switch-previous
Meta+Ctrl+D = show-desktop
Meta+Shift+D = hide-desktop
```

## Standard mode

[▶ Place, tab, tile and group windows, then open a dialog](media/features/standard.mp4?raw=true) · 0:26

[![Windows forming a tab stack and switching tabs in Standard mode](media/features/standard.webp)](media/features/standard.mp4?raw=true)

In **Standard** mode, new floating windows open in the closest free space
to the launching seat’s cursor on its display. Existing windows stay in
place. The cursor position is captured before focus moves. If there is no
pointer, placement uses the center of the work area. If the requested size
won’t fit, JrWM tries a smaller usable size. When the display is full,
it chooses a position that reduces overlap.

In every window mode, dialogs open centered over the parent window identified
by the application. They float above the layout and can be moved afterwards.
Canvas pans if needed to show the dialog. Other modes keep it inside the work area.

[▶ Open a dialog over a tiled window](media/features/dialogs.mp4?raw=true) · 0:07

![A dialog centered over its parent in the right tile](screenshots/dialog-parent.png)

Press Meta+T on one window to fill the work area. Focus a second window
and press Meta+Shift+Left to put it on the left and move the first to the right.
Drag their shared border to resize both. Additional windows can stack on
the right, where dragging a horizontal border adjusts the rows. Untiling,
minimizing or closing a tile lets its neighbors fill the space.

On an empty desktop a side or bottom snap occupies half the work area,
and a corner snap occupies a quarter. As more tiles join, corners stack
in the corresponding column. A bottom tile spans both columns. Drag its
top border to resize the windows above it together.

![Corner tiles on the left, a right column and a full-width bottom tile](screenshots/tiling.png)

### Move a window to another workspace

[▶ Swipe between workspaces and Ctrl-drag a window to the edge](media/features/workspaces.mp4?raw=true) · 0:11

In **Standard** mode, hold **Ctrl** before dragging a Seatwave title bar.
Release at the right edge to send the window to the next workspace, or at
the left edge for the previous one. The hint shows the destination. The
first and last workspaces wrap around. Your current workspace stays visible.
Dragging a tab this way first detaches it. Pause linked movement for grouped
windows, or use **Meta+W** to move applications with their own title bars.

![Sending a window to workspace 2 at the right edge](screenshots/workspace-transfer.png)

## Window tabs

[▶ Stack windows, switch tabs and pull one free](media/features/tabs.mp4?raw=true) · 0:09

In **Standard** or **Canvas**, drag a floating window by its Seatwave title bar onto
another window’s title bar. Drop it when the [Release to add tab](screenshots/tab-drop.png)
hint appears above the destination or just below its title bar near the top
of the screen. Repeat with additional windows to make a stack of any size.
Each floating stack can also join a [magnetic group](#magnetic-snapping-and-grouping).

The selected tab curves into the accent line at both lower corners. It rises
above its neighbors when the stack floats. In the panel, one accent
line connects the stack’s entries and thickens under the selected tab.
Click any entry to select that tab, including when the stack is minimized.

![Four windows sharing one tab strip](screenshots/window-tabs.png)

- Click a tab, scroll over the strip or press **Meta+Tab** and **Meta+Shift+Tab**.
  When the strip fills, click the position counter to advance to the next tab.
- Drag the selected tab to move the stack. Resize a border or minimize to
  affect the whole stack. Closing a tab leaves the other applications open.
- **Meta+Ctrl+G** adds a floating window to the nearest eligible window or
  stack. This also works for apps that draw their own title bars.
- Hold **Ctrl** and drag any tab to [pull it out of the stack](screenshots/tab-detach.png).
  The tab stays attached until you pull it 20 pixels from the starting point.
  Release sooner to select it.
- You can also select a tab and press **Meta+Ctrl+G** or
  right-click the strip and choose **Detach tab**. The tab floats free
  while the others keep their position.
- **Meta+F** shows the selected app fullscreen. Press it again to return to
  the same tab and layout. Switching tabs also exits fullscreen.
- Maximizing, tiling and restoring keep the tabs together. A [tiled stack](screenshots/tiled-tabs.png)
  uses one slot. Tiled and maximized tabs sit inside the normal title bar.
  Dragging a stack shows edge previews and snaps to nearby windows.
- **Appearance → Animation effects → Layout changes** controls the motion
  when adding and detaching tabs.

## Magnetic snapping and grouping

[▶ Link windows and bring the group forward](media/features/grouping.mp4?raw=true) · 0:17

In **Standard** or **Canvas**, move a floating window close to a neighbor. A tint
previews the alignment with an 8 px gap. Adjust the 12 px capture distance
in **Settings → Window modes**, or set it to zero to disable snapping.

Press **Meta+G** or right-click the aligned title bar and choose **Group
with neighbor**. To add a third or subsequent window, align it with any
active member and press **Meta+G** on the new window. A link icon marks
each member. Drag any title bar to move the group. In Standard, dragging a
shared divider resizes both sides. In Canvas, the neighbors move with the edge.
Minimize or restore the group from any member. Focusing one member brings the others forward
and restores minimized members. The focused window stays on top, each
stack keeps its selected tab and other seats keep their keyboard focus.
Pause the group to focus its members independently.

A floating tab stack counts as one member. To link two stacks, align
their edges and press **Meta+G** on either selected tab. **Meta+Tab**
switches tabs only in the focused stack. Pausing or leaving the group
keeps each stack intact. Detaching a tab releases just that window.

![Two linked stacks with separate tab strips and link icons](screenshots/tab-groups.png)

- **Meta+Shift+G** pauses the group. Individual windows still snap to
  nearby edges. Press it again to restore the saved positions and sizes.
- **Meta+G** on a member removes that window. The other members stay
  together if at least two remain.

![Grouped editors with Pause group and Leave group in the title bar menu](screenshots/grouping.png)

Floating frames use a 15 px inner corner radius to match GTK4 apps using
libadwaita. The border follows the same curve. Tiled and maximized frames
keep square edges. [See the GTK4 frame](screenshots/gtk4-frame.png).

Choose **Settings → Appearance → Window decorations** to switch between
**Compact** (default), with a 32 px title bar and a coral Close button, and
**Adwaita (GNOME)**, with a 38 px title bar and round buttons. Both heights
include the top border. This updates open Seatwave title bars
and tab strips. Apps that draw their own title bars keep their own controls.

![Compact and Adwaita window controls](screenshots/window-controls.png)

## Window modes

[▶ Compare Standard, Mosaic, Scroll and Canvas](media/features/modes.mp4?raw=true) · 0:20

Choose **Settings → Window modes** or use Quick Settings to switch between
[Standard](#standard-mode), [Scroll](#experimental-scroll),
[Mosaic](#experimental-mosaic) and [Canvas](#experimental-canvas).

## Experimental Scroll

[▶ Navigate columns, stack tabs and split rows](media/features/scroll.mp4?raw=true) · 0:42

[![A tab stack and a split column in Scroll](media/features/scroll.webp)](media/features/scroll.mp4?raw=true)

Choose **Settings → Window modes → Scroll** or select **Scroll** in Quick
Settings. Each workspace has a horizontal strip of columns. New windows open
to the right of the focused column. Focus moves the strip just enough to bring
the window into view. Dialogs float above it.

**Split a column** by dragging a title bar into the top or bottom quarter of
another window’s contents. The preview marks the drop area. Drop in the
middle to swap positions. Drag a side border to resize the whole column or
a shared horizontal border to adjust the heights of two adjacent rows.

**Add a tab** by dropping a title bar onto another title bar. Each row has
its own tab stack. You can have more than two rows or tabs. Switching tabs
keeps the row in place.

| Action | Control |
| --- | --- |
| Focus the adjacent column | Meta+Left / Right or swipe right / left |
| Focus the previous or next row | Meta+Up / Down |
| Switch workspaces | Meta+Up / Down at the outer row, or swipe down / up |
| Join the column on the left (or right at the start of the strip) | Meta+T |
| Move a row into its own column on the right | Meta+T in a split column |
| Stack with the nearest window or detach the current tab | Meta+Ctrl+G |
| Switch tabs | Meta+Tab / Meta+Shift+Tab |
| Pull a tab out | Ctrl+drag the tab |

Scroll uses the swipe finger count in **Settings → Touchpad** and overrides
the directional actions while active. Set swipes to off to disable them.
With one workspace, vertical keys still navigate split rows. Return to
Standard to restore the previous window geometry.

![Scroll with two tabs above another window in the middle column](screenshots/scroll.png)

## Window overview

[▶ Explore workspace maps and find a window by name](media/features/overview.mp4?raw=true) · 0:08

Press **Meta+W** to see all windows, including minimized windows. Each card
shows a scaled live preview, application icon, title and workspace. Previews
use River’s per-window capture support without changing the display scale.
Only visible cards and workspace maps request frames, up to five times per second. If capture is
unavailable or the capture buffer budget is full, the card shows the app icon.
Closing the overview or locking the session releases its previews.

Type to search. Matching open windows appear first by title or application ID.
Installed apps follow, ranked by name and keywords as in the Apps menu.
Use the arrow keys and **Enter**, or click a result. Window cards focus the
existing window. Cards marked **Launch app** start the application.
Scroll or use **Page Up** and **Page Down** for more results.

Middle-click a window card to enlarge its preview
without resizing the window. **Space** does the same for the selected card
when the search is empty. **Esc** returns to the grid, then closes the overview.

Use the controls on a card to minimize, restore, maximize or close its window.
In Standard, Mosaic and Scroll, the bottom row maps each workspace’s layout.
The highlighted map is the current workspace. Scroll includes off-screen
columns. Hidden tabs and minimized windows remain available in the cards.
Small displays fall back to workspace numbers. Drag a card onto a map to
move it. Click a map to switch workspaces, or drag one map onto another
to reorder them. In Mosaic, drop
a card on **+** to use a new workspace. Canvas and single-workspace setups
hide the workspace row.

Visible windows move from their desktop positions into the grid and back
when you close the overview. Minimized windows and windows on other
workspaces fade in place. These transitions follow the desktop animation
toggle and speed settings.

![Overview of windows across workspaces](screenshots/overview.png)

![Overview search with an open Settings window and installed apps](screenshots/overview-search.png)

## Experimental Mosaic

[▶ Watch Mosaic place windows and create workspaces](media/features/mosaic.mp4?raw=true) · 0:31

[![New windows filling gaps in Mosaic](media/features/mosaic.webp)](media/features/mosaic.mp4?raw=true)

Choose **Settings → Window modes → Mosaic** to try automatic placement.
Select **Standard** to return to manual window management and your saved
workspace count. Canvas and Mosaic are separate modes.

Mosaic centres the first window at its preferred size. New windows fit
into open areas around it. For example, two smaller windows can stack
beside a larger one. Mosaic considers each app’s initial size, minimum
dimensions and any size you set by dragging a border. Windows grow back
when neighbours close or minimize.

![Settings and terminals in Mosaic](screenshots/mosaic.png)

Mosaic first checks for a usable gap that preserves the positions and
sizes of existing windows. It repacks the workspace if needed.
When a new window won’t fit, it opens on the next workspace with room.
Mosaic checks partially filled workspaces before creating a new one and
skips workspaces visible on other displays. Focus follows the new window.
**Meta+W** shows all workspaces. Mosaic keeps a spare workspace available
and removes unused ones, so workspace numbers can change.

![Overview showing Mosaic overflow across workspaces](screenshots/mosaic-overflow.png)

| Action | Control |
| --- | --- |
| Swap positions | Drag a window onto another window |
| Reserve a half or corner | Drag to a side, bottom edge or corner |
| Float a window or rejoin Mosaic | Meta+T |
| Maximize or restore | Meta+M |
| Toggle fullscreen | Meta+F |

Maximized and fullscreen windows get a workspace to themselves. Restoring
a window brings it back to its group. Dialogs float. Mosaic currently reserves
one manually snapped region per workspace. The remaining windows use the
space around it.

This implementation draws on the [GNOME window management proposal](https://blogs.gnome.org/tbernard/2023/07/26/rethinking-window-management/)
and [MosaicWM](https://github.com/CleoMenezesJr/MosaicWM).

## Experimental canvas

[▶ Explore the desktop, live map and linked windows](media/features/canvas.mp4?raw=true) · 1:27

[▶ Jump to edge dragging, three-finger panning, zoom, maximize and tab groups](media/features/canvas-actions.mp4?raw=true) · 0:38

[![Maximizing and restoring a window on the Canvas](media/features/canvas.webp)](media/features/canvas.mp4?raw=true)

Enable **Settings → Window modes → Canvas**. Turn **Show grid and snap windows**
off for [free placement](screenshots/canvas-free.png) and a clear background on the desktop and map. Turn it
back on to restore your **5 px** or **10 px** spacing. Canvas temporarily replaces
workspaces and tiling with **one canvas per display**. The workspace
switcher, workspace shortcuts, tiling commands and edge snapping turn off.
Your saved workspace count stays intact.

![Experimental canvas settings and controls](screenshots/canvas-settings.png)

New windows fill nearby gaps and spread out in all four directions around
the focused window. Canvas favors compact groups and positions that need
less panning. Existing windows keep their size and position on the canvas.

![Nine windows of different sizes arranged automatically around the first window](screenshots/canvas-growth.png)

Swipe with **three fingers** in any direction to move the canvas under your
fingers. Choose four fingers or disable swipes in **Settings → Touchpad**.

Drag a title bar to reposition a window. The window follows the pointer while the
canvas pans underneath it. Move closer to an edge or corner to pan faster.
Release to snap to the grid when enabled. At the edge, the viewport springs
back to leave room around the frame. Windows can overlap, both on the desktop and
on the map. Press **G** in the map to spread them apart again.

**Tabs and groups.** Drag a window onto a title bar or press **Meta+Ctrl+G**
to stack it with the nearest window. **Meta+Tab** switches tabs. Bring two
edges together and press **Meta+G** to link them. A tab stack moves as one
window. Drag a group on the desktop or map to move it together. **G** on
the map keeps linked windows in the same grid cell. **Meta+Shift+G** pauses
or restores a group. Standard and Canvas share the magnetic distance setting.

![A linked window beside a two-tab stack on the Canvas](screenshots/canvas-group.png)

**Resize and maximize.** Drag a border to move nearby windows along with
it. Each neighbor keeps its size and its gap from the moving edge. The
movement continues through the row or column until it reaches open space.
Dragging a corner can move both rows and columns. **Meta+M** resizes the window
to fill the usable screen, moving neighbors just as a border drag would.
It stays on the canvas when you pan or change focus. Press **Meta+M**
again to restore its previous size, or drag an edge to choose a new size.
Overlapping windows, paused neighbors and windows being moved by another
seat stay independent.

![Focus moved left to Notes while Drafts kept its expanded size](screenshots/canvas-maximize.png)

Use **Meta+Arrow** to focus the nearest window in that direction. The
viewport brings the entire frame into view with up to 32 px of space at
the edge. A screen-sized window fits flush when focused. Drag an empty
part of the wallpaper to pan directly, or use **Meta+Ctrl+Arrow** to
move half a screen at a time. Panning affects only that display. The light
dots track the canvas while the wallpaper moves more slowly behind them.
Desktop shortcuts stay in place.

Press **Meta+Z** to see a live map. The blue outline marks the current
display area. River supplies per-window previews when capture is available.
Minimized windows and windows without a usable capture show an [icon](screenshots/canvas-icons.png) and
title where space permits. Captures are released when no view needs them
or the session locks.

**[Experimental desktop zoom](screenshots/canvas-display-zoom.png).** Press **Meta+=** or **Meta+plus** to zoom
in, **Meta+minus** to zoom out and **Meta+0** to reset. With a custom
shortcut file, use **Meta+P** and search for “zoom”, or add these bindings
in **Settings → Edit config**.

```ini
Meta+equal = canvas-zoom-in
Meta+plus = canvas-zoom-in
Meta+minus = canvas-zoom-out
Meta+0 = canvas-zoom-reset
```

Seatwave uses `wlr-randr` to change the focused display’s scale temporarily
in 12.5% steps, from 75% to 150% of its starting scale. Everyone on that
display sees the change. The panel compensates for scaling. Applications
may redraw or adjust their size. Reset before editing display settings.
Leaving Canvas also restores the original scale.

[Map zoom](screenshots/canvas-zoom.png) stays independent of display scale.
Use it for continuous scrolling and pinch gestures.

![Canvas map with live previews of two terminals and Settings](screenshots/canvas.png)

| Map control | Action |
| --- | --- |
| Scroll, pinch or + / − | Zoom at the pointer or the centre of the map. |
| Drag a window | Move it freely or snap to the enabled grid. |
| Drag the background | Pan the desktop immediately. Middle-drag also works over a window. |
| Arrow keys | Explore the map before visiting its centre. |
| G | Spread floating windows into a grid without resizing them. |
| 0 | Fit the display area and all floating windows on the map. |
| Click a window | Focus and reveal it. |
| Click empty space | Centre the desktop there. |
| Enter or Meta+Z | Visit the centre of the map. |
| Esc or right-click | Close the map. Drags and grid arrangements are kept. |

Use **Meta+W** to find a window even if it is completely off-screen.
Turning the canvas off restores the previous workspace assignments and
tiling for windows that were already open. Windows opened on the canvas
stay on the active desktop. Tabs and groups split when their members
return to different workspaces. The canvas setting and grid size persist
across logins. Window positions last for the current session.

### Independent Canvas navigation on separate displays

In this prototype, each seat can open **Meta+P** on its own display and
choose **Claim Canvas display** to reserve keyboard navigation there.

To collaborate, the receiving seat chooses **Allow handoff and followers**.
Another seat with a claimed display can then choose **Send window to**
transfer its focused window, or **Follow** to link panning. Following
moves each view by the same distance and keeps its own windows visible.
Use **Stop following**, **Stop sharing Canvas** or **Release Canvas display**
to disconnect. Locking, disconnecting a display or leaving Canvas clears
the relevant claims.

River provides per-seat focus and a shared scene for window positions
and clipping. Seats on the same display still see one viewport. Background
dragging operates on the display and claims provide no privacy isolation.

![Claiming a Canvas display from the command palette](screenshots/canvas-seat.png)

## Screenshots

Press **Print Screen** to capture all displays. Use **Shift+Print Screen**
or **Meta+Shift+S** and drag to select a region. Press **Esc** to cancel.

The shortcut saves a PNG in the Screenshots folder under your configured
Pictures directory and copies it to your seat’s clipboard. The default
location is `~/Pictures/Screenshots`. From a terminal, run
`seatwave-screenshot full` or `seatwave-screenshot region`. An optional second
argument selects the clipboard seat, for example `seatwave-screenshot full seat-a`.

## Desktop transitions

Scroll and Canvas move the viewport as a unit when focus reveals a hidden
window. These transitions follow the layout animation toggle and speed.

Workspace switching slides the outgoing windows off the display while
the destination enters from the opposite edge. The panel stays in place.
A three-finger swipe moves both workspaces together. Releasing early or
canceling returns to the original workspace. In Scroll mode, swipe
vertically for workspaces and horizontally for windows.

![Two workspaces midway through a slide](screenshots/workspace-slide.png)

Turn transitions on or off in **Settings → Appearance → Desktop animations**.
Use **Animation effects** to select individual transitions. Swapped
windows slide to their new positions. Minimized windows move toward their
task buttons. Canvas background drags coast briefly on release.
At 100% speed, window transitions take 160 ms. Starting a drag gives the
pointer immediate control. Restoring from Show desktop also returns keyboard focus to
each seat’s previous window when it is still available.

## Mouse controls

| Gesture | Result |
| --- | --- |
| Click a window or task | Raise and focus it for your seat. Restore it if minimized. |
| Drag the title bar | Move the window, including between outputs. Drag a border or corner to resize. |
| Drop near a side, corner, top or bottom | Join the tiled layout at a side, corner or bottom edge. Drop at the top to maximize. |
| Double-click the title or click the square | Maximize or restore. The other buttons minimize and close. |
| Right-click a window frame or running task | Open the window menu beside the pointer. Hover a snap diagram to see its placement, or select a workspace number to move the window. |
| Right-click the background | Open the desktop menu. |
| Click Apps | Browse installed programs with the wheel or arrows. Click a number to change desktops. |
| Click the monitor icon in Show desktop | Hide visible windows or bring them back. |
| Click a tray icon | Left-click activates the app or opens its menu for menu-only icons. Right-click opens the app menu. |
| Click Home, Settings, network, audio or Lock | Open the corresponding tool. Right-click audio to open the full mixer. |

Use the arrow keys and **Enter** in the window menu. **Esc** or an outside
click dismisses it. Canvas hides the tiling and workspace controls.

![Window menu with a bottom-half snap preview](screenshots/window-menu.png)

On JrWM window frames, the cursor shows the resize direction at each edge
and corner. A pointing hand marks the minimize, maximize and close buttons.
Applications that draw their own title bars control the cursor there.

The desktop visible on an output is shared.
Two seats can drag different windows at once. The first drag owns that window
until release. New windows use the last interacting seat as a placement hint.

## Development and verification

Run `make` to build both native components or `make check` to run the C, Rust
and Python tests. Run `make install` as your normal user to install the full
desktop. The River compositor is a separate runtime dependency.

- `make -C jrwm check` builds the WM and tests geometry, stacked panels on two outputs, seat focus, dragging, app categories and search ranking.
- `cargo test --locked --manifest-path river-seat-config/Cargo.toml` tests device mapping.
- For a live check, snap two terminals to opposite halves and type into each
  from its own keyboard. Select one terminal with both pointers, verify both
  badges, then minimize it and restore it from **Running windows**.
- `session/appearance.py` loads panel layouts and migrates older preferences.
  `session/personalize.py` provides the editor. `seatwave-desktop` uses
  `session/panel_status.py` to publish layouts and live status data under
  `$XDG_RUNTIME_DIR/seatwave-panels/`. `jrwm/panels.c` watches for changes and
  reserves space for visible panels on each output.
- `jrwm/desktop.c` draws decorations and shell surfaces. `layout.c` manages focus
  and grabs. `geometry.c` computes logical screen rectangles. The default build
  uses `config-seatwave.c`. See `jrwm/CONTRIBUTING.md` before contributing upstream.
- `python3 session/test_launch.py` checks D-Bus fallback and duplicate launch prevention.
- `python3 session/test_cursors.py` checks badge placement, cursor pixels,
  hotspots and animation timing.
- `python3 session/test_displays.py` checks scaled and rotated layouts,
  compatibility with older profiles, validation and the display dry run.
- `python3 session/test_appearance.py` checks the default widgets, layout migration,
  display overrides, hidden panels, tray icons, volume and notification actions,
  and missing applications.

## Project origins

This repository preserves the River-specific history from the
`wayland-multipointer` project. The window manager is a fork of JrWM.
The [seat configurator](river-seat-config/README.md) is derived from
river-seat-configurator. See [LICENSE](LICENSE), [JrWM licensing](jrwm/LICENSE)
and the [component license texts](river-seat-config/LICENSES/) for details.
Keep the copyright and license notices in the Wayland protocol files.
