# Repository Guidelines

## Project structure

- `jrwm/` contains the C window manager. Window placement lives in `layout.c` and `geometry.c`. The launcher, decorations and pointer handling live in `desktop.c`. Edit `config-seatwave.c` for the default bindings.
- `river-seat-config/` contains the Rust seat configurator. Its compiled fallback reads `session/seats.conf` at build time.
- `session/` holds the GTK desktop, Settings, Waybar assets, cursor generator and startup scripts. Root PNGs illustrate the README.

## Build and test

Run commands from the repository root. See the README for build dependencies.

- `make` builds JrWM and the release seat configurator.
- `make check` runs the C, Rust and Python suites without installing the desktop.
- `make -C jrwm check` runs the window manager tests alone.
- `python3 session/test_appearance.py` checks panel preferences and display overrides.
- `./install.sh` installs under the current user’s home. Use a temporary home for installation tests.

## Style and verification

Follow existing C tab indentation and four-space Python indentation. Use snake_case names and format Rust with rustfmt. Edit protocol XML sources and let the build generate JrWM bindings. Keep the Python and C panel defaults consistent.

Add focused C tests in `jrwm/test_*.c`, Python unittest cases in `session/test_*.py` and Rust tests beside the implementation. For input changes, verify independent keyboard focus with two seats. Check panel geometry on two outputs after layout changes.

## Contributions

Use component-prefixed commit subjects such as `jrwm: preserve seat focus`. Describe behavior changes, linked issues and tests in pull requests. Include screenshots for visual changes. Read `jrwm/CONTRIBUTING.md` before proposing upstream work. Upstream JrWM excludes LLM-generated contributions.
