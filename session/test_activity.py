"""Activities adapt to changed connectors and keep unrelated panel preferences."""
from pathlib import Path
import runpy
import unittest

activity = runpy.run_path(str(Path(__file__).with_name("seatwave-activity")))


class ActivityTest(unittest.TestCase):
    def test_hotplug(self):
        heads = {key: dict(enabled=True, x=0, y=0, mode="1280x720", modes=["1280x720"],
                           transform="normal", scale=1) for key in ("DP-1", "HDMI-1")}
        saved = {"DP-1": {"x": 20, "y": 0}, "DP-2": {"x": 1300, "y": 0}}
        activity["restore_heads"](heads, saved)
        self.assertEqual(heads["DP-1"]["x"], 20)
        self.assertEqual(heads["HDMI-1"]["x"], 1300)
        self.assertNotIn("DP-2", heads)

    def test_panel_visibility(self):
        layouts = {"*": {"bars": [{"enabled": True, "height": 42}, {"enabled": True}]}}
        activity["restore_panels"](layouts, {"DP-1": {"bars": [False]}})
        self.assertTrue(layouts["*"]["bars"][0]["enabled"])
        self.assertEqual(layouts["DP-1"]["bars"][0], {"enabled": False, "height": 42})
        self.assertTrue(layouts["DP-1"]["bars"][1]["enabled"])
