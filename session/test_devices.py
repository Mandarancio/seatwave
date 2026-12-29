"""Panel device controls, without changing actual radios or brightness."""
from pathlib import Path
import runpy
import subprocess
import unittest
from unittest.mock import patch

import appearance
import panel_status

popup = runpy.run_path(str(Path(__file__).with_name("seatwave-devices")))
read = popup["read"]


class DeviceTest(unittest.TestCase):
    def test_widget_actions(self):
        for kind in ("network", "bluetooth", "brightness"):
            self.assertIn(kind, appearance.DEFAULT_BAR["right"])
            self.assertIn(kind, appearance.WIDGETS)
        with patch.object(panel_status, "command", side_effect=["Powered: yes", "panel,40%,123"]):
            result = panel_status.sample({"bluetooth", "brightness", "network"})
        for key in result:
            self.assertEqual(result[key][0]["click"], ["seatwave-devices", key])
        self.assertEqual(result["brightness"][0]["percent"], "40%")
        self.assertEqual(result["brightness"][0]["down"][-1], "5%-")
        self.assertEqual(result["bluetooth"][0]["tip"], "Bluetooth on")

    def test_wifi_prefers_active_and_preserves_ssid(self):
        rows = ("*:WPA2:42:11:22:33:44:55:66:Office: east\n"
                ":WPA2:95:AA:BB:CC:DD:EE:FF:Office: east\n"
                "::75:AA:BB:CC:DD:EE:00:Café\ninvalid")
        result = popup["networks"](rows)
        self.assertEqual(len(result), 2)
        self.assertEqual(result[0], (True, 42, "Office: east", "WPA2", "11:22:33:44:55:66"))
        self.assertEqual(result[1][2], "Café")

    def test_bluetooth_and_radios(self):
        device = "Device 11:22:33:44:55:66 Studio speaker"
        with patch.dict(read.__globals__, command=lambda *args: {
            "show": "Powered: yes", "devices": device, "Connected": device, "Paired": device,
            "SOFT": "blocked\nunblocked"}[args[-1]]):
            power, items, _, blocked = read("bluetooth")
            self.assertEqual(power, "enabled")
            self.assertFalse(blocked)
            self.assertEqual(items[0][:3], (True, True, "Studio speaker"))
        with patch.dict(read.__globals__, command=lambda *args: "blocked" if args[-1] == "SOFT" else ""):
            self.assertTrue(read("network")[-1])

    @patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "OK"))
    def test_wifi_secret_uses_stdin(self, invoke):
        popup["run"](("nmcli", "--ask", "device", "wifi", "connect", "AA:BB:CC:DD:EE:FF"), "test secret")
        self.assertNotIn("test secret", str(invoke.call_args.args))
        self.assertEqual(invoke.call_args.kwargs["input"], "test secret\n")
