"""Display layout checks that don't require a Wayland session."""
import unittest
from unittest.mock import patch

import displays
import canvas


class TestDisplays(unittest.TestCase):
    def setUp(self):
        self.heads = {name: dict(enabled=True, x=0, y=0, mode="1920x1080",
                                 modes=["1920x1080"], transform="normal", scale=1)
                      for name in ("DP-1", "DP-2", "HDMI-A-1")}

    def test_canvas_multi_monitor_zoom(self):
        displays.arrange(self.heads, 2)
        result = canvas.layout(self.heads, {"DP-1": 0.5})
        self.assertEqual(result["DP-2"]["x"], 3840)
        self.assertEqual(result["HDMI-A-1"]["y"], 2160)
        self.assertEqual(self.heads["DP-1"]["scale"], 1)
        self.assertEqual(result["DP-2"]["scale"], 1)
        self.assertEqual(canvas.layout(self.heads, {}), self.heads)

    @patch("displays.run")
    @patch("displays.read")
    def test_zoom_relative_to_existing_scale(self, read, run):
        base = {"DP-1": dict(self.heads["DP-1"], scale=1.5)}
        read.side_effect = [base, canvas.layout(base, {"DP-1": 0.5})]
        zoom = canvas.Zoom()
        zoom.update({"DP-1": {"scale": 0.5}})
        run.assert_called_once_with("--output", "DP-1", "--scale", "0.75", "--pos", "0,0")
        zoom.update({"DP-1": {"scale": 0.5, "x": 100}})
        self.assertEqual(run.call_count, 1)
        zoom.update({})
        run.assert_called_with("--output", "DP-1", "--scale", "1.5", "--pos", "0,0")
        self.assertIsNone(zoom.base)

    @patch("displays.run")
    @patch("displays.read")
    def test_zoom_reset_after_unplug(self, read, run):
        displays.arrange(self.heads, 3)
        zoom = canvas.Zoom()
        read.return_value = self.heads
        zoom.update({"DP-1": {"scale": 0.5}})
        read.return_value = {"DP-1": dict(self.heads["DP-1"], scale=0.5)}
        zoom.update({})
        run.assert_called_with("--output", "DP-1", "--scale", "1", "--pos", "0,0")

    @patch("displays.run")
    @patch("displays.read")
    def test_zoom_reset_after_connect(self, read, run):
        zoom = canvas.Zoom()
        read.return_value = {"DP-1": self.heads["DP-1"]}
        zoom.update({"DP-1": {"scale": 0.5}})
        read.return_value = {"DP-1": dict(self.heads["DP-1"], scale=0.5),
                             "DP-2": dict(self.heads["DP-2"], x=3840)}
        zoom.update({})
        run.assert_called_with("--output", "DP-1", "--scale", "1.0", "--pos", "0,0",
                               "--output", "DP-2", "--scale", "1", "--pos", "1920,0")

    @patch("displays.run")
    @patch("displays.read")
    def test_intermediate_scale_never_becomes_reset_scale(self, read, run):
        base = dict(self.heads["DP-1"], scale=1.5)
        read.side_effect = [{"DP-1": dict(base, scale=n)} for n in (1.5, 1.625, 0.8125)]
        zoom = canvas.Zoom()
        zoom.update({"DP-1": {"scale": 1.25}})
        zoom.update({"DP-1": {"scale": 0.5}})
        run.assert_called_with("--output", "DP-1", "--scale", "0.75", "--pos", "0,0")
        zoom.update({"DP-1": {"scale": 1}})
        run.assert_called_with("--output", "DP-1", "--scale", "1.5", "--pos", "0,0")

    def test_zoom_three_in_a_row(self):
        displays.arrange(self.heads, 3)
        result = canvas.layout(self.heads, {"DP-2": 2})
        self.assertEqual(result["HDMI-A-1"]["x"], 2880)

    def test_logical_grid(self):
        first = self.heads["DP-1"]
        first.update(transform="90", scale=2)
        displays.arrange(self.heads, 2)
        self.assertEqual(self.heads["DP-2"]["x"], 540)
        self.assertEqual(self.heads["HDMI-A-1"]["y"], 1080)
        displays.validate(self.heads)

    def test_import_legacy_and_place_new_head(self):
        displays.restore(self.heads, {"DP-1": [-1920, 0], "DP-2": [0, 0]})
        self.assertEqual(self.heads["HDMI-A-1"]["x"], 1920)
        saved = displays.profile(self.heads)
        self.assertNotIn("modes", saved["DP-1"])
        self.assertEqual(displays.restore(self.heads, saved), self.heads)

    @patch("displays.run")
    def test_reject_unsafe_layouts_before_invoking_backend(self, run):
        with self.assertRaisesRegex(ValueError, "overlaps"):
            displays.apply(self.heads)
        for h in self.heads.values():
            h["enabled"] = False
        with self.assertRaisesRegex(ValueError, "at least one"):
            displays.apply(self.heads)
        run.assert_not_called()

    @patch("displays.run")
    def test_trial_before_apply(self, run):
        displays.arrange(self.heads, 1)
        self.heads["DP-2"]["enabled"] = False
        displays.apply(self.heads)
        check, apply = run.call_args_list
        self.assertEqual(check.args, ("--dryrun", *apply.args))
        self.assertIn("--off", apply.args)
        self.assertIn("0,2160", apply.args)


if __name__ == "__main__":
    unittest.main()
