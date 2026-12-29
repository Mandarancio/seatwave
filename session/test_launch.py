"""Check app activation without connecting to a session bus or opening windows."""
from pathlib import Path
import os
import runpy
import tempfile
import unittest
from unittest.mock import Mock, patch

from gi.repository import Gio, GLib

launch = runpy.run_path(str(Path(__file__).with_name("seatwave-launch")))["launch"]


class TestSettingsEntry(unittest.TestCase):
    def test_settings_is_searchable(self):
        session = Path(__file__).resolve().parent
        factory = launch.__globals__["GioUnix"].DesktopAppInfo
        with patch.dict(os.environ, PATH=str(session) + os.pathsep + os.environ["PATH"]):
            app = factory.new_from_filename(str(session / "org.seatwave.Settings.desktop"))
        self.assertTrue(app.should_show())
        self.assertEqual(app.get_executable(), "seatwave-settings")
        self.assertEqual(app.get_display_name(), "Seatwave Settings")
        self.assertIn("Settings", app.get_categories().split(";"))
        self.assertIn("WM Settings", app.get_keywords())


class TestLaunch(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "org.seatwave.Example.desktop"
        self.path.write_text("[Desktop Entry]\nType=Application\nName=Example\n"
                             "DBusActivatable=true\nExec=example %U\n")
        self.factory = Mock()
        self.app = self.factory.new_from_filename.return_value
        self.app.launch_uris_async.side_effect = lambda *args: GLib.idle_add(
            args[-1], self.app, None)
        mock = patch.object(launch.__globals__["GioUnix"], "DesktopAppInfo", self.factory)
        mock.start()
        self.addCleanup(mock.stop)

    def test_missing_service_uses_exec_once(self):
        self.app.launch_uris_finish.side_effect = Gio.DBusError.new_for_dbus_error(
            "org.freedesktop.DBus.Error.Spawn.ExecFailed", "Unavailable")
        launch(str(self.path))
        entry, = self.factory.new_from_keyfile.call_args.args
        self.assertFalse(entry.get_boolean("Desktop Entry", "DBusActivatable"))
        self.assertEqual(entry.get_string("Desktop Entry", "Exec"), "example %U")
        self.factory.new_from_keyfile.return_value.launch.assert_called_once_with([], None)

    def test_timeout_does_not_duplicate_launch(self):
        self.app.launch_uris_finish.side_effect = Gio.DBusError.new_for_dbus_error(
            "org.freedesktop.DBus.Error.NoReply", "No response")
        with self.assertRaises(GLib.Error):
            launch(str(self.path))
        self.factory.new_from_keyfile.assert_not_called()


if __name__ == "__main__":
    unittest.main()
