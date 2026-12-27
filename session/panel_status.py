"""Publish panel layouts and live widgets for JrWM without blocking GTK."""
import base64
import calendar
from datetime import datetime
import json
import os
from pathlib import Path
import re
import subprocess
import threading

import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, Gio, GLib

import appearance
from displays import save_file


def command(*args):
    try:
        result = subprocess.run(args, capture_output=True, timeout=1, text=True,
                                env={**os.environ, "LC_ALL": "C"})
        return result.stdout.strip() if result.returncode == 0 else ""
    except (OSError, subprocess.TimeoutExpired, UnicodeError):
        return ""


def pins(ids):
    for app_id in ids:
        app = appearance.app_info(app_id)
        if app and app.get_filename():
            icon = appearance.icon(app)
            yield dict(icon=icon.get_names()[0] if isinstance(icon, Gio.ThemedIcon) else icon.to_string(),
                       tip=app.get_display_name(), click=["mpx-launch", app.get_filename()],
                       right=["mpx-settings", "--panel"])


def batteries():
    for path in sorted(Path("/sys/class/power_supply").glob("*")):
        try:
            if (path / "type").read_text().strip() != "Battery":
                continue
            capacity = int((path / "capacity").read_text())
            state = (path / "status").read_text().strip()
        except (OSError, ValueError):
            continue
        icon = "󰂄" if state == "Charging" else ""[min(4, capacity // 23)]
        yield dict(text=f"{icon} {capacity}%", width=74, tip=f"{path.name} · {state}")


def sample(keys):
    status = {}
    if "network" in keys:
        interfaces = [p.name for p in Path("/sys/class/net").glob("*") if p.name != "lo"
                      and connected(p)]
        wireless = any((Path("/sys/class/net") / name / "wireless").exists() for name in interfaces)
        status["network"] = [dict(text="" if wireless else "󰈀" if interfaces else "󰤭",
                                  tip=", ".join(interfaces) or "Disconnected",
                                  click=["nm-connection-editor"])]
    if "battery" in keys:
        status["battery"] = list(batteries())
    if "pulseaudio" in keys:
        sink = "@DEFAULT_SINK@"
        volume = re.search(r"\d+%", command("pactl", "get-sink-volume", sink))
        muted = command("pactl", "get-sink-mute", sink).endswith("yes")
        level = volume.group() if volume else ""
        status["pulseaudio"] = [dict(text="󰖁" if muted else f" {level}", width=66,
                                      tip="Muted" if muted else f"Volume · {level}" if level else "Volume unavailable",
                                      click=["pavucontrol"], right=["pactl", "set-sink-mute", sink, "toggle"],
                                      up=["pactl", "set-sink-volume", sink, "+5%"],
                                      down=["pactl", "set-sink-volume", sink, "-5%"])]
    if "custom/notifications" in keys:
        count = command("swaync-client", "-c")
        dnd = command("swaync-client", "-D") == "true"
        status["custom/notifications"] = [
            dict(text="" if dnd else "" if count and count != "0" else "",
                 tip="Do Not Disturb" if dnd else f"Notifications · {count or '0'}",
                 click=["swaync-client", "-t"], right=["swaync-client", "-d"])]
    return status


def connected(path):
    try:
        return (path / "operstate").read_text().strip() == "up"
    except OSError:
        return False


WATCHER = "org.kde.StatusNotifierWatcher"
ITEM = "org.kde.StatusNotifierItem"
WATCH_PATH = "/StatusNotifierWatcher"
WATCH_XML = f"""<node><interface name="{WATCHER}">
    <method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
    <method name="RegisterStatusNotifierHost"><arg type="s" direction="in"/></method>
    <property name="RegisteredStatusNotifierItems" type="as" access="read"/>
    <property name="IsStatusNotifierHostRegistered" type="b" access="read"/>
    <property name="ProtocolVersion" type="i" access="read"/>
    <signal name="StatusNotifierItemRegistered"><arg type="s"/></signal>
    <signal name="StatusNotifierItemUnregistered"><arg type="s"/></signal>
    <signal name="StatusNotifierHostRegistered"/>
</interface></node>"""


def tray_icon(pixmaps):
    """Convert the closest StatusNotifier ARGB image to a 22px RGBA icon."""
    choices = [(w, h, data) for w, h, data in pixmaps
               if 0 < w <= 512 and 0 < h <= 512 and len(data) == 4*w*h]
    if not choices:
        return "application-x-executable"
    w, h, data = min(choices, key=lambda p: abs(p[0]-22))
    rgba = bytearray(data)
    rgba[0::4], rgba[1::4], rgba[2::4], rgba[3::4] = rgba[1::4], rgba[2::4], rgba[3::4], rgba[0::4]
    image = GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(bytes(rgba)), GdkPixbuf.Colorspace.RGB,
                                           True, 8, w, h, w*4)
    image = image.scale_simple(22, 22, GdkPixbuf.InterpType.BILINEAR)
    return "rgba:" + base64.b64encode(image.get_pixels()).decode("ascii")


class Tray:
    """Host StatusNotifier items once, even when several panels show them."""
    def __init__(self, changed):
        self.changed = changed
        self.items = {}
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION)
        self.info = Gio.DBusNodeInfo.new_for_xml(WATCH_XML)
        self.bus.register_object(WATCH_PATH, self.info.interfaces[0], self.register, self.prop, None)
        self.owner = Gio.bus_own_name_on_connection(self.bus, WATCHER, Gio.BusNameOwnerFlags.NONE,
                                                     None, None)

    def prop(self, bus, sender, path, interface, name):
        return {"RegisteredStatusNotifierItems": GLib.Variant("as", list(self.items)),
                "IsStatusNotifierHostRegistered": GLib.Variant("b", True),
                "ProtocolVersion": GLib.Variant("i", 0)}[name]

    def register(self, bus, sender, path, interface, method, params, invocation):
        value, = params.unpack()
        if method == "RegisterStatusNotifierItem":
            name, obj = (sender, value) if value.startswith("/") else (value, "/StatusNotifierItem")
            if not Gio.dbus_is_name(name) or not GLib.Variant.is_object_path(obj):
                invocation.return_dbus_error("org.freedesktop.DBus.Error.InvalidArgs", "Invalid item")
                return
            key = name + obj
            if key not in self.items:
                self.items[key] = None
                Gio.DBusProxy.new(bus, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None, name, obj,
                                  ITEM, None, self.ready, key)
                self.signal("Registered", key)
        invocation.return_value(None)

    def signal(self, event, key):
        self.bus.emit_signal(None, WATCH_PATH, WATCHER, "StatusNotifierItem" + event,
                             GLib.Variant("(s)", (key,)))

    def ready(self, source, result, key):
        try:
            proxy = Gio.DBusProxy.new_finish(result)
        except GLib.Error:
            self.remove(key)
            return
        self.items[key] = proxy
        proxy.connect("notify::g-name-owner", lambda p, _: self.owner_changed(key, p))
        proxy.connect("g-properties-changed", lambda *_: self.changed())
        proxy.connect("g-signal", self.refresh)
        self.owner_changed(key, proxy)

    def owner_changed(self, key, proxy):
        if not proxy.get_name_owner():
            self.remove(key)
        else:
            self.changed()

    def remove(self, key):
        self.items.pop(key, None)
        self.signal("Unregistered", key)
        self.changed()

    def refresh(self, proxy, sender, signal, params):
        if signal in ("NewIcon", "NewStatus", "NewTitle"):
            proxy.call("org.freedesktop.DBus.Properties.GetAll", GLib.Variant("(s)", (ITEM,)),
                       Gio.DBusCallFlags.NONE, 1500, None, self.refreshed)

    def refreshed(self, proxy, result):
        try:
            values = proxy.call_finish(result).get_child_value(0)
        except GLib.Error:
            return
        for key in ("IconName", "IconPixmap", "Title", "Status"):
            proxy.set_cached_property(key, values.lookup_value(key, None))
        self.changed()

    def widgets(self):
        for proxy in self.items.values():
            if not proxy:
                continue

            def prop(key):
                value = proxy.get_cached_property(key)
                return value.unpack() if value else ""

            if prop("Status") == "Passive":
                continue
            args = ["gdbus", "call", "--session", "--dest", proxy.get_name(), "--object-path",
                    proxy.get_object_path(), "--method"]
            yield dict(icon=prop("IconName") or tray_icon(prop("IconPixmap")),
                       tip=prop("Title") or prop("Id") or proxy.get_name(),
                       click=[*args, ITEM + ".Activate", "0", "0"],
                       right=[*args, ITEM + ".ContextMenu", "0", "0"])


class Panels:
    def __init__(self):
        display = Path(os.getenv("WAYLAND_DISPLAY", "default")).name
        self.path = Path(GLib.get_user_runtime_dir()) / "mpx-panels" / display / "panels.json"
        self.last = None
        self.status = {}
        self.busy = False
        try:
            self.tray = Tray(self.tray_changed)
        except GLib.Error:
            self.tray = None
        GLib.timeout_add_seconds(1, self.tick)

    def configure(self, layouts, ids):
        self.layouts = layouts
        self.keys = {key for layout in layouts.values() for bar in layout["bars"]
                     if bar.get("enabled", True) for side in appearance.SIDES for key in bar[side]}
        self.status["pins"] = list(pins(ids))
        self.next_sample = 0
        self.tick()

    def tick(self):
        now = datetime.now()
        if "clock" in self.keys:
            for key, fmt in (("clock", "%H:%M"), ("clock12", "%I:%M %p")):
                self.status[key] = [dict(text=now.strftime("%a, %b %d   " + fmt), width=184,
                                         tip=calendar.month(now.year, now.month).rstrip(),
                                         click=["mpx-settings", "--panel"])]
        self.publish()
        if not self.busy and GLib.get_monotonic_time() >= self.next_sample:
            self.busy = True
            self.next_sample = GLib.get_monotonic_time() + 4_000_000
            threading.Thread(target=self.poll, args=(self.keys,), daemon=True).start()
        return True

    def poll(self, keys):
        data = {}
        try:
            data = sample(keys)
        finally:
            GLib.idle_add(self.sampled, data)

    def sampled(self, data):
        self.busy = False
        self.status.update(data)
        self.publish()

    def tray_changed(self):
        self.status["tray"] = list(self.tray.widgets())
        self.publish()

    def publish(self):
        data = json.dumps(dict(panel_profiles=self.layouts, status=self.status))
        if self.last != data:
            save_file(self.path, data)
            self.last = data
