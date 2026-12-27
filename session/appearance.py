"""Shared desktop preferences and Waybar configuration."""
from copy import deepcopy
import json
import os
from pathlib import Path
import shlex

from gi.repository import Gio, GLib, Gtk, Gdk
from displays import CONFIG, save_file

try:
    from gi.repository import GioUnix
except ImportError:
    GioUnix = Gio

BASE = Path(__file__).resolve().parent
PREFS = CONFIG / "desktop.json"
WIDGETS = {
    "pins": "Pinned apps", "clock": "Date and time", "tray": "System tray",
    "network": "Network", "pulseaudio": "Volume", "battery": "Battery",
    "custom/notifications": "Notifications", "custom/lock": "Lock",
    "custom/settings": "Settings",
}
DEFAULTS = {
    "left": ["pins", "custom/settings"], "center": ["clock"],
    "right": ["tray", "network", "pulseaudio", "battery", "custom/notifications", "custom/lock"],
    "height": 42, "position": "top", "clock12": False,
    "icons": True, "wallpaper": os.getenv("MPX_WALLPAPER", ""), "fit": "cover",
    "accent": "Ocean", "shortcuts": [],
}
PALETTES = {
    "Ocean": ("#091631", "#1555a5", "#53e6dc"),
    "Iris": ("#171434", "#6839b2", "#ff9cb8"),
    "Forest": ("#051f28", "#09766f", "#c5e87d"),
}
SIDES = ("left", "center", "right")


def app_info(app_id):
    # GIO raises TypeError for missing desktop files, e.g. after uninstall.
    try:
        return GioUnix.DesktopAppInfo.new(app_id)
    except TypeError:
        return None


def read():
    result = deepcopy(DEFAULTS)
    result["pins"] = [app for app in ("org.kde.dolphin.desktop", "firefox.desktop",
                                      "com.mitchellh.ghostty.desktop")
                      if app_info(app)]
    if PREFS.exists():
        result.update(json.loads(PREFS.read_text()))
    return result


def update(**changes):
    prefs = read()
    prefs.update(changes)
    save_file(PREFS, json.dumps(prefs, indent=2) + "\n")


def icon(app):
    return app.get_icon() or Gio.ThemedIcon.new("application-x-executable")


def panel(prefs):
    config = json.loads((BASE / "waybar.jsonc").read_text())
    config.update(position=prefs["position"], height=prefs["height"])
    if prefs["clock12"]:
        config["clock"]["format"] = "{:%a, %b %d   %I:%M %p}"
    for side in SIDES:
        items = []
        for key in prefs[side]:
            if key == "pins":
                for i, app_id in enumerate(prefs["pins"]):
                    app = app_info(app_id)
                    if not app:
                        continue
                    size = prefs["height"] - 16
                    theme = Gtk.IconTheme.get_for_display(Gdk.Display.get_default())
                    paintable = theme.lookup_by_gicon(icon(app), size, 1, Gtk.TextDirection.NONE,
                                                      Gtk.IconLookupFlags.FORCE_REGULAR)
                    file = paintable.get_file()
                    module = f"image#pin{i}"
                    if file and file.get_path():
                        config[module] = {"path": file.get_path(), "size": size}
                    else:
                        module = f"custom/pin{i}"
                        config[module] = {"format": GLib.markup_escape_text(app.get_display_name())}
                    config[module]["on-click"] = "mpx-launch " + shlex.quote(app.get_filename())
                    config[module]["on-click-right"] = "mpx-settings --panel"
                    items.append(module)
            elif key in WIDGETS:
                items.append(key)
        config["modules-" + side] = items
    return config


TASKBAR = {"position": "bottom", "height": 44, "enabled": True, "apps": True,
           "tasks": True, "desktop": True, "compact": False, "reverse": False}
BAR_KEYS = (*SIDES, "height", "position", "clock12")


def profiles(prefs):
    """Import the original single Waybar layout until the first panel edit."""
    defaults = {"taskbar": TASKBAR, "bars": [{key: prefs[key] for key in BAR_KEYS}]}
    return deepcopy({"*": defaults, **prefs.get("panel_profiles", {})})


def profile(layouts, connector):
    return layouts.get(connector, layouts["*"])


def margins(layout):
    edges = {"top": 0, "bottom": 0}
    for item in [layout["taskbar"], *layout["bars"]]:
        if item.get("enabled", True):
            edges[item["position"]] += item["height"]
    return edges["top"], edges["bottom"]


def panels(prefs, connectors):
    layouts = profiles(prefs)
    result = []
    for connector in connectors:
        for i, bar in enumerate(profile(layouts, connector)["bars"]):
            if bar.get("enabled", True):
                config = panel(dict(prefs, **bar))
                config.update(output=connector, name=f"widgets-{i}")
                result.append(config)
    return result
