"""Simulate supply, display and lid changes without touching hardware."""
from pathlib import Path
import runpy
import tempfile
import unittest
from unittest.mock import patch, call

import power


class PowerTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def device(self, name, **values):
        path = self.root / name
        path.mkdir()
        for key, value in values.items():
            (path / key).write_text(value)
        return path

    @patch("subprocess.run")
    def test_power_menu_actions(self, run):
        request = runpy.run_path(str(Path(__file__).with_name("seatwave-power")))["request"]
        run.return_value.returncode = 0
        for action in ("suspend", "hibernate", "reboot", "poweroff"):
            self.assertEqual(request(action), 0)
            run.assert_called_once_with(["systemctl", action], capture_output=True, text=True)
            run.reset_mock()
        self.assertEqual(request("cancel"), 2)
        run.assert_not_called()
        run.return_value.returncode = 1
        run.return_value.stderr = "Hibernation unavailable"
        with patch("sys.stderr"):
            self.assertEqual(request("hibernate"), 1)
        run.assert_called_with(["notify-send", "--", "Hibernate failed", "Hibernation unavailable"])

    def test_supply(self):
        self.assertEqual(power.source(self.root), "ac")
        self.device("BAT1", type="Battery", status="Discharging")
        self.device("USB", type="USB", online="1", scope="Device")
        self.assertEqual(power.source(self.root), "battery")
        self.device("AC", type="Mains", online="1")
        self.assertEqual(power.source(self.root), "ac")

    def test_alert_settings(self):
        prefs = power.preferences({
            "laptop": {"alerts": {"critical": 35, "low": 15, "critical_action": "oops"}},
            "external": {"alerts": {"critical": 9, "low": 25, "low_action": "ignore"}},
        })
        self.assertEqual(prefs["laptop"]["alerts"], power.ALERT_DEFAULTS)
        self.assertEqual(prefs["external"]["alerts"]["critical"], 9)
        self.assertNotIn("alerts", prefs["desktop"])
        alerts = prefs["external"]["alerts"]
        for percent, severity in ((26, "normal"), (25, "low"), (10, "low"), (9, "critical"), (0, "critical")):
            self.assertEqual(power.battery_level(alerts, percent), severity)

    def test_remaining(self):
        self.device("mouse", type="Battery", scope="Device", status="Discharging", capacity="0")
        self.device("empty", type="Battery", present="0", capacity="0")
        self.assertIsNone(power.remaining(self.root))
        first = self.device("BAT0", type="Battery", capacity="4", status="Charging", energy_full="100")
        self.assertIsNone(power.remaining(self.root))
        (first / "status").write_text("Discharging")
        self.assertEqual(power.remaining(self.root), 4)
        second = self.device("BAT1", type="Battery", capacity="80", status="Full", energy_full="300")
        self.assertEqual(power.remaining(self.root), 61)
        (second / "capacity").write_text("unknown")
        self.assertIsNone(power.remaining(self.root))

    @patch.object(power, "apply_limits")
    @patch.object(power, "current_profile", side_effect=["balanced", "power-saver"])
    @patch.object(power.shutil, "which", return_value="notify-send")
    @patch.object(power, "run")
    @patch.object(power, "source", return_value="battery")
    def test_battery_actions(self, source, run, which, profile, limits):
        manager = self.manager()
        prefs = power.preferences({})["laptop"]

        def update(level, supply="battery", active=True):
            manager.update(prefs, supply, active, False, level)
            manager.prefs = prefs

        update(4, active=False)
        update(4, "ac")
        update(21)
        run.assert_not_called()
        update(20)
        update(19)
        update(5)
        update(4)
        # Simulate PrepareForSleep(false) resetting the policy on wake.
        manager.prefs = None
        update(4)
        update(4, "ac")
        commands = [args[0][0] for args in run.call_args_list]
        self.assertEqual([cmd for cmd in commands if cmd[0] == "systemctl"], [["systemctl", "suspend"]])
        self.assertEqual([cmd[3] for cmd in commands if cmd[0] == "notify-send"],
                         ["Low battery", "Critical battery"])
        self.assertIn(["powerprofilesctl", "set", "power-saver"], commands)
        self.assertEqual(commands[-1], ["powerprofilesctl", "set", "balanced"])
        self.assertFalse(manager.triggered)

    @patch.object(power, "apply_limits")
    @patch.object(power.shutil, "which", return_value=None)
    @patch.object(power, "run")
    @patch.object(power, "source", return_value="battery")
    def test_external_battery_actions(self, source, run, which, limits):
        manager = self.manager()
        prefs = power.preferences({"external": {"alerts": {
            "low": 15, "critical": 7, "low_action": "ignore", "critical_action": "hibernate"}}})["external"]
        manager.update(prefs, "battery", True, False, 12)
        run.assert_not_called()
        for level in (7, 6, 8, 7):
            manager.update(prefs, "battery", True, False, level)
        run.assert_called_once_with(["systemctl", "hibernate"])
        manager.update(prefs, "ac", True, False)
        manager.update(prefs, "battery", True, False, 6)
        self.assertEqual(run.call_count, 2)

    @patch.object(power, "source", return_value="ac")
    @patch.object(power, "run")
    def test_charger_returned_during_alert(self, run, source):
        manager = self.manager()
        manager.battery_alert(power.ALERT_DEFAULTS, 4)
        self.assertNotIn(call(["systemctl", "suspend"]), run.call_args_list)
        self.assertFalse(manager.triggered)

    def test_machine_type(self):
        lid = self.root / "lid"
        connector = self.root / "class/drm/card0-eDP-1"
        connector.mkdir(parents=True)
        status = connector / "status"
        status.write_text("disconnected")
        self.assertFalse(power.laptop(self.root, lid))
        status.write_text("connected")
        self.assertTrue(power.laptop(self.root, lid))
        status.write_text("disconnected")
        (lid / "LID0").mkdir(parents=True)
        (lid / "LID0/state").write_text("open")
        self.assertTrue(power.laptop(self.root, lid))

    def test_context_switch(self):
        self.device("card1-eDP-1", status="connected")
        self.device("card1-Writeback-1", status="connected")
        self.assertEqual(power.context(True, self.root), "laptop")
        hdmi = self.device("card1-HDMI-A-1", status="connected")
        self.assertEqual(power.context(True, self.root), "external")
        self.assertEqual(power.context(False, self.root), "desktop")
        (hdmi / "status").write_text("disconnected")
        self.assertEqual(power.context(True, self.root), "laptop")

    def test_profiles(self):
        data = {"desktop": {"ac": {"idle": 15, "close": "suspend"}},
                "external": {"battery": {"lock": 0, "sleep": "hibernate", "idle": 5}},
                "laptop": {"battery": {"lock": -1, "sleep": "bad", "brightness": 101}}}
        prefs = power.preferences(data)
        self.assertEqual(prefs["laptop"]["battery"], power.SOURCE_DEFAULTS)
        self.assertNotIn("battery", prefs["desktop"])
        self.assertEqual(prefs["desktop"]["ac"]["close"], "system")
        self.assertEqual(prefs["desktop"]["ac"]["idle"], 15)
        self.assertEqual(power.idle_command(prefs["laptop"]["ac"]),
                         ["swayidle", "-w", "timeout", "600", "seatwave-lock"])
        idle = power.idle_command(prefs["external"]["battery"])
        self.assertEqual(idle[3], "300")
        self.assertTrue(idle[-1].endswith("systemctl hibernate"))
        self.assertEqual(power.idle_command(dict(lock=0, idle=0)), [])

    def test_limits(self):
        bat = self.device("BAT1", type="Battery", charge_control_end_threshold="80")
        self.device("AC", type="Mains", charge_control_end_threshold="88")
        self.assertEqual(list(power.thresholds(self.root)), ["BAT1"])
        for value in (0, -5, 120, True, "90"):
            power.apply_limits({"BAT1": value}, self.root)
            self.assertEqual((bat / "charge_control_end_threshold").read_text(), "80")
        power.apply_limits({"BAT1": 90, "AC": 55}, self.root)
        self.assertEqual(power.thresholds(self.root)["BAT1"][1], 90)
        self.assertEqual((self.root / "AC/charge_control_end_threshold").read_text(), "88")

    def test_external_only(self):
        heads = {"eDP-1": dict(enabled=True), "HDMI-1": dict(enabled=False)}
        self.assertFalse(power.external_only(heads))
        self.assertTrue(heads["eDP-1"]["enabled"])
        heads["HDMI-1"]["enabled"] = True
        self.assertTrue(power.external_only(heads))
        self.assertFalse(heads["eDP-1"]["enabled"])

    @patch.object(power.displays, "read", side_effect=OSError("wlr-randr unavailable"))
    @patch.object(power, "run")
    def test_external_failure_locks(self, run, read_heads):
        manager = self.manager()
        manager.inhibitor = 77
        with self.assertRaises(OSError):
            manager.lid_action(True, {}, {"close": "external"})
        run.assert_called_once_with(["seatwave-lock"])

    @patch.object(power.displays, "apply")
    @patch.object(power.displays, "read")
    @patch.object(power, "apply_limits")
    @patch.object(power, "run")
    def test_disconnect_with_closed_lid(self, run, limits, read_heads, apply):
        manager = self.manager()
        manager.portable = True
        manager.bus = object()
        manager.inhibitor = 77
        panel = dict(enabled=True, x=0, y=0, mode="1920x1080",
                     modes=["1920x1080"], scale=1, transform="normal")
        read_heads.side_effect = [{"eDP-1": panel, "HDMI-1": dict(panel, x=1920)},
                                  {"eDP-1": dict(panel, enabled=False)}]
        prefs = power.preferences({"external": {"ac": {"close": "external"}},
                                   "laptop": {"ac": {"profile": "balanced"}}})
        with patch.object(power, "context", side_effect=["external", "external", "laptop"]), \
                patch.object(power, "read", return_value=prefs), \
                patch.object(power, "source", return_value="ac"), \
                patch.object(power, "idle_command", return_value=[]), \
                patch.object(manager, "get", side_effect=[True, False, True, True, True, True]):
            manager.refresh()
            manager.refresh()
            self.assertFalse(apply.call_args.args[0]["eDP-1"]["enabled"])
            manager.refresh()
            self.assertTrue(apply.call_args.args[0]["eDP-1"]["enabled"])
            self.assertIsNone(manager.saved_layout)
            run.assert_called_once_with(["powerprofilesctl", "set", "balanced"])

    def manager(self):
        with patch.object(power.Manager, "refresh"), patch.object(power.GLib, "timeout_add_seconds"):
            return power.Manager()

    @patch.object(power, "apply_limits")
    @patch.object(power, "run")
    def test_lid(self, run, limits):
        manager = self.manager()
        prefs = power.preferences({})["laptop"]
        with patch.object(manager, "inhibit", side_effect=lambda: setattr(manager, "inhibitor", 77)), \
                patch.object(power.os, "close") as close:
            manager.update(prefs, "ac", True, False)
            manager.update(prefs, "ac", True, True)
            run.assert_not_called()
            self.assertIsNone(manager.inhibitor)
            prefs["open"] = "lock"
            for mode in power.SLEEP:
                prefs["ac"]["close"] = mode
                manager.update(prefs, "ac", True, False)
                run.assert_called_with(["seatwave-lock"])
                run.reset_mock()
                manager.update(prefs, "ac", True, True)
                manager.update(prefs, "ac", True, True)
                run.assert_called_once_with(["systemctl", mode])
            manager.update(prefs, "ac", False, False)
            close.assert_called_once_with(77)
            run.reset_mock()
            manager.update(prefs, "ac", True, True)
            run.assert_not_called()

    @patch.object(power, "apply_limits")
    @patch.object(power, "run")
    def test_source_actions(self, run, limits):
        manager = self.manager()
        prefs = power.preferences({"laptop": {"battery": {
            "profile": "power-saver", "brightness": 45}}})["laptop"]
        manager.update(prefs, "ac", True, False)
        manager.prefs = prefs
        manager.update(prefs, "battery", True, False)
        manager.update(prefs, "battery", True, False)
        self.assertEqual(run.call_args_list, [call(["powerprofilesctl", "set", "power-saver"]),
                                              call(["brightnessctl", "-q", "-c", "backlight", "set", "45%"])])


if __name__ == "__main__":
    unittest.main()
