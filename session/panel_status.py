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
import power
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
                       tip=app.get_display_name(), click=["seatwave-launch", app.get_filename()],
                       right=["seatwave-settings", "--panel"])


def batteries(root=Path("/sys/class/power_supply")):
    plugged = power.source(root) == "ac"
    alerts = power.read()[power.context(power.laptop())].get("alerts", power.ALERT_DEFAULTS)
    for path, capacity, state in power.battery_readings(root):
        if capacity is None:
            continue
        level = power.battery_level(alerts, capacity)
        limit = power.supply_value(path, "charge_control_end_threshold")
        icon = ""[min(4, (capacity + 12) // 25)]
        if state == "Charging":
            icon = "󰂄"
        elif plugged and state != "Discharging":
            icon = ""
            if limit.isdigit() and capacity >= int(limit) and int(limit) < 100:
                state = f"Plugged in · Charge limit {limit}%"
            else:
                state = "Plugged in · " + (state or "On AC power")
        warning = {"normal": "", "low": "Low battery · ", "critical": "Critical battery · "}[level]
        yield dict(short=icon, text=f"{icon} {capacity}%", width=68, click=["seatwave-settings", "--power"],
                   battery_level=level, tip=f"{warning}{path.name} · {state} · {capacity}%")


def calendar_command(app_id):
    app = (appearance.app_info(app_id) if app_id else
           Gio.AppInfo.get_default_for_type("text/calendar", False))
    if not app and not app_id:
        app = appearance.app_info("org.gnome.Calendar.desktop")
    if isinstance(app, appearance.GioUnix.DesktopAppInfo) and app.get_filename():
        return ["seatwave-launch", app.get_filename()]
    return ["seatwave-settings", "--panel"]


def clocks(now, command=None):
    tip = calendar.month(now.year, now.month).rstrip()
    return {key: [dict(short=now.strftime(fmt), text=now.strftime("%d %b  " + fmt), width=width, tip=tip,
                       click=command or ["seatwave-settings", "--panel"],
                       right=["seatwave-settings", "--panel"])]
            for key, fmt, width in (("clock", "%H:%M", 116), ("clock12", "%I:%M %p", 138))}


def sample(keys):
    status = {}
    if "quick" in keys:
        status["quick"] = [dict(text="", width=38, tip="Quick settings",
                                click=["seatwave-quick"], right=["seatwave-settings"])]
    if "network" in keys:
        interfaces = [p.name for p in Path("/sys/class/net").glob("*") if p.name != "lo"
                      and connected(p)]
        wireless = any((Path("/sys/class/net") / name / "wireless").exists() for name in interfaces)
        status["network"] = [dict(text="" if wireless else "󰈀" if interfaces else "󰤭",
                                  tip=", ".join(interfaces) or "Disconnected",
                                  click=["seatwave-devices", "network"], right=["nm-connection-editor"])]
    if "bluetooth" in keys:
        match = re.search(r"Powered: (yes|no)", command("bluetoothctl", "show"))
        on = match and match[1] == "yes"
        tip = "Bluetooth on" if on else "Bluetooth off" if match else "Bluetooth unavailable"
        status["bluetooth"] = [dict(text="" if on else "󰂲", width=36, tip=tip,
                                    click=["seatwave-devices", "bluetooth"], right=["blueman-manager"])]
    if "brightness" in keys:
        level = re.search(r"\d+%", command("brightnessctl", "-c", "backlight", "-m"))
        ctl = ["brightnessctl", "-c", "backlight", "-n", "set"]
        status["brightness"] = [dict(text="󰃠", width=36, percent=level[0] if level else "",
                                     tip="Brightness · " + level[0] if level else "Backlight unavailable",
                                     click=["seatwave-devices", "brightness"], right=["seatwave-settings", "--displays"],
                                     up=ctl+["+5%"], down=ctl+["5%-"])]
    if "battery" in keys:
        status["battery"] = list(batteries())
    if "pulseaudio" in keys:
        sink = "@DEFAULT_SINK@"
        volume = re.search(r"\d+%", command("pactl", "get-sink-volume", sink))
        muted = command("pactl", "get-sink-mute", sink).endswith("yes")
        level = volume.group() if volume else ""
        tip = f"Volume · {level}" if level else "Volume unavailable"
        icon = "󰖁" if muted else ""
        status["pulseaudio"] = [dict(text=icon, width=36, detailed=f"{icon} {level}",
                                      tip="Muted" if muted else tip,
                                      percent=level, muted=muted, click=["seatwave-volume"], right=["pavucontrol"],
                                      up=["pactl", "set-sink-volume", sink, "+5%"],
                                      down=["pactl", "set-sink-volume", sink, "-5%"])]
    return status


def bell(count, dnd):
    return dict(text="" if dnd else "" if count else "",
                tip="Do Not Disturb" if dnd else f"Notifications · {count}",
                click=["swaync-client", "-t"], right=["swaync-client", "-d"])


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
        for key in ("IconName", "IconPixmap", "Title", "Status", "Menu", "ItemIsMenu"):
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
            menu = prop("Menu")
            if menu in ("/", "/NO_DBUSMENU"):
                menu = ""
            args = ["seatwave-tray", proxy.get_name(), proxy.get_object_path(), menu]
            menu_only = prop("ItemIsMenu") or proxy.get_object_path().startswith("/org/ayatana/")
            yield dict(icon=prop("IconName") or tray_icon(prop("IconPixmap")),
                       tip=prop("Title") or prop("Id") or proxy.get_name(),
                       click=[*args, "menu" if menu and menu_only else "activate"],
                       right=[*args, "menu"])



class Panels:
    def __init__(self):
        display = Path(os.getenv("WAYLAND_DISPLAY", "default")).name
        self.path = Path(GLib.get_user_runtime_dir()) / "seatwave-panels" / display / "panels.json"
        self.last = None
        self.scroll, self.magnet_distance, self.effects = False, 12, {}
        self.accent = appearance.highlight("Ocean")
        self.decoration_style = appearance.DEFAULTS["decoration_style"]
        self.animations = True
        self.animation_speed = 100
        self.workspaces = 9
        self.canvas, self.canvas_grid, self.mosaic = False, 10, False
        self.canvas_grid_enabled = True
        self.status = {"custom/notifications": [bell(0, False)]}
        self.busy = False
        self.count = 0
        self.calendar_app = ""
        self.app_monitor = Gio.AppInfoMonitor.get()
        self.app_monitor.connect("changed", self.refresh_calendar)
        self.dnd = False
        try:
            self.tray = Tray(self.tray_changed)
        except GLib.Error:
            self.tray = None
        # Wait for our themed daemon instead of triggering D-Bus auto-start.
        Gio.bus_watch_name(Gio.BusType.SESSION, "org.erikreider.swaync.cc",
                           Gio.BusNameWatcherFlags.NONE, self.watch_bell, None)
        GLib.timeout_add_seconds(1, self.tick)

    def refresh_calendar(self, *_):
        self.calendar = calendar_command(self.calendar_app)

    def watch_bell(self, bus, name, owner):
        for signal in ("Subscribe", "SubscribeV2"):
            bus.signal_subscribe(owner, name, signal, None, None,
                                 Gio.DBusSignalFlags.NONE, self.bell_changed)
        for method in ("NotificationCount", "GetDnd"):
            bus.call(owner, "/org/erikreider/swaync/cc", name, method, None, None,
                     Gio.DBusCallFlags.NO_AUTO_START, 1500, None, self.bell_initial, method)

    def bell_initial(self, bus, result, method):
        try:
            value, = bus.call_finish(result).unpack()
        except GLib.Error:
            return
        if method == "NotificationCount":
            self.count = value
        else:
            self.dnd = value
        self.update_bell()

    def bell_changed(self, bus, sender, path, interface, signal, values):
        self.count, self.dnd = values.unpack()[:2]
        self.update_bell()

    def update_bell(self):
        self.status["custom/notifications"] = [bell(self.count, self.dnd)]
        self.publish()

    def configure(self, layouts, ids, calendar_app="", animations=True, animation_speed=100, workspaces=9,
                  canvas=False, canvas_grid=10, mosaic=False, scroll=False, magnet_distance=12, effects=None,
                  accent="Ocean", accent_color="", decoration_style="compact", canvas_grid_enabled=True):
        self.decoration_style = decoration_style
        self.accent = appearance.highlight(accent, accent_color)
        self.scroll = scroll and not (mosaic or canvas)
        self.magnet_distance = magnet_distance
        self.effects = effects or {}
        self.mosaic = mosaic and not canvas
        self.canvas = canvas
        self.canvas_grid = 5 if canvas_grid == 5 else 10
        self.canvas_grid_enabled = canvas_grid_enabled
        self.canvas_drags = {}
        self.workspaces = 1 if canvas else workspaces
        self.animation_speed = animation_speed
        self.animations = animations
        self.calendar_app = calendar_app
        self.refresh_calendar()
        self.layouts = layouts
        self.keys = {key for layout in layouts.values() for bar in layout["bars"]
                     if bar.get("enabled", True) for side in appearance.SIDES for key in bar[side]}
        self.status["pins"] = list(pins(ids))
        self.next_sample = 0
        self.tick()

    def tick(self):
        now = datetime.now()
        if "clock" in self.keys:
            self.status.update(clocks(now, self.calendar))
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
        data = json.dumps(dict(panel_profiles=self.layouts, status=self.status, tab_accent=int(self.accent[1:], 16),
                               decoration_style=self.decoration_style,
                               animations=self.animations, animation_speed=self.animation_speed,
                               scroll=self.scroll, magnet_distance=self.magnet_distance, effects=self.effects,
                               workspaces=self.workspaces, canvas=self.canvas, mosaic=self.mosaic,
                               canvas_grid=self.canvas_grid, canvas_grid_enabled=self.canvas_grid_enabled,
                               canvas_drags=self.canvas_drags))
        if self.last != data:
            save_file(self.path, data)
            self.last = data
