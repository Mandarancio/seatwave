# Pair keyboards and mice

A seat is a set of input devices with its own pointer and keyboard focus. A single seat can have more than one device of a given kind. Choose a different seat number for each participant.

1. Open **Settings → Seats** and connect the devices.
2. Assign one keyboard and its mouse to seat 1. Assign the second pair to seat 2.
3. Save, log out and start Seatwave again. Devices without an assignment use the default seat, marked **D**.
4. Open two terminals. Click a different terminal with each mouse and type into both. The colored badges tell you where each keyboard is typing.

![Seat assignments](https://raw.githubusercontent.com/Mandarancio/seatwave/main/screenshots/seats.png)

[Watch pairing](https://mandarancio.github.io/seatwave/media/features/pairing.mp4) · [Watch two seats exchange focus](https://mandarancio.github.io/seatwave/media/features/multi-seat.mp4)

## When a device disappears

Seatwave remembers the assignment of disconnected devices. Removing one mouse leaves its keyboard assigned. A seat with no devices stops receiving focus. The configurator matches exact device names, so two devices with identical names share a mapping.

To inspect the device list inside River, run `~/.local/lib/seatwave/river-seat-config --list`. Check `~/.config/river/seats.conf` and `~/.cache/river-seat-config.log` if a device still appears on D.

## Working together

**Alt+Tab** keeps a separate recent-window order per seat. **Meta+Ctrl+Z** undoes your own layout changes while respecting later changes by other seats. Locking, logging out and restoring an activity affect the whole session.

For independent views, use [Canvas on separate displays](https://github.com/Mandarancio/seatwave#independent-canvas-navigation-on-separate-displays). Seats sharing one display also share its viewport.

[Handbook](Home.md) · [Window modes](Window-modes.md)
