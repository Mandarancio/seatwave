"""GTK controls for wallpaper, desktop shortcuts and panel layout."""
from copy import deepcopy
from pathlib import Path

from gi.repository import Gtk, Gio, Gdk, GLib

import appearance as style
from wallpaper import background


def action(title, callback, icon=None):
    item = Gtk.Button(tooltip_text=title)
    if icon:
        item.set_icon_name(icon)
    else:
        item.set_label(title)
    item.connect("clicked", lambda *_: callback())
    return item


def options(labels, index, changed):
    widget = Gtk.DropDown.new_from_strings(labels)
    widget.set_selected(index)
    widget.connect("notify::selected", lambda w, _: changed(w.get_selected()))
    return widget


def text(title):
    return Gtk.Label(label=title, xalign=0, hexpand=True)


def line(*children):
    row = Gtk.Box(spacing=8)
    for child in children:
        row.append(child)
    return row


def clear(box):
    while box.get_first_child():
        box.remove(box.get_first_child())


class Page(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.prefs = style.read()
        self.status = text("")
        self.status.add_css_class("hint")
        self.status.set_wrap(True)

    def save(self, *keys):
        try:
            style.update(**{key: self.prefs[key] for key in keys})
            self.status.set_label("Changes saved")
        except OSError as exc:
            self.status.set_label(str(exc))

    def footer(self, title, apply):
        button = action(title, apply)
        button.add_css_class("suggested-action")
        self.append(line(self.status, button))


class Wallpaper(Page):
    def __init__(self):
        super().__init__()
        self.preview = Gtk.Overlay(vexpand=True, overflow=Gtk.Overflow.HIDDEN)
        self.picture = None
        self.preview.add_css_class("preview")
        self.append(self.preview)
        self.presets = Gtk.Box(spacing=10, homogeneous=True)
        for name in style.PALETTES:
            tile = Gtk.Button(tooltip_text=name)
            sample = background(dict(wallpaper="", accent=name))
            sample.set_size_request(80, 52)
            tile.set_child(sample)
            tile.connect("clicked", lambda _, n=name: self.select(n))
            self.presets.append(tile)
        self.append(self.presets)
        self.filename = text("")
        self.filename.set_ellipsize(3)
        self.filename.set_max_width_chars(24)
        modes = ["cover", "contain", "fill"]
        fit = options(["Fill screen", "Fit image", "Stretch"], modes.index(self.prefs["fit"]),
                      lambda i: self.change_fit(modes[i]))
        self.append(line(self.filename, action("Choose image…", self.choose), fit))
        toggle = Gtk.Switch(active=self.prefs["icons"], valign=Gtk.Align.CENTER)
        toggle.connect("notify::active", lambda w, _: self.prefs.update(icons=w.get_active()))
        motion = Gtk.Switch(active=self.prefs["animations"], valign=Gtk.Align.CENTER)
        motion.connect("state-set", self.set_motion)
        self.append(line(text("Show desktop icons"), toggle, text("Desktop animations"), motion))
        self.footer("Apply wallpaper", lambda: self.save("wallpaper", "fit", "accent", "icons"))
        self.refresh()

    def set_motion(self, switch, enabled):
        try:
            style.update(animations=enabled)
        except OSError as exc:
            self.status.set_label(str(exc))
            switch.set_active(self.prefs["animations"])
            return True
        self.prefs["animations"] = enabled
        Gtk.Settings.get_default().set_property("gtk-enable-animations", enabled)
        self.status.set_label("Animations enabled" if enabled else "Animations disabled")
        return False

    def change_fit(self, mode):
        self.prefs["fit"] = mode
        self.refresh()

    def select(self, name):
        self.prefs.update(wallpaper="", accent=name)
        self.refresh()

    def refresh(self):
        if self.picture:
            self.preview.remove_overlay(self.picture)
        self.picture = background(self.prefs)
        self.preview.add_overlay(self.picture)
        self.filename.set_label(Path(self.prefs["wallpaper"]).name or self.prefs["accent"])
        self.status.set_label("Applies to all displays")
        tile = self.presets.get_first_child()
        for name in style.PALETTES:
            tile.remove_css_class("chosen")
            if not self.prefs["wallpaper"] and self.prefs["accent"] == name:
                tile.add_css_class("chosen")
            tile = tile.get_next_sibling()

    def choose(self):
        # Keep the picker in this session even without a running portal.
        dialog = Gtk.FileChooserDialog(title="Choose wallpaper", transient_for=self.get_root(),
                                       modal=True, action=Gtk.FileChooserAction.OPEN)
        dialog.add_buttons("Cancel", Gtk.ResponseType.CANCEL, "Open", Gtk.ResponseType.ACCEPT)
        dialog.set_default_response(Gtk.ResponseType.ACCEPT)
        images = Gtk.FileFilter()
        images.set_name("Images")
        images.add_pixbuf_formats()
        dialog.add_filter(images)

        def selected(chooser, response):
            if response == Gtk.ResponseType.ACCEPT:
                path = chooser.get_file().get_path()
                try:
                    Gdk.Texture.new_from_filename(path)
                    self.prefs["wallpaper"] = path
                    self.refresh()
                except (GLib.Error, TypeError):
                    self.status.set_label("Choose a readable local image.")
            chooser.destroy()

        dialog.connect("response", selected)
        dialog.present()


class Panel(Page):
    def __init__(self):
        super().__init__()
        self.layouts = style.profiles(self.prefs)
        self.connector = "*"
        self.index = 0
        self.monitors = Gdk.Display.get_default().get_monitors()
        self.display_row = line()
        self.append(self.display_row)
        self.editor = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10, vexpand=True)
        self.append(self.editor)
        apps = sorted((app for app in Gio.AppInfo.get_all()
                       if isinstance(app, style.GioUnix.DesktopAppInfo) and app.should_show() and app.get_id()),
                      key=lambda app: app.get_display_name().casefold())
        ids = [""] + [app.get_id() for app in apps]
        names = ["System default"] + [app.get_display_name() for app in apps]
        current = self.prefs["calendar_app"]
        if current not in ids:
            ids.append(current)
            names.append(f"{current} (unavailable)")
        picker = options(names, ids.index(current), lambda i: self.prefs.update(calendar_app=ids[i]))
        picker.set_enable_search(True)
        self.append(line(text("Calendar app for all panels"), picker))
        self.footer("Apply panels", self.apply)
        self.displays()
        self.handler = self.monitors.connect("items-changed", self.displays)
        self.connect("unrealize", lambda *_: self.monitors.disconnect(self.handler))

    def displays(self, *_):
        clear(self.display_row)
        active = [m.get_connector() for m in self.monitors if m.get_connector()]
        names = list(dict.fromkeys(["*", *active, *self.layouts, self.connector]))
        labels = ["Shared defaults", *[n if n in active else n + " (offline)" for n in names[1:]]]
        self.display_row.append(text("Display"))
        self.display_row.append(options(labels, names.index(self.connector),
                                        lambda i: self.select_display(names[i])))
        self.reset = action("Use defaults", self.inherit)
        self.reset.set_tooltip_text("Remove the override for this display")
        self.display_row.append(self.reset)
        self.refresh()

    def select_display(self, connector):
        self.connector = connector
        self.select_panel(0)

    def inherit(self):
        self.layouts.pop(self.connector, None)
        self.select_panel(0)

    def select_panel(self, index):
        self.index = index
        self.refresh()

    def changed(self):
        self.layouts[self.connector] = self.layout
        self.reset.set_sensitive(self.connector != "*")
        self.status.set_label("Changes pending")

    def change(self, key, value):
        self.item[key] = value
        self.changed()

    def add_panel(self):
        bars = self.layout["bars"]
        bars.append(dict(left=["pins"], center=[], right=["custom/settings"],
                         height=42, position="top", clock12=False))
        self.changed()
        self.select_panel(len(bars)-1)

    def move_panel(self, delta):
        bars = self.layout["bars"]
        target = self.index + delta
        bars.insert(target, bars.pop(self.index))
        self.changed()
        self.select_panel(target)

    def remove_panel(self):
        self.layout["bars"].pop(self.index)
        self.changed()
        self.select_panel(max(0, self.index-1))

    def refresh(self):
        clear(self.editor)
        self.layout = deepcopy(style.profile(self.layouts, self.connector))
        custom = self.connector != "*" and self.connector in self.layouts
        self.reset.set_sensitive(custom)
        if self.connector != "*" and not custom:
            self.status.set_label("Using shared defaults. Edit to customize this display.")
        elif self.status.get_label().startswith("Using shared defaults"):
            self.status.set_label("")
        bars = self.layout["bars"]
        self.item = p = bars[self.index]
        titles = [f"Panel {i+1}" for i in range(len(bars))]
        controls = line(options(titles, self.index, self.select_panel), text(""),
                        action("+  Add panel", self.add_panel))
        if len(bars) > 1:
            for delta, label, icon in ((-1, "Move earlier", "go-up-symbolic"),
                                       (1, "Move later", "go-down-symbolic")):
                button = action(label, lambda d=delta: self.move_panel(d), icon)
                button.set_sensitive(0 <= self.index + delta < len(bars))
                controls.append(button)
            controls.append(action("Remove panel", self.remove_panel, "user-trash-symbolic"))
        self.editor.append(controls)
        sizes = [36, 42, 44, 52]
        enabled = Gtk.Switch(active=p.get("enabled", True), valign=Gtk.Align.CENTER)
        enabled.connect("notify::active", lambda w, _: self.change("enabled", w.get_active()))
        placement = line(text("Visible"), enabled,
                         options(["Top", "Bottom"], int(p["position"] == "bottom"),
                                 lambda i: self.change("position", ["top", "bottom"][i])),
                         options([f"{size} px" for size in sizes], sizes.index(p["height"]),
                                 lambda i: self.change("height", sizes[i])))
        placement.append(options(["24 hour", "12 hour"], int(p.get("clock12", False)),
                                 lambda i: self.change("clock12", bool(i))))
        self.editor.append(placement)
        compact = Gtk.Switch(active=p.get("compact", False), valign=Gtk.Align.CENTER)
        compact.connect("notify::active", lambda w, _: self.change("compact", w.get_active()))
        self.editor.append(line(text("Icons only for running windows"), compact))
        self.rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
        self.editor.append(Gtk.ScrolledWindow(child=self.rows, vexpand=True))
        self.positions = {key: side for side in style.SIDES for key in p[side] if key in style.WIDGETS}
        self.order = list(dict.fromkeys([*self.positions, *style.WIDGETS]))
        self.populate()

    def populate(self):
        clear(self.rows)
        positions = ["off", *style.SIDES]
        for key in self.order:
            position = self.positions.get(key, "off")
            selector = options(["Hidden", "Left", "Centre", "Right"], positions.index(position),
                               lambda i, k=key: self.place(k, positions[i]))
            self.rows.append(line(text(style.WIDGETS[key]), selector,
                                  action("Earlier", lambda k=key: self.move(k, -1), "go-up-symbolic"),
                                  action("Later", lambda k=key: self.move(k, 1), "go-down-symbolic")))

    def place(self, key, position):
        self.positions[key] = position
        for side in style.SIDES:
            self.item[side] = [k for k in self.order if self.positions.get(k) == side]
        self.changed()

    def move(self, key, delta):
        index = self.order.index(key)
        if 0 <= index+delta < len(self.order):
            self.order.insert(index+delta, self.order.pop(index))
            self.place(key, self.positions.get(key, "off"))
            self.populate()

    def apply(self):
        for name, layout in self.layouts.items():
            for bar in layout["bars"]:
                if bar.get("enabled", True) and not any(bar[s] for s in style.SIDES):
                    self.status.set_label(f"{name} · Add a widget or remove the empty panel.")
                    return
        self.prefs["panel_profiles"] = self.layouts
        self.save("panel_profiles", "calendar_app")


class Launchers(Page):
    def __init__(self):
        super().__init__()
        self.apps = {a.get_id(): a for a in Gio.AppInfo.get_all()
                     if isinstance(a, style.GioUnix.DesktopAppInfo) and a.should_show() and a.get_id()}
        self.limit = 36
        self.search = Gtk.SearchEntry(placeholder_text="Find an application")
        self.search.connect("search-changed", lambda *_: self.populate())
        self.append(self.search)
        self.rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
        self.append(Gtk.ScrolledWindow(child=self.rows, vexpand=True))
        self.footer("Save shortcuts", lambda: self.save("pins", "shortcuts"))
        self.populate()

    def populate(self):
        clear(self.rows)
        query = self.search.get_text().casefold()
        pins = self.prefs["pins"]
        order = sorted(self.apps, key=lambda a: self.apps[a].get_display_name().casefold())
        count = 0
        for key in dict.fromkeys(pins + order):
            app = self.apps.get(key)
            if not app or query not in app.get_display_name().casefold():
                continue
            if count == self.limit:
                self.rows.append(action("Show more", self.more))
                break
            count += 1
            title = text(app.get_display_name())
            title.set_ellipsize(3)
            row = line(Gtk.Image(gicon=style.icon(app), pixel_size=26), title)
            if key in pins:
                row.append(action("Earlier", lambda k=key: self.move(k, -1), "go-up-symbolic"))
                row.append(action("Later", lambda k=key: self.move(k, 1), "go-down-symbolic"))
            for group, label in (("pins", "Panel"), ("shortcuts", "Desktop")):
                check = Gtk.CheckButton(label=label, active=key in self.prefs[group])
                check.connect("toggled", self.toggle, group, key)
                row.append(check)
            self.rows.append(row)

    def more(self):
        self.limit += 36
        self.populate()

    def move(self, key, delta):
        pins = self.prefs["pins"]
        index = pins.index(key)
        if 0 <= index+delta < len(pins):
            pins.insert(index+delta, pins.pop(index))
            self.populate()

    def toggle(self, check, group, key):
        selected = self.prefs[group]
        if check.get_active():
            selected.append(key)
        else:
            selected.remove(key)
        if group == "pins":
            self.populate()
