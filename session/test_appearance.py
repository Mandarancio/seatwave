"""Desktop settings persistence and panel generation without a live compositor."""
import base64
import json
from copy import deepcopy
from datetime import datetime
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
import appearance
import panel_status
import notifications
import wallpaper
import touchpad


class TestAppearance(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        mock = patch.object(appearance, "PREFS", Path(directory.name) / "desktop.json")
        mock.start()
        self.addCleanup(mock.stop)

    def test_window_modes_and_effects(self):
        appearance.update(scroll=True, effects={"momentum": False}, magnet_distance=7)
        prefs = appearance.read()
        self.assertTrue(prefs["scroll"])
        self.assertFalse(prefs["effects"]["momentum"])
        self.assertTrue(prefs["effects"]["layout"])
        self.assertEqual(prefs["magnet_distance"], 7)
        appearance.update(canvas=True)
        self.assertFalse(appearance.read()["scroll"])
        appearance.update(scroll=True)
        self.assertFalse(appearance.read()["canvas"])
        appearance.update(mosaic=True, magnet_distance=-1)
        self.assertFalse(appearance.read()["scroll"])
        self.assertEqual(appearance.read()["magnet_distance"], 12)

    def test_quick_settings_widget(self):
        item, = panel_status.sample({"quick"})["quick"]
        self.assertEqual(item["click"], ["seatwave-quick"])
        self.assertEqual(item["right"], ["seatwave-settings"])

    def test_independent_pages(self):
        appearance.update(wallpaper="/tmp/My wallpaper.jpg", fit="contain", icons=False)
        appearance.update(position="bottom", shortcuts=["foot.desktop"])
        saved = appearance.read()
        self.assertEqual(saved["wallpaper"], "/tmp/My wallpaper.jpg")
        self.assertFalse(saved["icons"])
        self.assertEqual(saved["position"], "bottom")
        self.assertEqual(saved["shortcuts"], ["foot.desktop"])

    def test_default_bottom_panel_has_all_widgets(self):
        for prefs in (appearance.read(), appearance.LEGACY_BAR):
            layout = appearance.profiles(prefs)["*"]
            self.assertEqual(len(layout["bars"]), 1)
            self.assertEqual(appearance.margins(layout), (0, 44))
            bar = layout["bars"][0]
            self.assertEqual(bar["left"][:2], ["apps", "workspace"])
            self.assertEqual(bar["right"][-1], "clock")
            widgets = [key for side in appearance.SIDES for key in bar[side]]
            self.assertCountEqual(widgets, appearance.WIDGETS.keys())

    def test_power_widget_upgrade_and_removal(self):
        for settings in (True, False):
            old = deepcopy(appearance.DEFAULT_BAR)
            old["right"].remove("custom/power")
            if not settings:
                old["right"].remove("custom/settings")
            profiles = {"*": {"bars": [old]}, "DP-1": {"bars": [dict(old, right=["clock"])]}}
            upgraded = appearance.profiles({"panel_profiles": profiles})
            right = upgraded["*"]["bars"][0]["right"]
            self.assertEqual(right[right.index("custom/lock")+1], "custom/power")
            self.assertEqual(upgraded["DP-1"], profiles["DP-1"])
            right.remove("custom/power")
            appearance.update(panel_profiles=upgraded)
            self.assertEqual(appearance.profiles(appearance.read()), profiles)

    def test_legacy_layout_and_display_overrides(self):
        appearance.update(pins=[], position="bottom", height=36)
        layouts = appearance.profiles(appearance.read())
        self.assertEqual(appearance.margins(layouts["*"]), (0, 80))
        external = layouts["DP-1"] = deepcopy(layouts["*"])
        external["bars"][1].update(position="top", height=52, compact=True)
        external["bars"].append(dict(left=["tasks"], center=["clock"], right=["apps"],
                                     position="top", height=42, clock12=True))
        appearance.update(panel_profiles=layouts)
        saved = appearance.profiles(appearance.read())
        self.assertEqual(saved, layouts)
        self.assertEqual(appearance.margins(saved["DP-1"]), (94, 36))
        self.assertEqual(appearance.margins(appearance.profile(saved, "HDMI-A-1")), (0, 80))

    def test_legacy_taskbar_converts_to_regular_panel(self):
        legacy = {"taskbar": dict(reverse=True, enabled=False, compact=True, tasks=False),
                  "bars": [dict(appearance.LEGACY_BAR, left=["clock"], center=[])]}
        prefs = {"panel_profiles": {"*": legacy}}
        layout = appearance.profiles(prefs)["*"]
        self.assertIn("taskbar", legacy)
        self.assertNotIn("taskbar", layout)
        widgets, task = layout["bars"]
        self.assertEqual(widgets["left"], ["clock"])
        self.assertEqual(task["left"], ["desktop"])
        self.assertEqual(task["right"], ["apps"])
        self.assertTrue(task["compact"])
        self.assertEqual(appearance.margins(layout), (42, 0))

    def test_hidden_panels_reserve_no_space(self):
        layout = appearance.profiles(appearance.read())["*"]
        layout["bars"][0]["enabled"] = False
        self.assertEqual(appearance.margins(layout), (0, 0))

    def test_pixmap_tray_icon(self):
        self.assertEqual(panel_status.tray_icon([(2, 2, [0])]), "application-x-executable")
        icon = panel_status.tray_icon([(1, 1, [255, 0, 0, 255])])
        self.assertEqual(base64.b64decode(icon.removeprefix("rgba:")), bytes([0, 0, 255, 255])*22*22)

    def test_removed_app_does_not_break_panel(self):
        self.assertEqual(list(panel_status.pins(["missing-seatwave-test-app.desktop"])), [])

    def test_notification_clearance(self):
        layouts = appearance.profiles({})
        layouts["DP-1"] = {"bars": [dict(position="top", height=52),
                                     dict(position="bottom", height=42),
                                     dict(position="bottom", height=52),
                                     dict(position="top", height=52, enabled=False)]}
        self.assertEqual(notifications.offsets(layouts, ["eDP-1"]), (10, 54))
        margins = notifications.offsets(layouts, ["eDP-1", "DP-1"])
        self.assertEqual(margins, (62, 104))
        config = notifications.configuration(*margins)
        self.assertEqual(config["control-center-margin-bottom"], 104)
        self.assertFalse(config["layer-shell-cover-screen"])

    @patch.object(panel_status.power, "read", return_value=panel_status.power.preferences({}))
    def test_battery_charge_limit_and_peripherals(self, _read):
        with tempfile.TemporaryDirectory() as root:
            supplies = Path(root)
            for name, fields in {
                "ACAD": {"type": "Mains", "online": "1"},
                "BAT1": {"type": "Battery", "status": "Not charging", "capacity": "80",
                         "charge_control_end_threshold": "80"},
                "Mouse": {"type": "Battery", "scope": "Device", "capacity": "12"},
            }.items():
                (supplies / name).mkdir()
                for key, value in fields.items():
                    (supplies / name / key).write_text(value + "\n")
            plugged, = panel_status.batteries(supplies)
            self.assertIn("Charge limit 80%", plugged["tip"])
            self.assertNotIn("%", plugged["short"])
            self.assertIn("80%", plugged["text"])
            (supplies / "BAT1/status").write_text("Charging")
            charging, = panel_status.batteries(supplies)
            self.assertNotEqual(charging["text"], plugged["text"])
            (supplies / "BAT1/status").write_text("Discharging")
            (supplies / "BAT1/capacity").write_text("10")
            low, = panel_status.batteries(supplies)
            self.assertIn("10%", low["text"])
            self.assertNotIn("Plugged", low["tip"])
            self.assertEqual(low["battery_level"], "low")
            self.assertIn("Low battery", low["tip"])
            (supplies / "BAT1/capacity").write_text("4")
            critical, = panel_status.batteries(supplies)
            self.assertEqual(critical["battery_level"], "critical")
            self.assertIn("Critical battery", critical["tip"])
            self.assertEqual(plugged["battery_level"], "normal")

    def test_touchpad_settings(self):
        with patch.object(touchpad, "PATH", appearance.PREFS.with_name("touchpad.conf")):
            prefs = touchpad.read()
            self.assertTrue(prefs["tap"])
            self.assertEqual(prefs["swipe"], 3)
            prefs.update({"natural-scroll": True, "speed": -25, "pinch": 4, "swipe": 0})
            touchpad.write(prefs)
            self.assertEqual(touchpad.read(), prefs)
            self.assertIn("natural-scroll=true", touchpad.PATH.read_text())

    def test_gesture_migration(self):
        with patch.object(touchpad, "PATH", appearance.PREFS.with_name("touchpad.conf")):
            touchpad.PATH.write_text("[Touchpad]\nreverse-swipe=true\nreverse-pinch=true\nswipe-up=off\n")
            prefs = touchpad.read()
            self.assertEqual([prefs[k] for k in touchpad.DIRECTIONS],
                             ["previous", "next", "off", "show", "hide", "show"])
            prefs["swipe-down"] = "previous"
            touchpad.write(prefs)
            self.assertEqual(touchpad.read(), prefs)

    def test_panel_options(self):
        layouts = appearance.profiles(appearance.read())
        bars = layouts["*"]["bars"]
        bars.append(deepcopy(bars[0]))
        bars[1].update(volume_percent=True, battery_percent=False, clock_date=False)
        appearance.update(panel_profiles=layouts)
        self.assertEqual(appearance.profiles(appearance.read()), layouts)
        self.assertNotIn("battery_percent", bars[0])

    def test_animation_preference(self):
        self.assertTrue(appearance.read()["animations"])
        self.assertEqual(appearance.read()["workspaces"], 9)
        appearance.update(workspaces=0)
        self.assertEqual(appearance.read()["workspaces"], 9)
        appearance.update(animations=False, animation_speed=150, workspaces=1)
        appearance.update(icons=False)
        prefs = appearance.read()
        panels = panel_status.Panels.__new__(panel_status.Panels)
        panels.path = appearance.PREFS.with_name("panels.json")
        panels.status = {}
        panels.last = None
        with patch.object(panels, "tick"), patch.object(panel_status, "calendar_command"):
            panels.configure(appearance.profiles(prefs), [], animations=prefs["animations"],
                             animation_speed=prefs["animation_speed"], workspaces=prefs["workspaces"], accent="Forest")
        panels.publish()
        snapshot = json.loads(panels.path.read_text())
        self.assertEqual(snapshot["tab_accent"], 0xc5e87d)
        self.assertFalse(snapshot["animations"])
        self.assertEqual(snapshot["animation_speed"], 150)
        self.assertEqual(snapshot["workspaces"], 1)

    def test_decoration_style(self):
        self.assertEqual(appearance.read()["decoration_style"], "compact")
        appearance.update(decoration_style="adwaita")
        appearance.update(accent="Iris")
        prefs = appearance.read()
        panels = panel_status.Panels.__new__(panel_status.Panels)
        panels.path = appearance.PREFS.with_name("panels.json")
        panels.status = {}
        panels.last = None
        with patch.object(panels, "tick"), patch.object(panel_status, "calendar_command"):
            panels.configure(appearance.profiles(prefs), [], decoration_style=prefs["decoration_style"])
        panels.publish()
        self.assertEqual(json.loads(panels.path.read_text())["decoration_style"], "adwaita")
        appearance.update(decoration_style="unknown")
        self.assertEqual(appearance.read()["decoration_style"], "compact")

    def test_tab_accent_override(self):
        appearance.update(accent="Forest", accent_color="#603Caf")
        appearance.update(accent="Ocean")
        prefs = appearance.read()
        panels = panel_status.Panels.__new__(panel_status.Panels)
        panels.path = appearance.PREFS.with_name("panels.json")
        panels.status = {}
        panels.last = None
        with patch.object(panels, "tick"), patch.object(panel_status, "calendar_command"):
            panels.configure(appearance.profiles(prefs), [], accent=prefs["accent"],
                             accent_color=prefs["accent_color"])
        panels.publish()
        self.assertEqual(json.loads(panels.path.read_text())["tab_accent"], 0x603caf)
        for invalid in ("", "fff", "#000000ff", "#xxxxxx", None):
            appearance.update(accent_color=invalid)
            self.assertEqual(appearance.read()["accent_color"], "")
        self.assertEqual(appearance.highlight("Ocean"), "#53e6dc")

    def test_canvas_depth(self):
        start = wallpaper.canvas_offsets(0, 0, 1280, 720)
        moved = wallpaper.canvas_offsets(140, -80, 1280, 720)
        self.assertEqual(moved[2:], (10, 20))
        self.assertTrue(0 < moved[0]-start[0] < 140)
        self.assertTrue(0 < start[1]-moved[1] < 80)
        for x in (-1000000, 1000000):
            dx, dy, _, _ = wallpaper.canvas_offsets(x, x, 1280, 720)
            self.assertTrue(0 <= dx <= 154 and 0 <= dy <= 86)

    def test_mosaic_preferences(self):
        self.assertFalse(appearance.read()["mosaic"])
        appearance.update(canvas=True, workspaces=1)
        appearance.update(mosaic=True)
        prefs = appearance.read()
        self.assertTrue(prefs["mosaic"])
        self.assertFalse(prefs["canvas"])
        panels = panel_status.Panels.__new__(panel_status.Panels)
        panels.path = appearance.PREFS.with_name("panels.json")
        panels.status, panels.last = {}, None
        with patch.object(panels, "tick"), patch.object(panel_status, "calendar_command"):
            panels.configure(appearance.profiles(prefs), [], mosaic=prefs["mosaic"],
                             canvas=prefs["canvas"], workspaces=prefs["workspaces"])
        panels.publish()
        snapshot = json.loads(panels.path.read_text())
        self.assertTrue(snapshot["mosaic"])
        self.assertFalse(snapshot["canvas"])
        appearance.update(canvas=True)
        self.assertFalse(appearance.read()["mosaic"])
        self.assertEqual(appearance.read()["workspaces"], 1)

    def test_canvas_preferences(self):
        self.assertFalse(appearance.read()["canvas"])
        appearance.update(canvas=True, canvas_grid=5)
        appearance.update(workspaces=4)
        prefs = appearance.read()
        panels = panel_status.Panels.__new__(panel_status.Panels)
        panels.path = appearance.PREFS.with_name("panels.json")
        panels.status, panels.last = {}, None
        with patch.object(panels, "tick"), patch.object(panel_status, "calendar_command"):
            panels.configure(appearance.profiles(prefs), [], canvas=prefs["canvas"],
                             canvas_grid=prefs["canvas_grid"], workspaces=prefs["workspaces"])
        panels.publish()
        snapshot = json.loads(panels.path.read_text())
        self.assertTrue(snapshot["canvas"])
        self.assertEqual(snapshot["canvas_grid"], 5)
        self.assertTrue(snapshot["canvas_grid_enabled"])
        appearance.update(canvas_grid_enabled=False)
        prefs = appearance.read()
        with patch.object(panels, "tick"), patch.object(panel_status, "calendar_command"):
            panels.configure(appearance.profiles(prefs), [], canvas=True, canvas_grid=prefs["canvas_grid"],
                             canvas_grid_enabled=prefs["canvas_grid_enabled"])
        panels.publish()
        snapshot = json.loads(panels.path.read_text())
        self.assertFalse(snapshot["canvas_grid_enabled"])
        self.assertTrue(snapshot["canvas"])
        self.assertEqual(snapshot["canvas_grid"], 5)
        self.assertEqual(snapshot["workspaces"], 1)
        self.assertEqual(appearance.read()["workspaces"], 4)
        with patch.object(panels, "tick"), patch.object(panel_status, "calendar_command"):
            panels.configure(appearance.profiles(prefs), [], canvas=False, workspaces=prefs["workspaces"])
        panels.publish()
        self.assertEqual(json.loads(panels.path.read_text())["workspaces"], 4)
        with patch.object(touchpad, "PATH", appearance.PREFS.with_name("touchpad.conf")):
            touchpad.write({"swipe-up": "overview", "pinch-out": "canvas"})
            self.assertEqual(touchpad.read()["swipe-up"], "overview")
            self.assertEqual(touchpad.read()["pinch-out"], "canvas")

    def test_calendar_choice(self):
        path = appearance.PREFS.with_name("custom.desktop")
        path.write_text("[Desktop Entry]\nType=Application\nName=Calendar\nExec=true\n")
        app = appearance.GioUnix.DesktopAppInfo.new_from_filename(str(path))
        appearance.update(calendar_app=path.name)
        chosen = appearance.read()["calendar_app"]
        with patch.object(appearance, "app_info", return_value=app) as lookup:
            command = panel_status.calendar_command(chosen)
            lookup.assert_called_once_with(path.name)
        for item, in panel_status.clocks(datetime.now(), command).values():
            self.assertEqual(item["click"], ["seatwave-launch", str(path)])
            self.assertEqual(item["right"], ["seatwave-settings", "--panel"])
        self.assertEqual(panel_status.calendar_command("missing-seatwave.desktop"), ["seatwave-settings", "--panel"])

    def test_webp_without_system_loader(self):
        from PIL import Image
        path = appearance.PREFS.with_name("Red wallpaper.WEBP")
        Image.new("RGB", (16, 10), "red").save(path, lossless=True)
        prefs = dict(appearance.DEFAULTS, wallpaper=str(path))
        error = wallpaper.GLib.Error("No WebP loader")
        with patch.object(wallpaper.Gdk.Texture, "new_from_filename", side_effect=error), \
                patch.object(wallpaper.GdkPixbuf.Pixbuf, "new_from_file_at_scale", side_effect=error):
            texture = wallpaper.wallpaper_texture(str(path))
            self.assertEqual((texture.get_width(), texture.get_height()), (16, 10))
            for fit in ("cover", "contain", "fill"):
                prefs["fit"] = fit
                target = path.with_suffix(".png")
                wallpaper.lock_background(prefs, target)
                with Image.open(target) as locked:
                    self.assertGreater(locked.getpixel((960, 540))[0], 120)
                    self.assertEqual(locked.getpixel((40, 540))[0] < 30, fit == "contain")
            path.write_bytes(b"corrupt")
            with self.assertRaises(OSError):
                wallpaper.wallpaper_texture(str(path))

    def test_lock_follows_preset(self):
        target = appearance.PREFS.with_name("lock.png")
        wallpaper.lock_background(dict(appearance.DEFAULTS, wallpaper="", accent="Ocean"), target)
        ocean = target.read_bytes()
        self.assertTrue(ocean.startswith(b"\x89PNG"))
        wallpaper.lock_background(dict(appearance.DEFAULTS, wallpaper="", accent="Iris"), target)
        self.assertNotEqual(ocean, target.read_bytes())

    def test_compact_clock(self):
        clocks = panel_status.clocks(datetime(2026, 12, 27, 21, 15))
        self.assertEqual(clocks["clock"][0]["short"], "21:15")
        self.assertIn("21:15", clocks["clock"][0]["text"])
        self.assertIn("09:15", clocks["clock12"][0]["text"])
        for item, in clocks.values():
            self.assertLess(item["width"], 150)
            self.assertIn("2026", item["tip"])

    @patch.object(panel_status, "command", side_effect=["Volume: 80%", "Mute: no"])
    def test_status_actions(self, command):
        status = panel_status.sample({"pulseaudio", "custom/notifications"})
        volume, = status["pulseaudio"]
        self.assertIn("80%", volume["tip"])
        self.assertEqual(volume["width"], 36)
        self.assertEqual(volume["click"], ["seatwave-volume"])
        self.assertEqual(volume["right"], ["pavucontrol"])
        self.assertIn("80%", volume["detailed"])
        self.assertEqual(volume["up"][-1], "+5%")
        bell = panel_status.bell(2, True)
        self.assertEqual(bell["tip"], "Do Not Disturb")
        self.assertEqual(bell["right"], ["swaync-client", "-d"])


if __name__ == "__main__":
    unittest.main()
