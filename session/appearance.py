"""Shared desktop preferences and panel layouts."""
from copy import deepcopy
import json
import os
import re
from pathlib import Path

import gi
from gi.repository import Gio
from displays import CONFIG, save_file

# Load the legacy type first where both typelibs export DesktopAppInfo.
# Older PyGObject otherwise exposes GioUnix instance methods as static functions.
if gi.version_info < (3, 52) and hasattr(Gio, "DesktopAppInfo"):
    GioUnix = Gio
else:
    from gi.repository import GioUnix

BASE = Path(__file__).resolve().parent
PREFS = CONFIG / "desktop.json"
WIDGETS = {
    "apps": "Applications menu", "workspace": "Workspace switcher",
    "tasks": "Running windows", "desktop": "Show desktop",
    "pins": "Pinned apps", "clock": "Date and time", "tray": "System tray",
    "brightness": "Brightness", "bluetooth": "Bluetooth",
    "network": "Network", "pulseaudio": "Volume", "battery": "Battery",
    "custom/notifications": "Notifications", "custom/lock": "Lock",
    "custom/power": "Power menu", "custom/settings": "Settings", "quick": "Quick settings",
}
LEGACY_BAR = {
    "left": ["pins", "custom/settings"], "center": ["clock"],
    "right": ["tray", "network", "pulseaudio", "battery", "custom/notifications", "custom/lock"],
    "height": 42, "position": "top", "clock12": False,
}
DEFAULT_BAR = {
    "left": ["apps", "workspace", "pins", "tasks"], "center": [],
    "right": ["tray", "network", "bluetooth", "brightness", "pulseaudio", "battery", "custom/notifications",
              "quick", "custom/settings", "custom/lock", "custom/power", "desktop", "clock"],
    "height": 44, "position": "bottom", "clock12": False, "compact": False,
}
DEFAULTS = {
    "icons": True, "animations": True, "animation_speed": 100, "workspaces": 9,
    "scroll": False, "magnet_distance": 12,
    "effects": {"windows": True, "layout": True, "overview": True, "swipe": True, "momentum": True},
    "mosaic": False, "canvas": False, "canvas_grid": 10, "canvas_grid_enabled": True,
    "wallpaper": os.getenv("SEATWAVE_WALLPAPER", os.getenv("MPX_WALLPAPER", "")), "fit": "cover",
    "decoration_style": "compact",
    "accent": "Ocean", "accent_color": "", "shortcuts": [], "calendar_app": "",
}
DECORATION_STYLES = ("compact", "adwaita")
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


def highlight(palette, custom=""):
    return custom or PALETTES.get(palette, PALETTES["Ocean"])[-1]


def read():
    result = deepcopy(DEFAULTS)
    result["pins"] = [app for app in ("org.kde.dolphin.desktop", "firefox.desktop",
                                      "com.mitchellh.ghostty.desktop")
                      if app_info(app)]
    if PREFS.exists():
        result.update(json.loads(PREFS.read_text()))
    if not re.fullmatch(r"#[a-fA-F0-9]{6}", str(result["accent_color"])):
        result["accent_color"] = ""
    if result["decoration_style"] not in DECORATION_STYLES:
        result["decoration_style"] = DEFAULTS["decoration_style"]
    count = result["workspaces"]
    if type(count) is not int or not 1 <= count <= 9:
        result["workspaces"] = 9
    if result["canvas"]:
        result["mosaic"] = False
    if result["canvas"] or result["mosaic"]:
        result["scroll"] = False
    if type(result["magnet_distance"]) is not int or not 0 <= result["magnet_distance"] <= 40:
        result["magnet_distance"] = 12
    if not isinstance(result["effects"], dict):
        result["effects"] = {}
    result["effects"] = {key: bool(result["effects"].get(key, True)) for key in DEFAULTS["effects"]}
    return result


def update(**changes):
    prefs = read()
    if "panel_profiles" in changes:
        changes["power_widget_configured"] = True
        for key in LEGACY_BAR:
            prefs.pop(key, None)
    if changes.get("scroll"):
        changes.update(canvas=False, mosaic=False)
    elif changes.get("mosaic") or changes.get("canvas"):
        changes["scroll"] = False
    if changes.get("mosaic"):
        changes["canvas"] = False
    elif changes.get("canvas"):
        changes["mosaic"] = False
    prefs.update(changes)
    save_file(PREFS, json.dumps(prefs, indent=2) + "\n")


def icon(app):
    return app.get_icon() or Gio.ThemedIcon.new("application-x-executable")


def profiles(prefs):
    """Preserve customized layouts, folding untouched legacy defaults into one bar."""
    layouts = deepcopy(prefs.get("panel_profiles", {}))
    if "*" not in layouts:
        original = {key: prefs.get(key, value) for key, value in LEGACY_BAR.items()}
        layouts["*"] = {"taskbar": {}, "bars": [deepcopy(original)]}
    for layout in layouts.values():
        if not layout.get("bars") and "taskbar" not in layout:
            layout["bars"] = [dict(deepcopy(DEFAULT_BAR), enabled=False)]
        task = layout.pop("taskbar", None)
        if task is None:
            # Upgrade only the two previous stock bar layouts. Once the user
            # saves a layout, respect removal of the power button.
            if not prefs.get("power_widget_configured") and len(layout["bars"]) == 1:
                bar = layout["bars"][0]
                for omitted in ({"custom/power"}, {"custom/power", "custom/settings"}):
                    right = [key for key in DEFAULT_BAR["right"] if key not in omitted]
                    if bar == dict(DEFAULT_BAR, right=right):
                        bar["right"].insert(right.index("custom/lock")+1, "custom/power")
                        break
            continue
        left = ["apps"] if task.get("apps", True) else []
        right = ["desktop"] if task.get("desktop", True) else []
        if task.get("reverse"):
            left, right = right, left
        bar = dict(left=left, center=[], right=right, clock12=False,
                   position=task.get("position", "bottom"), height=task.get("height", 44),
                   enabled=task.get("enabled", True), compact=task.get("compact", False))
        if task.get("tasks", True):
            left.append("tasks")
        bars = layout["bars"]
        if (bar == dict(left=["apps", "tasks"], center=[], right=["desktop"], clock12=False,
                        position="bottom", height=44, enabled=True, compact=False)
                and len(bars) == 1 and dict(LEGACY_BAR, enabled=True) == {"enabled": True, **bars[0]}):
            layout["bars"] = [deepcopy(DEFAULT_BAR)]
        else:
            bars.append(bar)
    return layouts


def profile(layouts, connector):
    return layouts.get(connector, layouts["*"])


def margins(layout):
    edges = {"top": 0, "bottom": 0}
    for item in layout["bars"]:
        if item.get("enabled", True):
            edges[item["position"]] += item["height"]
    return edges["top"], edges["bottom"]
