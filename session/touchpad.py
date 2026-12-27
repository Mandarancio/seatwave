"""Touchpad preferences shared by River's input helper and JrWM."""
import subprocess

from gi.repository import GLib, Gtk

import displays
from personalize import action, line, text

PATH = displays.CONFIG / "touchpad.conf"
DEFAULTS = {"tap": True, "natural-scroll": False, "disable-while-typing": True,
            "speed": 0, "swipe": 3, "pinch": 3, "reverse-swipe": False, "reverse-pinch": False}


def read():
    prefs = DEFAULTS.copy()
    config = GLib.KeyFile()
    try:
        config.load_from_file(str(PATH), GLib.KeyFileFlags.NONE)
    except GLib.Error:
        return prefs
    for key, default in DEFAULTS.items():
        get = config.get_boolean if isinstance(default, bool) else config.get_integer
        try:
            prefs[key] = get("Touchpad", key)
        except GLib.Error:
            continue
    for key in ("swipe", "pinch"):
        if prefs[key] not in (0, 3, 4):
            prefs[key] = DEFAULTS[key]
    return prefs


def write(prefs):
    config = GLib.KeyFile()
    for key, value in prefs.items():
        put = config.set_boolean if isinstance(value, bool) else config.set_integer
        put("Touchpad", key, value)
    displays.save_file(PATH, config.to_data()[0])


def page():
    prefs = read()
    page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
    rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
    page.append(Gtk.ScrolledWindow(child=rows, vexpand=True, hscrollbar_policy=Gtk.PolicyType.NEVER))

    def toggle(label, key):
        switch = Gtk.Switch(active=prefs[key], valign=Gtk.Align.CENTER)
        switch.connect("notify::active", lambda w, _: prefs.update({key: w.get_active()}))
        rows.append(line(text(label), switch))

    toggle("Tap to click", "tap")
    toggle("Natural scrolling", "natural-scroll")
    toggle("Disable while typing", "disable-while-typing")
    speed = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, -100, 100, 5)
    speed.set_size_request(230, -1)
    speed.add_mark(0, Gtk.PositionType.BOTTOM, None)
    speed.set_value(prefs["speed"])
    speed.connect("value-changed", lambda w: prefs.update(speed=int(w.get_value())))
    rows.append(line(text("Pointer speed"), speed))

    def gesture(label, key, directions):
        counts = (0, 3, 4)
        reverse = "reverse-" + key
        direction = Gtk.DropDown.new_from_strings(directions)
        direction.set_selected(int(prefs[reverse]))
        direction.connect("notify::selected", lambda w, _: prefs.update({reverse: bool(w.get_selected())}))
        fingers = Gtk.DropDown.new_from_strings(["Off", "3 fingers", "4 fingers"])
        fingers.set_selected(counts.index(prefs[key]))
        direction.set_sensitive(bool(prefs[key]))

        def change(widget, _):
            prefs[key] = counts[widget.get_selected()]
            direction.set_sensitive(bool(prefs[key]))

        fingers.connect("notify::selected", change)
        rows.append(line(text(label), fingers, direction))

    gesture("Workspace swipe", "swipe", ["Left for next", "Right for next"])
    gesture("Show desktop", "pinch", ["Pinch to show", "Spread to show"])
    status = text("Reverse the gesture to go back. Two-finger gestures stay available to apps.")
    status.add_css_class("hint")
    status.set_wrap(True)
    status.set_max_width_chars(45)

    def save():
        try:
            write(prefs)
        except OSError as error:
            status.set_label(str(error))
            return
        try:
            result = subprocess.run(["river-seat-config", "--touchpad"], capture_output=True,
                                    text=True, timeout=4, check=True)
            if result.stdout.strip() == "0":
                status.set_label("Saved. No supported touchpad is connected.")
            elif result.stderr:
                status.set_label("Saved. Some options are unsupported by the device.")
            else:
                status.set_label("Touchpad settings applied.")
        except (OSError, subprocess.SubprocessError):
            status.set_label("Saved. Could not apply the device settings until the next login.")

    apply = action("Apply touchpad", save)
    apply.add_css_class("suggested-action")
    page.append(line(status, apply))
    return page
