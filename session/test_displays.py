"""Display layout checks that don't require a Wayland session."""
import unittest
from unittest.mock import patch

import displays


class TestDisplays(unittest.TestCase):
    def setUp(self):
        self.heads = {name: dict(enabled=True, x=0, y=0, mode="1920x1080",
                                 modes=["1920x1080"], transform="normal", scale=1)
                      for name in ("DP-1", "DP-2", "HDMI-A-1")}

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
