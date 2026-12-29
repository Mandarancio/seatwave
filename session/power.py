"""Per-session idle, energy profile and laptop lid policies."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

from gi.repository import Gio, GLib

import displays

PATH = displays.CONFIG / "power.json"
LOGIN = "org.freedesktop.login1"
MANAGER = "/org/freedesktop/login1"
LIMITS = (0, 1, 2, 5, 10, 15, 20, 30, 45, 60, 90, 120)
PROFILES = {"keep": "Unchanged", "power-saver": "Power saver", "balanced": "Balanced",
            "performance": "Performance"}
SLEEP = {"suspend": "Suspend", "hibernate": "Hibernate",
         "suspend-then-hibernate": "Suspend then hibernate"}
CLOSE = {"system": "System default", "ignore": "Do nothing", "lock": "Lock screen",
         **SLEEP, "external": "External screen only"}
OPEN = {"ignore": "Do nothing", "lock": "Lock screen", "restore": "Restore display layout",
        "power": "Reapply power settings"}
BATTERY_ACTIONS = {"ignore": "Status only", "notify": "Notify only", "power-saver": "Power saver",
                   "lock": "Lock screen", **SLEEP}
ALERT_DEFAULTS = dict(low=20, critical=5, low_action="power-saver", critical_action="suspend")
SOURCE_DEFAULTS = dict(profile="keep", brightness=0, lock=10, idle=0, sleep="suspend", close="system")
CONTEXTS = {"laptop": "Laptop", "external": "Laptop with external display", "desktop": "Desktop PC"}
INTERNAL = ("eDP", "LVDS", "DSI")
ERRORS = (OSError, ValueError, KeyError, subprocess.SubprocessError, GLib.Error)


def laptop(sysroot=Path("/sys"), lid=Path("/proc/acpi/button/lid")):
    if any(lid.glob("*/state")):
        return True
    try:
        if int((sysroot / "class/dmi/id/chassis_type").read_text()) in (8, 9, 10, 14, 30, 31, 32):
            return True
    except (OSError, ValueError):
        pass
    return any(name.startswith(INTERNAL) for name in connected(sysroot / "class/drm"))


def connected(root):
    for path in root.glob("card*-*/status"):
        try:
            if path.read_text().strip() == "connected":
                yield path.parent.name.partition("-")[2]
        except OSError:
            continue


def context(portable, root=Path("/sys/class/drm")):
    if not portable:
        return "desktop"
    if any(not name.startswith((*INTERNAL, "Writeback", "Virtual")) for name in connected(root)):
        return "external"
    return "laptop"


def preferences(data):
    data = data if isinstance(data, dict) else {}
    return {name: policy(data.get(name), name) for name in CONTEXTS}


def policy(data, name):
    data = data if isinstance(data, dict) else {}
    prefs = {"open": data.get("open") if data.get("open") in tuple(OPEN) else "ignore"}
    limits = data.get("limits")
    prefs["limits"] = {name: n for name, n in limits.items()
                       if type(n) is int and 0 <= n <= 100} if isinstance(limits, dict) else {}
    allowed = dict(profile=tuple(PROFILES), brightness=(0, *range(5, 101, 5)),
                   lock=LIMITS, idle=LIMITS, sleep=tuple(SLEEP), close=tuple(CLOSE))
    for source in (("ac",) if name == "desktop" else ("ac", "battery")):
        row = data.get(source)
        row = row if isinstance(row, dict) else {}
        prefs[source] = {key: row[key] if type(row.get(key)) is type(default) and
                         row[key] in allowed[key] else default for key, default in SOURCE_DEFAULTS.items()}
    if name != "desktop":
        alerts = data.get("alerts")
        alerts = alerts if isinstance(alerts, dict) else {}
        levels = prefs["alerts"] = ALERT_DEFAULTS.copy()
        low, critical = alerts.get("low", levels["low"]), alerts.get("critical", levels["critical"])
        if type(low) is int and type(critical) is int and 1 <= critical < low <= 100:
            levels.update(low=low, critical=critical)
        for key in ("low_action", "critical_action"):
            if alerts.get(key) in tuple(BATTERY_ACTIONS):
                levels[key] = alerts[key]
    else:
        prefs["open"] = "ignore"
        prefs["ac"]["close"] = "system"
        prefs["limits"] = {}
    return prefs


def read():
    try:
        return preferences(json.loads(PATH.read_text()))
    except (OSError, ValueError):
        return preferences({})


def supply_value(path, key):
    try:
        return (path / key).read_text().strip()
    except OSError:
        return ""


def supplies(root):
    return [p for p in sorted(root.glob("*")) if supply_value(p, "scope") != "Device"
            and supply_value(p, "present") != "0"]


def source(root=Path("/sys/class/power_supply")):
    devices = supplies(root)
    if any(supply_value(d, "type") != "Battery" and supply_value(d, "online") == "1" for d in devices):
        return "ac"
    packs = [d for d in devices if supply_value(d, "type") == "Battery"]
    if any(supply_value(d, "status") == "Charging" for d in packs):
        return "ac"
    return "battery" if packs else "ac"


def battery_readings(root=Path("/sys/class/power_supply")):
    for path in supplies(root):
        if supply_value(path, "type") != "Battery":
            continue
        level = supply_value(path, "capacity")
        capacity = int(level) if level.isdecimal() and int(level) <= 100 else None
        yield path, capacity, supply_value(path, "status")


def remaining(root=Path("/sys/class/power_supply")):
    # Never sleep because a peripheral or one of several packs is empty.
    packs = list(battery_readings(root))
    if not any(state == "Discharging" for _, _, state in packs):
        return None
    if any(level is None or state == "Charging" for _, level, state in packs):
        return None
    weights = [supply_value(path, "energy_full") for path, _, _ in packs]
    if not all(weight.isdecimal() and int(weight) > 0 for weight in weights):
        weights = [1] * len(packs)
    total = sum(level * int(weight) for (_, level, _), weight in zip(packs, weights))
    return round(total / sum(map(int, weights)))


def battery_level(alerts, percent):
    if percent is not None:
        for level in ("critical", "low"):
            if percent <= alerts[level]:
                return level
    return "normal"


def current_profile():
    try:
        return subprocess.check_output(["powerprofilesctl", "get"], text=True, timeout=2).strip()
    except ERRORS:
        return None


def idle_command(row):
    args = ["swayidle", "-w"]
    if row["lock"]:
        args.extend(["timeout", str(60*row["lock"]), "seatwave-lock"])
    if row["idle"]:
        mode = row["sleep"]
        args.extend(["timeout", str(60*row["idle"]),
                     f'test "$(loginctl show-session self -p Active --value)" = yes && systemctl {mode}'])
    return args if len(args) > 2 else []


def energy_commands(row):
    if row["profile"] != "keep":
        yield ["powerprofilesctl", "set", row["profile"]]
    if row["brightness"]:
        yield ["brightnessctl", "-q", "-c", "backlight", "set", f'{row["brightness"]}%']


def thresholds(root=Path("/sys/class/power_supply")):
    devices = {}
    for path in sorted(root.glob("*/charge_control_end_threshold")):
        try:
            if (path.parent / "type").read_text().strip() == "Battery":
                devices[path.parent.name] = (path, int(path.read_text()))
        except (OSError, ValueError):
            continue
    return devices


def apply_limits(limits, root=Path("/sys/class/power_supply")):
    # Only use kernel-discovered attributes. Config keys never form paths.
    for name, (path, old) in thresholds(root).items():
        value = limits.get(name)
        if type(value) is int and 1 <= value <= 100 and value != old:
            path.write_text(f"{value}\n")
            if int(path.read_text()) != value:
                raise ValueError(f"{name} did not accept {value}%")


def can_sleep(mode):
    method = "Can" + "".join(word.title() for word in mode.split("-"))
    try:
        bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)
        result = bus.call_sync(LOGIN, MANAGER, LOGIN+".Manager", method, None, None,
                               Gio.DBusCallFlags.NONE, 1500, None)
        return result.unpack()[0] in ("yes", "challenge")
    except GLib.Error:
        return False


def external_only(heads):
    internal = [name for name in heads if name.startswith(INTERNAL)]
    if not any(heads[name]["enabled"] for name in internal):
        return False
    if not any(head["enabled"] for name, head in heads.items() if name not in internal):
        return False
    for name in internal:
        heads[name]["enabled"] = False
    return True


def run(args):
    try:
        subprocess.run(args, timeout=5, check=True)
    except ERRORS as exc:
        print(f"Power action failed: {exc}", file=sys.stderr, flush=True)


class Manager:
    def __init__(self):
        self.idle = self.inhibitor = self.bus = None
        self.active = self.closed = self.saved_layout = None
        self.policy = self.prefs = self.session = None
        self.source = self.context = None
        self.triggered = set()
        self.saving = False
        self.previous_profile = None
        self.portable = laptop()
        self.last_error = None
        self.refresh()
        GLib.timeout_add_seconds(2, self.refresh)

    def connect(self):
        bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)
        session, = bus.call_sync(LOGIN, MANAGER, LOGIN+".Manager", "GetSession",
                                 GLib.Variant("(s)", (os.getenv("XDG_SESSION_ID", ""),)),
                                 None, Gio.DBusCallFlags.NONE, 1500, None).unpack()
        self.session = session
        self.bus = bus
        bus.signal_subscribe(LOGIN, LOGIN+".Manager", "PrepareForSleep", MANAGER,
                             None, Gio.DBusSignalFlags.NONE, self.sleep_changed)
        for path in (session, MANAGER):
            bus.signal_subscribe(LOGIN, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                 path, None, Gio.DBusSignalFlags.NONE, self.changed)

    def sleep_changed(self, bus, sender, path, interface, name, args):
        if not args.unpack()[0]:
            self.prefs = None
            self.refresh()

    def changed(self, bus, sender, path, interface, name, args):
        _, values, invalid = args.unpack()
        if {"Active", "LidClosed"}.intersection(values.keys() | set(invalid)):
            self.refresh()

    def get(self, path, interface, key):
        return self.bus.call_sync(LOGIN, path, "org.freedesktop.DBus.Properties", "Get",
                                  GLib.Variant("(ss)", (LOGIN+"."+interface, key)), None,
                                  Gio.DBusCallFlags.NONE, 1500, None).unpack()[0]

    def inhibit(self):
        result, fds = self.bus.call_with_unix_fd_list_sync(
            LOGIN, MANAGER, LOGIN+".Manager", "Inhibit",
            GLib.Variant("(ssss)", ("handle-lid-switch", "Seatwave", "Configured lid actions", "block")),
            None, Gio.DBusCallFlags.NONE, 1500, None, None)
        self.inhibitor = fds.get(result.unpack()[0])

    def release(self):
        if self.inhibitor is not None:
            os.close(self.inhibitor)
            self.inhibitor = None

    def stop_idle(self):
        if self.idle is not None:
            self.idle.terminate()
            self.idle.wait()
            self.idle = None

    def apply_energy(self, row):
        for command in energy_commands(row):
            run(command)

    def restore(self):
        if self.saved_layout is not None:
            heads = displays.read()
            displays.apply(displays.restore(heads, self.saved_layout))
            self.saved_layout = None

    def lid_action(self, closed, prefs, row):
        action = row["close"] if closed else prefs["open"]
        if closed and self.inhibitor is None:
            return
        if not closed:
            self.restore()
        if action == "lock":
            run(["seatwave-lock"])
        elif action in SLEEP:
            run(["systemctl", action])
        elif action == "external":
            try:
                heads = displays.read()
                saved = displays.profile(heads)
                if external_only(heads):
                    displays.apply(heads)
                    self.saved_layout = saved
                    return
            except ERRORS:
                run(["seatwave-lock"])
                raise
            run(["seatwave-lock"])
        elif action == "restore" and displays.PROFILE.exists():
            displays.apply(displays.restore(displays.read(), json.loads(displays.PROFILE.read_text())))
        elif action == "power":
            self.apply_energy(row)

    def battery_profile(self, prefs, supply, percent):
        alerts = prefs.get("alerts", {})
        if supply == "ac":
            self.triggered.clear()
            percent = None
        elif percent is None:
            return

        level = battery_level(alerts, percent)
        saver = supply == "battery" and (
            (level != "normal" and alerts["low_action"] == "power-saver") or
            (level == "critical" and alerts["critical_action"] == "power-saver"))
        if saver and not self.saving:
            self.previous_profile = current_profile()
            self.saving = True
        elif not saver and self.saving:
            if (prefs[supply]["profile"] == "keep" and self.previous_profile in PROFILES
                    and self.previous_profile != "keep" and current_profile() == "power-saver"):
                run(["powerprofilesctl", "set", self.previous_profile])
            self.previous_profile = None
            self.saving = False

    def battery_alert(self, alerts, percent):
        level = battery_level(alerts, percent)
        for key in ("critical", "low"):
            if percent >= alerts[key]+2:
                self.triggered.discard(key)
        if level == "normal" or level in self.triggered:
            return
        # Mark before requesting sleep. Resume refreshes the policy and
        # must not immediately send the machine back to sleep.
        self.triggered.add(level)
        if level == "critical":
            self.triggered.add("low")
        action = alerts[level+"_action"]
        if action == "ignore":
            return
        if shutil.which("notify-send"):
            title = "Critical battery" if level == "critical" else "Low battery"
            run(["notify-send", "-u", "critical" if level == "critical" else "normal",
                 title, f"{percent}% remaining · {BATTERY_ACTIONS[action]}"])
        if action == "lock":
            run(["seatwave-lock"])
        elif action in SLEEP:
            # AC can return while the notification service is responding.
            if source() == "battery":
                run(["systemctl", action])
            else:
                self.triggered.clear()

    def update(self, prefs, supply, active, closed, percent=None):
        row = prefs[supply]
        if active:
            self.battery_profile(prefs, supply, percent)
            if self.saving:
                row = dict(row, profile="power-saver")
        if active and (not self.active or supply != self.source or self.prefs is None or
                       any(row[k] != self.policy[k] for k in ("profile", "brightness"))):
            self.apply_energy(row)
        if active and (not self.active or self.prefs is None or self.prefs["limits"] != prefs["limits"]):
            try:
                apply_limits(prefs["limits"])
            except (OSError, ValueError) as exc:
                print(f"Charge limit unavailable: {exc}", file=sys.stderr, flush=True)
        before = self.closed
        self.active, self.source, self.policy = active, supply, row
        self.closed = closed if active else None
        if not active:
            self.release()
            return
        if supply == "battery" and percent is not None:
            self.battery_alert(prefs["alerts"], percent)
        # The default leaves ownership with logind. Never replay a close at
        # login, on a VT switch or when a preference changes.
        if row["close"] != "system" and self.inhibitor is None:
            self.inhibit()
        elif row["close"] == "system" and not closed:
            self.release()
        if before is not None and before != closed:
            self.lid_action(closed, prefs, row)
        elif not closed and self.saved_layout:
            self.restore()

    def refresh(self):
        name = context(self.portable)
        prefs = read()[name]
        supply = source() if self.portable else "ac"
        if name != self.context:
            self.prefs = None
            self.context = name
        args = idle_command(prefs[supply])
        if self.idle and (self.idle.args != args or self.idle.poll() is not None):
            self.stop_idle()
        if args and not self.idle and shutil.which("swayidle"):
            self.idle = subprocess.Popen(args)
        try:
            if self.bus is None:
                self.connect()
            active = self.get(self.session, "Session", "Active")
            closed = self.portable and self.get(MANAGER, "Manager", "LidClosed")
        except ERRORS as exc:
            self.release()
            self.active = self.closed = None
            if self.bus and self.bus.is_closed():
                self.bus = None
            self.report(exc)
            return True
        try:
            if active and name != "external" and self.saved_layout:
                self.restore()
            self.update(prefs, supply, active, closed, remaining() if active and supply == "battery" else None)
            self.last_error = None
        except ERRORS as exc:
            self.report(exc)
        self.prefs = prefs
        return True

    def report(self, exc):
        if self.last_error != str(exc):
            print(f"Power management unavailable: {exc}", file=sys.stderr, flush=True)
            self.last_error = str(exc)


def page():
    from gi.repository import Gtk
    from personalize import action, line, options, text
    from panel_status import batteries

    prefs = read()
    page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
    status = text("")
    status.add_css_class("hint")
    status.set_wrap(True)
    status.set_max_width_chars(40)
    portable = laptop()
    current = context(portable)
    info = text("")
    info.set_ellipsize(3)
    info.set_max_width_chars(40)

    def update_status():
        if page.get_root() is None:
            return False
        active = context(portable)
        parts = ["Active · " + CONTEXTS[active]]
        if portable:
            parts.append("On battery" if source() == "battery" else "Plugged in")
            parts.extend(item["tip"] for item in batteries())
        info.set_label("   ·   ".join(parts))
        info.set_tooltip_text(info.get_label())
        return True

    page.connect("map", lambda _: update_status())
    GLib.timeout_add_seconds(3, update_status)

    def sleep_now(mode):
        dialog = Gtk.MessageDialog(transient_for=page.get_root(), modal=True,
                                   text=f"{SLEEP[mode]} now?", secondary_text="The session will lock first.")
        dialog.add_button("Cancel", Gtk.ResponseType.CANCEL)
        dialog.add_button(SLEEP[mode], Gtk.ResponseType.ACCEPT)
        dialog.set_default_response(Gtk.ResponseType.CANCEL)

        def response(window, result):
            window.destroy()
            if result == Gtk.ResponseType.ACCEPT:
                try:
                    subprocess.run(["systemctl", mode], check=True)
                except (OSError, subprocess.SubprocessError) as exc:
                    status.set_label(str(exc))

        dialog.connect("response", response)
        dialog.present()

    available = {mode for mode in SLEEP if can_sleep(mode)}
    quick = line(text("Sleep now"))
    for mode, name in SLEEP.items():
        button = action(name, lambda m=mode: sleep_now(m))
        button.set_sensitive(mode in available)
        quick.append(button)
    page.append(quick)
    editors = Gtk.Stack(vexpand=True)

    def select(index):
        name = list(CONTEXTS)[index]
        if not editors.get_child_by_name(name):
            editors.add_named(editor(prefs[name], name == "desktop", available), name)
        editors.set_visible_child_name(name)

    labels = list(CONTEXTS.values())
    initial = list(CONTEXTS).index(current)
    page.append(line(info, options(labels, initial, select)))
    page.append(editors)
    select(initial)

    def save():
        try:
            apply_limits(prefs[context(laptop())]["limits"])
            displays.save_file(PATH, json.dumps(prefs, indent=2) + "\n")
            status.set_label("Power settings saved")
        except (OSError, ValueError) as exc:
            status.set_label(str(exc))

    apply = action("Apply power settings", save)
    apply.add_css_class("suggested-action")
    page.append(line(status, apply))
    return page


def editor(prefs, desktop, available):
    from gi.repository import Gtk
    from personalize import options, text

    box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
    stack = Gtk.Stack(vexpand=True)
    box.append(Gtk.StackSwitcher(stack=stack, halign=Gtk.Align.CENTER))
    box.append(stack)
    times = {n: (f"{n} min" if n else "Never") for n in LIMITS}
    brightness = {0: "Unchanged", **{n: f"{n}%" for n in range(5, 101, 5)}}

    def choice(row, key, values):
        if key in ("sleep", "close", "low_action", "critical_action"):
            values = {k: label for k, label in values.items()
                      if k not in SLEEP or k in available or k == row[key]}
            if row[key] in SLEEP and row[key] not in available:
                values[row[key]] += " (unavailable)"
        if key.endswith("_action") and not shutil.which("powerprofilesctl"):
            if row[key] == "power-saver":
                values["power-saver"] = "Power saver (unavailable)"
            else:
                values.pop("power-saver", None)
        keys = list(values)
        return options(list(values.values()), keys.index(row[key]), lambda i: row.update({key: keys[i]}))

    def section(title, fields):
        grid = Gtk.Grid(column_spacing=12, row_spacing=8)
        grid.attach(text("When running"), 0, 0, 1, 1)
        columns = [("ac", "Desktop")] if desktop else [("ac", "Plugged in"), ("battery", "On battery")]
        for index, (_, label, _, _) in enumerate(fields, 1):
            grid.attach(text(label), 0, index, 1, 1)
        for col, (name, heading) in enumerate(columns, 1):
            grid.attach(Gtk.Label(label=heading), col, 0, 1, 1)
            for index, (key, _, values, tool) in enumerate(fields, 1):
                control = choice(prefs[name], key, values)
                if key in ("idle", "sleep") and not available:
                    control.set_sensitive(False)
                    control.set_tooltip_text("Sleep is unavailable on this system.")
                elif tool and not shutil.which(tool):
                    control.set_sensitive(False)
                    control.set_tooltip_text(f"Install {tool} to use this option.")
                grid.attach(control, col, index, 1, 1)
        stack.add_titled(Gtk.ScrolledWindow(child=grid, hscrollbar_policy=Gtk.PolicyType.NEVER), title, title)
        return grid

    fields = [
        ("lock", "Lock after inactivity", times, "swayidle"),
        ("idle", "Sleep after inactivity", times, "swayidle"),
        ("sleep", "Sleep action", SLEEP, "systemctl")]
    if not desktop:
        fields.append(("close", "Lid closed", CLOSE, None))
    sleep = section("Sleep" if desktop else "Sleep and lid", fields)
    if not desktop:
        sleep.attach(text("Lid opened"), 0, 5, 1, 1)
        sleep.attach(choice(prefs, "open", OPEN), 1, 5, 2, 1)
        help_text = text("With External screen only, the session locks if no external screen is active. Opening the lid "
                         "restores any display turned off on close.")
        help_text.set_wrap(True)
        help_text.set_max_width_chars(64)
        help_text.add_css_class("hint")
        sleep.attach(help_text, 0, 6, 3, 1)

    energy = section("Energy" if desktop else "Battery and profiles", [
        ("profile", "Power profile", PROFILES, "powerprofilesctl"),
        ("brightness", "Brightness", brightness, "brightnessctl")])
    if desktop:
        return box
    devices = thresholds()
    limits = prefs["limits"]
    for i, (name, (path, current)) in enumerate(devices.items(), 3):
        energy.attach(text(f"{name} charge limit"), 0, i, 1, 1)
        limits.setdefault(name, 0)
        values = {0: f"Unchanged ({current}%)", **{n: f"{n}%" for n in range(5, 101, 5)}}
        values.setdefault(limits[name], f"{limits[name]}%")
        control = choice(limits, name, values)
        if not os.access(path, os.W_OK):
            control.set_sensitive(False)
            control.set_tooltip_text("Your account cannot change this battery's charge limit.")
        energy.attach(control, 1, i, 2, 1)
    hint = text("A charge limit stops charging at the selected level. Choose 100% for a full charge. "
                "Unchanged leaves the current hardware setting in place." if devices else
                "No adjustable battery charge limit was detected.")
    hint.add_css_class("hint")
    hint.set_wrap(True)
    hint.set_max_width_chars(64)
    energy.attach(hint, 0, len(devices)+3, 3, 1)

    alerts = prefs["alerts"]
    levels = Gtk.Grid(column_spacing=12, row_spacing=12)
    levels.attach(text("Battery level"), 0, 0, 1, 1)
    levels.attach(Gtk.Label(label="At or below"), 1, 0, 1, 1)
    levels.attach(Gtk.Label(label="Action on battery"), 2, 0, 1, 1)
    low = Gtk.SpinButton.new_with_range(2, 100, 1)
    critical = Gtk.SpinButton.new_with_range(1, 99, 1)
    low.set_value(alerts["low"])
    critical.set_value(alerts["critical"])

    def update_levels(*_):
        alerts["low"] = low.get_value_as_int()
        alerts["critical"] = critical.get_value_as_int()
        low.set_range(alerts["critical"]+1, 100)
        critical.set_range(1, alerts["low"]-1)

    update_levels()
    for i, (key, label, spin) in enumerate((("low", "Low", low), ("critical", "Critical", critical)), 1):
        spin.connect("value-changed", update_levels)
        levels.attach(text(label), 0, i, 1, 1)
        percent = Gtk.Box(spacing=6)
        percent.append(spin)
        percent.append(Gtk.Label(label="%"))
        levels.attach(percent, 1, i, 1, 1)
        levels.attach(choice(alerts, key+"_action", BATTERY_ACTIONS), 2, i, 1, 1)
    note = text("The panel turns red at low charge. Actions run once at each level while "
                "discharging. Plugging in restores the normal power profile and resets both alerts.")
    note.set_wrap(True)
    note.set_max_width_chars(64)
    note.add_css_class("hint")
    levels.attach(note, 0, 3, 3, 1)
    stack.add_titled(Gtk.ScrolledWindow(child=levels, hscrollbar_policy=Gtk.PolicyType.NEVER),
                     "alerts", "Battery alerts")
    return box


if __name__ == "__main__":
    import gi
    gi.require_version("Gtk", "4.0")
    from gi.repository import Gtk
    Gtk.init()
    manager = Manager()
    try:
        GLib.MainLoop().run()
    finally:
        manager.release()
        manager.stop_idle()
