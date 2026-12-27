"""Desktop settings persistence and panel generation without a live compositor."""
from copy import deepcopy
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
import appearance


class TestAppearance(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        mock = patch.object(appearance, "PREFS", Path(directory.name) / "desktop.json")
        mock.start()
        self.addCleanup(mock.stop)

    def test_independent_pages(self):
        appearance.update(wallpaper="/tmp/My wallpaper.jpg", fit="contain", icons=False)
        appearance.update(position="bottom", shortcuts=["foot.desktop"])
        saved = appearance.read()
        self.assertEqual(saved["wallpaper"], "/tmp/My wallpaper.jpg")
        self.assertFalse(saved["icons"])
        self.assertEqual(saved["position"], "bottom")
        self.assertEqual(saved["shortcuts"], ["foot.desktop"])

    def test_widget_order_and_hidden_items(self):
        appearance.update(pins=[], left=["clock", "custom/settings"], center=[],
                          right=["custom/notifications", "network"], clock12=True)
        config = appearance.panel(appearance.read())
        self.assertEqual(config["modules-left"], ["clock", "custom/settings"])
        self.assertEqual(config["modules-center"], [])
        self.assertEqual(config["modules-right"], ["custom/notifications", "network"])
        self.assertIn("%p", config["clock"]["format"])
        self.assertIn("swaync-client", config["custom/notifications"]["on-click"])

    def test_legacy_layout_and_display_overrides(self):
        appearance.update(pins=[], position="bottom", height=36)
        prefs = appearance.read()
        layouts = appearance.profiles(prefs)
        self.assertEqual(appearance.margins(layouts["*"]), (0, 80))
        external = layouts["DP-1"] = deepcopy(layouts["*"])
        external["taskbar"].update(position="top", height=52)
        external["bars"].append(dict(left=[], center=["clock"], right=[],
                                     position="top", height=42, clock12=True))
        appearance.update(panel_profiles=layouts)
        saved = appearance.read()
        bars = appearance.panels(saved, ["DP-1", "HDMI-A-1"])
        self.assertEqual([b["output"] for b in bars], ["DP-1", "DP-1", "HDMI-A-1"])
        self.assertIn("%p", bars[1]["clock"]["format"])
        self.assertEqual(appearance.margins(appearance.profiles(saved)["DP-1"]), (94, 36))
        self.assertEqual(appearance.margins(appearance.profile(layouts, "HDMI-A-1")), (0, 80))
        self.assertEqual(appearance.panels(saved, ["HDMI-A-1"]), bars[2:])

    def test_hidden_panels_reserve_no_space(self):
        prefs = appearance.read()
        layouts = appearance.profiles(prefs)
        layouts["*"]["taskbar"]["enabled"] = False
        layouts["*"]["bars"][0]["enabled"] = False
        self.assertEqual(appearance.margins(layouts["*"]), (0, 0))
        prefs["panel_profiles"] = layouts
        self.assertEqual(appearance.panels(prefs, ["eDP-1"]), [])

    def test_removed_app_does_not_break_panel(self):
        appearance.update(pins=["missing-mpx-test-app.desktop"])
        config = appearance.panel(appearance.read())
        self.assertEqual(config["modules-left"], ["custom/settings"])


if __name__ == "__main__":
    unittest.main()
