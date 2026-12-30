"""Touchpad preferences shared by River's input helper and JrWM."""
import subprocess

from gi.repository import GLib, Gtk

import displays
from personalize import action, line, text

PATH = displays.CONFIG / "touchpad.conf"
ACTIONS = {"off": "Off", "next": "Next workspace", "previous": "Previous workspace",
           "show": "Show desktop", "hide": "Hide desktop",
           "overview": "Window overview", "canvas": "Canvas map"}
DIRECTIONS = {"swipe-left": "Swipe left", "swipe-right": "Swipe right",
              "swipe-up": "Swipe up", "swipe-down": "Swipe down",
              "pinch-in": "Pinch", "pinch-out": "Spread"}
DEFAULTS = {"tap": True, "natural-scroll": False, "disable-while-typing": True,
            "speed": 0, "swipe": 3, "pinch": 3, "swipe-left": "next", "swipe-right": "previous",
            "swipe-up": "hide", "swipe-down": "show", "pinch-in": "show", "pinch-out": "hide"}


def read():
    prefs = DEFAULTS.copy()
    config = GLib.KeyFile()
    try:
        config.load_from_file(str(PATH), GLib.KeyFileFlags.NONE)
    except GLib.Error:
        return prefs
    for old, a, b in (("reverse-swipe", "swipe-left", "swipe-right"),
                      ("reverse-pinch", "pinch-in", "pinch-out")):
        try:
            if config.get_boolean("Touchpad", old):
                prefs[a], prefs[b] = prefs[b], prefs[a]
        except GLib.Error:
            pass
    for key, default in DEFAULTS.items():
        get = config.get_boolean if isinstance(default, bool) else config.get_integer
        try:
            if key in DIRECTIONS:
                value = config.get_string("Touchpad", key)
                if value in ACTIONS:
                    prefs[key] = value
            else:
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
        if key in DIRECTIONS:
            put = config.set_string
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

    def gesture(label, key):
        counts = (0, 3, 4)
        fingers = Gtk.DropDown.new_from_strings(["Off", "3 fingers", "4 fingers"])
        fingers.set_selected(counts.index(prefs[key]))
        rows.append(line(text(label), fingers))
        choices = []
        for name, title in DIRECTIONS.items():
            if not name.startswith(key + "-"):
                continue
            choice = Gtk.DropDown.new_from_strings(list(ACTIONS.values()))
            choice.set_selected(list(ACTIONS).index(prefs[name]))
            choice.connect("notify::selected", lambda w, _, n=name:
                           prefs.update({n: list(ACTIONS)[w.get_selected()]}))
            row = line(text(title), choice)
            row.set_margin_start(20)
            rows.append(row)
            choices.append(row)

        def change(widget, _):
            prefs[key] = counts[widget.get_selected()]
            for row in choices:
                row.set_sensitive(bool(prefs[key]))

        fingers.connect("notify::selected", change)
        change(fingers, None)

    gesture("Swipes", "swipe")
    gesture("Pinch and spread", "pinch")
    status = text("In Canvas, swipes pan the desktop in any direction. "
                  "Hide desktop brings back the windows hidden by Show desktop.")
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
