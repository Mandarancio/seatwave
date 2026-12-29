"""Sample Quick Settings without invoking hardware controls."""
from pathlib import Path
import runpy
import unittest
from unittest.mock import patch

state = runpy.run_path(str(Path(__file__).with_name("seatwave-quick")))["state"]


class QuickSettingsTest(unittest.TestCase):
    def sample(self, outputs):
        def command(*args):
            return outputs.get(" ".join(args), "")

        with patch.dict(state.__globals__, command=command, batteries=lambda: [{"tip": "Battery 88%"}]):
            return state()

    def test_device_updates(self):
        data = self.sample({"pactl get-sink-volume @DEFAULT_SINK@": "Volume 65%",
                            "pactl get-source-mute @DEFAULT_SOURCE@": "Mute: yes",
                            "brightnessctl -c backlight -m": "panel,backlight,10,40%,25",
                            "bluetoothctl show": "Powered: no",
                            "nmcli radio wifi": "enabled",
                            "powerprofilesctl get": "balanced",
                            "powerprofilesctl list": "balanced:\n  power-saver:",
                            "swaync-client -D": "true"})
        self.assertEqual((data["volume"], data["brightness"]), (65, 40))
        self.assertEqual((data["mic"], data["bluetooth"], data["wifi"]), ("yes", "no", "yes"))
        self.assertEqual(data["profiles"], ["power-saver", "balanced"])
        self.assertEqual(data["charge"], "Battery 88%")
        self.assertEqual(data["dnd"], "yes")

    def test_missing_devices(self):
        data = self.sample({})
        for key in ("wifi", "bluetooth", "night", "volume", "brightness", "dnd"):
            self.assertIsNone(data[key])
        self.assertFalse(data["profiles"])
