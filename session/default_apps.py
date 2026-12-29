"""Per-user file and URI handlers, plus Seatwave's terminal shortcut."""
import re
import shlex
import subprocess

from gi.repository import Gio, GLib, Gtk

import appearance
import displays
from personalize import Page, line, text

# The first type is the primary handler. Apply only categories the user changes.
ROLES = (
    ("Web browser", "HTTP, HTTPS and HTML", "x-scheme-handler/https", "x-scheme-handler/http", "text/html"),
    ("Email", "Email links", "x-scheme-handler/mailto"),
    ("Calendar", "Calendar files and webcal links", "text/calendar", "x-scheme-handler/webcal"),
    ("File manager", "Folders", "inode/directory"),
    ("Terminal", "Meta + Return"),
    ("Text editor", "Plain text", "text/plain"),
    ("PDF viewer", "PDF documents", "application/pdf"),
    ("Image viewer", "JPEG, PNG, GIF and WebP", "image/jpeg", "image/png", "image/gif", "image/webp"),
    ("Music player", "MP3, FLAC, Ogg and WAV", "audio/mpeg", "audio/flac", "audio/ogg", "audio/x-wav"),
    ("Video player", "MP4, WebM and MKV", "video/mp4", "video/webm", "video/x-matroska"),
)
SHORTCUT = re.compile(r"^[ \t]*Meta[ \t]*\+[ \t]*Return[ \t]*=[ \t]*exec[ \t]+(.+)$", re.I | re.M)


def handlers(types):
    current = [Gio.AppInfo.get_default_for_type(kind, False) for kind in types]
    apps = {}
    # HTML editors also claim text/html. Only offer web link handlers as browsers.
    browser = types[0] == "x-scheme-handler/https"
    for kind in types[:2] if browser else types:
        for app in Gio.AppInfo.get_recommended_for_type(kind):
            if app.get_id() and app.should_show():
                apps[app.get_id()] = app
    for app in current[:2] if browser else current:
        if app and app.get_id():
            apps[app.get_id()] = app
    ids = {app.get_id() for app in current if app}
    if len(ids) > 1:
        return apps, None, "Multiple apps"
    return apps, current[0], "Choose app" if apps else "No apps installed"


def set_handlers(app, types):
    for kind in types:
        if not app.set_as_default_for_type(kind):
            raise ValueError(f"Could not set the handler for {kind}")


def terminal_choice(config, apps):
    match = SHORTCUT.search(config)
    if not match:
        return None
    args = shlex.split(match[1])
    for app in apps.values():
        if args == [app.get_executable()] or (
                len(args) == 2 and args[0] in ("seatwave-launch", "mpx-launch") and args[1] == app.get_filename()):
            return app
    return None


def terminal_config(config, app):
    path = app.get_filename()
    if not path or "\n" in path or "\r" in path:
        raise ValueError("Invalid terminal desktop entry")
    return SHORTCUT.sub(lambda _: "Meta+Return = exec seatwave-launch " + shlex.quote(path), config, count=1)


class Defaults(Page):
    def __init__(self):
        super().__init__()
        self.pending = {}
        self.rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
        self.append(Gtk.ScrolledWindow(child=self.rows, vexpand=True, hscrollbar_policy=Gtk.PolicyType.NEVER))
        self.apply_button = self.footer("Apply defaults", self.apply)
        self.apply_button.set_sensitive(False)
        self.status.set_label("Changes apply to your user account.")
        self.path = displays.CONFIG / "jrwm.conf"
        binary = appearance.BASE / "jrwm"
        self.wm = str(binary) if binary.is_file() else "jrwm"
        for name, hint, *types in ROLES:
            if types:
                apps, current, empty = handlers(types)
            else:
                try:
                    apps, current, empty = self.terminals()
                except (OSError, ValueError, subprocess.SubprocessError):
                    apps, current, empty = {}, None, "Shortcut unavailable"
            if name == "Calendar" and self.prefs["calendar_app"]:
                hint = "Panel clock uses its own app"
            self.add_role(name, hint, tuple(types), apps, current, empty)

    def terminals(self):
        apps = {app.get_id(): app for app in Gio.AppInfo.get_all()
                if isinstance(app, appearance.GioUnix.DesktopAppInfo) and app.should_show()
                and app.get_filename() and "TerminalEmulator" in (app.get_categories() or "").split(";")}
        self.original = self.path.read_text() if self.path.exists() else None
        self.config = self.original
        if self.config is None:
            self.config = subprocess.check_output([self.wm, "--default-config"], text=True)
        current = terminal_choice(self.config, apps)
        if current is None:
            match = SHORTCUT.search(self.config)
            if match and shlex.split(match[1]) in (["ghostty"], ["foot"]):
                return apps, None, "Choose terminal"
            return {}, None, "Managed in Edit config"
        return apps, current, ""

    def save_terminal(self, app):
        if (self.path.read_text() if self.path.exists() else None) != self.original:
            raise ValueError("Shortcuts changed on disk. Reopen Settings to refresh.")
        config = terminal_config(self.config, app)
        result = subprocess.run([self.wm, "--check-config", "/dev/stdin"], input=config,
                                text=True, capture_output=True)
        if result.returncode:
            raise ValueError(result.stderr.strip() or "Invalid shortcut")
        displays.save_file(self.path, config)
        self.original = self.config = config

    def add_role(self, name, hint, types, apps, current, empty):
        labels = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        labels.append(text(name))
        caption = text(hint)
        caption.add_css_class("hint")
        labels.append(caption)
        icon = Gtk.Image(pixel_size=24)
        title = Gtk.Label(xalign=0, hexpand=True, ellipsize=3, width_chars=20, max_width_chars=24)
        picker = Gtk.MenuButton(child=line(icon, title, Gtk.Image(icon_name="pan-down-symbolic")))
        picker.set_sensitive(bool(apps))
        self.rows.append(line(labels, picker))
        popover = Gtk.Popover()
        popover.add_css_class("app-picker")
        picker.set_popover(popover)
        search = Gtk.SearchEntry(placeholder_text="Search applications")
        choices = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
        choices.set_placeholder(Gtk.Label(label="No matching apps", margin_top=12, margin_bottom=12))
        content = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        content.append(search)
        content.append(Gtk.ScrolledWindow(child=choices, min_content_width=290, max_content_height=220,
                                         propagate_natural_height=True, hscrollbar_policy=Gtk.PolicyType.NEVER))
        popover.set_child(content)

        def display(app):
            title.set_label(app.get_display_name() if app else empty)
            if app:
                picker.set_tooltip_text(app.get_id())
            elif empty == "Multiple apps":
                details = []
                for kind in types:
                    handler = Gio.AppInfo.get_default_for_type(kind, False)
                    details.append(f"{kind}  —  {handler.get_display_name() if handler else 'Unset'}")
                picker.set_tooltip_text("\n".join(details))
            icon.set_from_gicon(appearance.icon(app) if app else Gio.ThemedIcon.new("view-grid-symbolic"))

        def selected(_, row):
            app = row.app
            display(app)
            self.pending[name] = (types, app)
            self.status.set_label("Unsaved changes")
            self.apply_button.set_sensitive(True)
            popover.popdown()

        def opened(*_):
            search.set_text("")
            search.grab_focus()

        def activate(*_):
            for row in choices:
                if isinstance(row, Gtk.ListBoxRow) and row.get_child_visible():
                    selected(choices, row)
                    break

        display(current)
        for app in sorted(apps.values(), key=lambda item: item.get_display_name().casefold()):
            label = text(app.get_display_name())
            label.set_ellipsize(3)
            row = Gtk.ListBoxRow(child=line(Gtk.Image(gicon=appearance.icon(app), pixel_size=20), label))
            row.app = app
            row.set_tooltip_text(app.get_id())
            choices.append(row)
        choices.set_filter_func(lambda row: search.get_text().casefold() in
                                (row.app.get_display_name() + " " + row.app.get_id()).casefold())
        search.connect("activate", activate)
        search.connect("changed", lambda *_: choices.invalidate_filter())
        choices.connect("row-activated", selected)
        popover.connect("show", opened)

    def apply(self):
        for name, (types, app) in list(self.pending.items()):
            try:
                if types:
                    set_handlers(app, types)
                else:
                    self.save_terminal(app)
            except (GLib.Error, OSError, ValueError, subprocess.SubprocessError) as error:
                self.status.set_label(f"{name} could not be saved. {error}")
                return
            del self.pending[name]
        self.apply_button.set_sensitive(False)
        self.status.set_label("Defaults saved")
