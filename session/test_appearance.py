"""Desktop settings persistence and panel generation without a live compositor."""
import base64
from copy import deepcopy
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
import appearance
import panel_status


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

    def test_default_bottom_panel_has_all_widgets(self):
        for prefs in (appearance.read(), appearance.LEGACY_BAR):
            layout = appearance.profiles(prefs)["*"]
            self.assertEqual(len(layout["bars"]), 1)
            self.assertEqual(appearance.margins(layout), (0, 44))
            bar = layout["bars"][0]
            self.assertEqual(bar["right"][-1], "clock")
            widgets = [key for side in appearance.SIDES for key in bar[side]]
            self.assertCountEqual(widgets, appearance.WIDGETS.keys())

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
        self.assertEqual(list(panel_status.pins(["missing-mpx-test-app.desktop"])), [])

    @patch.object(panel_status, "command", side_effect=["Volume: 80%", "Mute: no", "2", "true"])
    def test_status_actions(self, command):
        status = panel_status.sample({"pulseaudio", "custom/notifications"})
        volume, = status["pulseaudio"]
        self.assertIn("80%", volume["text"])
        self.assertEqual(volume["up"][-1], "+5%")
        bell, = status["custom/notifications"]
        self.assertEqual(bell["tip"], "Do Not Disturb")
        self.assertEqual(bell["right"], ["swaync-client", "-d"])


if __name__ == "__main__":
    unittest.main()
