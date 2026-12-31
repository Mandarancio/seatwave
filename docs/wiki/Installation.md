# Install and start Seatwave

Use **River 0.5.x**. River Classic lacks the window management protocol Seatwave uses. Keep your current desktop available for the first test.

## Install

Choose the instructions for your distribution before running setup.

| Distribution | Preparation |
| --- | --- |
| [Arch Linux](https://github.com/Mandarancio/seatwave#arch-linux) | Setup performs a full system update. Check package conflicts if you have River Classic. |
| [Fedora 44+](https://github.com/Mandarancio/seatwave#fedora) | Check the version of River offered by DNF. |
| [Debian 13 and Ubuntu 26.04](https://github.com/Mandarancio/seatwave#debian-and-ubuntu) | Install River separately. On Ubuntu, enable Universe. |

With Git and sudo installed, run as your regular user. Review the dependency list before proceeding with the last command.

```sh
git clone https://github.com/Mandarancio/seatwave.git
cd seatwave
./install.sh --print-deps
./install.sh --setup
```

Setup requests sudo for the package manager. It builds, tests and installs Seatwave under `~/.local`. Your existing River init and seat assignments are preserved.

## Start a session

Save your work, log out, switch to a text console with **Ctrl+Alt+F3** and log in as the same user.

```sh
~/.local/bin/seatwave
```

If there is no user D-Bus session, use `dbus-run-session -- ~/.local/bin/seatwave`. To select a separate River build, set `RIVER_BIN=/path/to/river` before the command.

Press **Meta+A** to launch a terminal. [Pair your devices](Seats.md) when you are ready for a second seat. **Apps → Power → Log out** ends the session for everyone after confirmation.

## Updates and X11

From the checkout, run `git pull --ff-only`, `make check` and `make install`, then restart the session. For older apps, [install Xwayland and test with XTerm](https://github.com/Mandarancio/seatwave#run-x11-apps).

[Handbook](Home.md) · [Troubleshooting](Troubleshooting.md)
