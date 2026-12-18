# River multi-seat desktop

A two-seat desktop setup on top of [River](https://riverwm.org/), so that two
mouse/keyboard pairs drive the same machine with independent cursors,
independent keyboard focus, and distinguishable window borders.

This folder is the reference build: everything here is what is installed on
the workstation, tracked so changes can be reviewed and reverted.

## Layout

| Path | What it is |
| --- | --- |
| `jrwm/` | Fork of [jrwm](https://github.com/jpco/jrwm), the window manager. GPL-3 (see `jrwm/LICENSE`). |
| `river-seat-config/` | Fork of [river-seat-configurator](https://github.com/riverwm/river-seat-configurator) that assigns each physical seat a name. MPL-2 (see `river-seat-config/LICENSES`). |
| `session/river-init` | The River session startup script. |
| `session/river-outputs` | Applies the fixed monitor layout via `wlr-output-management`. |
| `session/outputs.json` | The fixed monitor layout. |
| `session/make-seat-cursors` | Generates one recoloured Xcursor theme per seat. |
| `session/fuzzel.ini` | Launcher appearance. |

## The forked window manager

Upstream jrwm draws one border colour and lets a single seat own focus.
The changes here are:

* **Per-seat keyboard focus.** `Seat->focused_window` records the window each
  seat's keyboard is on; `seat_window()` resolves it with a fallback to
  `Space->focused`, so an untouched seat still behaves sanely.
* **Per-seat border colour.** `seat_colors[]` in `config-mpx.c`, indexed by
  seat position. Red for seat 1, green for seat 2. The `default` seat gets
  index −1 (no per-seat colour, no cursor theme) so the built-in keyboard
  keeps working.
* **Shared focus in white.** When two seats *explicitly* focus the same window
  (`focused_window == window` on both sides) the border turns white, and back
  again as soon as either seat moves to a different window. The `seat_window()`
  fallback to `space->focused` is kept for keyboard-focus safety but does not
  trigger the white border.
* **Per-seat cursor theme.** `manage_seat_focus()` sends
  `river_seat_v1.set_xcursor_theme()` once per seat so the two pointers can
  be told apart.
* **Machine-specific config.** `config-mpx.c` (a copy of `config.c` with the
  host's keybindings, terminal and launcher) is built with
  `make CONFIG=config-mpx.c`.
* **4 px gap** between tiled windows (`tiled_margin`).

## Session scripts

`session/river-init` starts, in order:

1. `make-seat-cursors` — regenerate the per-seat cursor themes (idempotent,
   cheap, safe to run every login).
2. `jrwm` — the window manager.
3. `river-seat-config` — name the seats from device identity.
4. `river-outputs` — pin the monitor layout.
5. `waybar` — the bar.

`make-seat-cursors` recolours the system arrow cursor for each seat and writes
`~/.local/share/icons/mpx-seat-N/`. `river-outputs` reads
`~/.config/river/outputs.json` and re-applies it whenever an output is added
or removed.

## Installation

Everything installs under `~/.local`; no root access is involved.

```sh
# window manager
cd jrwm
H=$(find /var/lib/flatpak/runtime/org.freedesktop.Sdk -path '*/include/xkbcommon/xkbcommon.h' | head -1)
INC=$(dirname "$(dirname "$H")")
make clean
make CONFIG=config-mpx.c \
     CFLAGS="-std=gnu99 -O2 -Wall -D_GNU_SOURCE -D_POSIX_C_SOURCE=200809L -I. -Iprotocol -I$INC" \
     LDFLAGS="-lwayland-client -l:libxkbcommon.so.0"
install -m755 jrwm ~/.local/bin/jrwm
```

`river-seat-config` builds with `cargo build --release`. The session scripts
are plain files copied to `~/.local/bin` and `~/.config/river/`; `river-outputs`
needs `pywayland` (≥ 0.4.19) in a Python virtualenv, and its shebang points at
that venv's interpreter. The `wlr_output_management_unstable_v1` protocol module
must be regenerated from the v4 XML (`wayland-protocols-wlr` 0.3.12) using
`python -m pywayland.scanner`; pywayland 0.4.17 cannot decode `new_id` arguments
in received events, which breaks the `head` event.

## Limitations

* River only lets a window manager set a cursor *theme name* per seat, not a
  per-seat cursor surface, so the two pointers differ only in colour.
* `river_seat_v1` has no `set_position`; the monitor layout has to be applied
  by the compositor-side `wlr-output-management` client.