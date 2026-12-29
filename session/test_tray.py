"""Exercise tray click routing without touching the live desktop."""
from pathlib import Path
import runpy
import unittest
from unittest.mock import Mock, patch

from gi.repository import Gio, GLib

from panel_status import Tray

tray = runpy.run_path(str(Path(__file__).with_name("seatwave-tray")))


class TestTray(unittest.TestCase):
    def widget(self, path="/StatusNotifierItem", menu="/MenuBar", menu_only=False):
        host = Tray.__new__(Tray)
        proxy = Mock()
        proxy.get_name.return_value = ":1.123"
        proxy.get_object_path.return_value = path
        props = {"Menu": GLib.Variant("o", menu), "IconName": GLib.Variant("s", "test"),
                 "ItemIsMenu": GLib.Variant("b", menu_only)}
        proxy.get_cached_property.side_effect = props.get
        host.items = {"test": proxy}
        return next(host.widgets())

    def invoke(self, command, fail=False):
        bus = Mock()
        bus.call_sync.return_value = GLib.Variant("()", ())
        if fail:
            bus.call_sync.side_effect = GLib.Error("Unsupported")
        popup = Mock()
        with patch.object(Gio, "bus_get_sync", return_value=bus), \
                patch.dict(tray["main"].__globals__, popup=popup):
            tray["main"](command[1:] + ["X11-2", "-320", "700", "960", "0", "44", "bottom"])
        return bus.call_sync, popup

    def test_activation_and_native_context_menu(self):
        for key, method in [("click", "Activate"), ("right", "ContextMenu")]:
            call, popup = self.invoke(self.widget(menu="/NO_DBUSMENU")[key])
            self.assertEqual(call.call_args.args[3], method)
            self.assertEqual(call.call_args.args[4].unpack(), (-320, 700))
            popup.assert_not_called()

    def test_exported_menu(self):
        for widget, key in [(self.widget(), "right"), (self.widget(menu_only=True), "click"),
                            (self.widget("/org/ayatana/NotificationItem/test"), "click")]:
            call, popup = self.invoke(widget[key])
            call.assert_not_called()
            self.assertEqual(popup.call_args.args[2:], ("/MenuBar", "X11-2", 960, 0, 44, True))
        _, popup = self.invoke(self.widget()["click"], fail=True)
        popup.assert_called_once()

    def test_menu_event(self):
        bus = Mock()
        tray["select"](bus, ":1.123", "/MenuBar", 19)
        args = bus.call_sync.call_args.args
        self.assertEqual(args[3], "Event")
        self.assertEqual(args[4].unpack()[:3], (19, "clicked", 0))


if __name__ == "__main__":
    unittest.main()
