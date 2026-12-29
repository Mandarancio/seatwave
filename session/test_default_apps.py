"""Default application selection without modifying the user's associations."""
from unittest.mock import Mock, call, patch
import unittest

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
import default_apps as defaults


class TestDefaults(unittest.TestCase):
    def test_browser_choices_and_associations(self):
        browser = Mock()
        browser.get_id.return_value = "web.desktop"
        editor = Mock()
        editor.get_id.return_value = "editor.desktop"
        types = defaults.ROLES[0][2:]
        with patch.object(defaults.Gio, "AppInfo") as info:
            info.get_default_for_type.side_effect = [browser, browser, editor]
            info.get_recommended_for_type.side_effect = [[browser], [browser]]
            apps, current, summary = defaults.handlers(types)
        self.assertEqual(list(apps), ["web.desktop"])
        self.assertIsNone(current)
        self.assertEqual(summary, "Multiple apps")
        defaults.set_handlers(browser, types)
        self.assertEqual(browser.set_as_default_for_type.call_args_list, [
            call("x-scheme-handler/https"), call("x-scheme-handler/http"), call("text/html")])

    def test_unlisted_current_and_failed_update(self):
        app = Mock()
        app.get_id.return_value = "custom.desktop"
        with patch.object(defaults.Gio, "AppInfo") as info:
            info.get_default_for_type.return_value = app
            info.get_recommended_for_type.return_value = []
            apps, current, _ = defaults.handlers(("text/plain",))
        self.assertEqual(apps, {"custom.desktop": app})
        self.assertIs(current, app)
        app.set_as_default_for_type.return_value = False
        with self.assertRaisesRegex(ValueError, "text/plain"):
            defaults.set_handlers(app, ("text/plain",))

    def test_terminal_binding(self):
        app = Mock()
        app.get_filename.return_value = "/a folder/martino's terminal.desktop"
        app.get_executable.return_value = "foot"
        apps = {"foot.desktop": app}
        config = "# Meta+Return = exec something\nMeta+Return = exec 'foot'\nMeta+T = toggle-tile\n"
        self.assertIs(defaults.terminal_choice(config, apps), app)
        updated = defaults.terminal_config(config, app)
        self.assertIn("exec seatwave-launch ", updated)
        self.assertIs(defaults.terminal_choice(updated, apps), app)
        legacy = updated.replace("seatwave-launch", "mpx-launch")
        self.assertIs(defaults.terminal_choice(legacy, apps), app)
        self.assertEqual(updated.splitlines()[::2], config.splitlines()[::2])
        for custom in ("# Meta+Return = exec foot", "Meta+Return = exec foot -T Work", "Meta+Return = close"):
            self.assertIsNone(defaults.terminal_choice(custom, apps))


if __name__ == "__main__":
    unittest.main()
