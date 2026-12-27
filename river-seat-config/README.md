# River seat configurator

This fork of [river-seat-configurator](https://github.com/riverwm/river-seat-configurator)
assigns named devices to shared mouse and keyboard seats on River. Run with
`--list` to print device names without changing assignments or input settings. The configurator
applies tap-to-click, scrolling, typing protection and pointer speed from
`river/touchpad.conf` to tap-capable devices at startup and on hotplug.
Run with `--touchpad` to apply saved settings once without reassigning devices.
Run with `--tap-only` to enable tapping once without changing device assignments.

See the [desktop guide](../README.md#pair-devices) for setup and configuration.
The compiled fallback mapping comes from `../session/seats.conf`.

## License

GPLv3+
