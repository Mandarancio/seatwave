"""GTK controls for wallpaper, desktop shortcuts and panel layout."""
from copy import deepcopy
from pathlib import Path

from gi.repository import Gtk, Gio, Gdk, GLib

import appearance as style
from wallpaper import background, wallpaper_texture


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
        return button


class WindowModes(Page):
    def __init__(self):
        super().__init__()
        index = 1 if self.prefs["mosaic"] else 2 if self.prefs["canvas"] else 3 if self.prefs["scroll"] else 0
        selector = options(["Standard", "Mosaic (experimental)", "Canvas (experimental)", "Scroll (experimental)"],
                           index, self.set_mode)
        self.append(line(text("Window management"), selector))
        self.append(Gtk.Separator())
        self.details = Gtk.Stack(vexpand=True)
        self.details.set_vhomogeneous(False)
        scroll = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER, vexpand=True)
        scroll.set_child(self.details)
        self.append(scroll)
        standard = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        standard.append(text("Standard"))
        note = text("Place and resize floating windows freely. Use Meta + T to tile a window "
                    "or return it to floating. Set the workspace count in Appearance.")
        note.set_wrap(True)
        note.add_css_class("hint")
        standard.append(note)
        distance = Gtk.SpinButton.new_with_range(0, 40, 1)
        distance.set_value(self.prefs["magnet_distance"])
        distance.connect("value-changed", lambda w: self.change("magnet_distance", w.get_value_as_int()))
        standard.append(line(text("Magnetic distance in pixels (0 disables)"), distance))
        standard.append(line(text("Group or ungroup aligned windows"), Gtk.Label(label="Meta + G")))
        standard.append(line(text("Pause or restore a group"), Gtk.Label(label="Meta + Shift + G")))
        note = text("Bring two edges together, then use the title bar menu to group the windows. "
                    "Drag the shared edge to resize both. Ungroup to move one independently.")
        note.set_wrap(True)
        note.add_css_class("hint")
        standard.append(note)
        self.details.add_named(standard, "standard")
        strip = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.details.add_named(strip, "scroll")
        strip.append(text("Scroll"))
        note = text("Drag a title bar onto another title bar to add a tab. Drop near the top or bottom "
                    "of the window contents to split a column, or in the middle to swap positions.")
        note.set_wrap(True)
        note.add_css_class("hint")
        strip.append(note)
        for label, keys in (("Focus a column", "Meta + ← / →"),
                            ("Focus a row, then switch workspace", "Meta + ↑ / ↓"),
                            ("Join or leave a split column", "Meta + T"),
                            ("Stack or detach a tab", "Meta + Ctrl + G"),
                            ("Switch tabs", "Meta + Tab"),
                            ("Resize a column or row", "Drag a border")):
            strip.append(line(text(label), Gtk.Label(label=keys)))
        mosaic = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.details.add_named(mosaic, "mosaic")
        mosaic.append(text("Mosaic"))
        note = text("Windows fit around each other using their preferred sizes. If a new window "
                    "won’t fit, it opens on the next workspace with room. Mosaic creates "
                    "workspaces as needed. Maximized and fullscreen apps get their own workspace.")
        note.set_wrap(True)
        note.add_css_class("hint")
        mosaic.append(note)
        mosaic.append(line(text("Swap two windows"), Gtk.Label(label="Drag one onto the other")))
        mosaic.append(line(text("Float or rejoin Mosaic"), Gtk.Label(label="Meta + T")))
        mosaic.append(line(text("See all workspaces"), Gtk.Label(label="Meta + W")))
        mosaic.append(line(text("Reserve a half or corner"), Gtk.Label(label="Drag to an edge or corner")))
        mosaic.append(line(text("Maximize or restore"), Gtk.Label(label="Meta + M")))
        mosaic.append(line(text("Toggle fullscreen"), Gtk.Label(label="Meta + F")))
        canvas = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.details.add_named(canvas, "canvas")
        canvas.append(text("Infinite canvas"))
        self.grid = options(["5 px", "10 px"], 0 if self.prefs["canvas_grid"] == 5 else 1,
                            lambda i: self.change("canvas_grid", (5, 10)[i]))
        enabled = Gtk.Switch(active=self.prefs["canvas_grid_enabled"], valign=Gtk.Align.CENTER)
        enabled.connect("notify::active", lambda w, _: self.change("canvas_grid_enabled", w.get_active()))
        self.grid.set_sensitive(enabled.get_active())
        canvas.append(line(text("Show grid and snap windows"), self.grid, enabled))
        magnetic = Gtk.SpinButton(adjustment=distance.get_adjustment(), climb_rate=1)
        canvas.append(line(text("Magnetic distance in pixels (0 disables)"), magnetic))
        note = text("Each display has one canvas. Resize or maximize a window to move nearby "
                    "windows with its edges. Drag a title bar onto another to stack tabs.")
        note.set_wrap(True)
        note.add_css_class("hint")
        canvas.append(note)
        canvas.append(Gtk.Separator())
        for keys, description in (
                ("Meta + G", "Group or ungroup aligned windows"),
                ("Meta + Ctrl + G", "Stack or detach a tab"),
                ("Meta + M", "Maximize or restore"),
                ("Meta + arrows", "Focus the nearest window"),
                ("Meta + Z", "Open the live window map"),
                ("Swipe or Meta + Ctrl + arrows", "Pan the desktop"),
                ("Meta + = / − / 0", "Zoom desktop in, out or reset"),
                ("Scroll  /  drag", "Zoom the map or move a window"),
                ("Drag the background", "Pan the desktop or map"),
                ("G  /  0", "Arrange in a grid or fit all windows"),
                ("Enter  /  Esc", "Visit map centre or close")):
            canvas.append(line(text(description), Gtk.Label(label=keys)))
        self.details.set_visible_child_name(("standard", "mosaic", "canvas", "scroll")[index])
        self.append(self.status)

    def set_mode(self, index):
        self.details.set_visible_child_name(("standard", "mosaic", "canvas", "scroll")[index])
        self.prefs["canvas"] = index == 2
        self.prefs["mosaic"] = index == 1
        self.prefs["scroll"] = index == 3
        self.save("canvas", "mosaic", "scroll")

    def change(self, key, value):
        self.prefs[key] = value
        self.grid.set_sensitive(self.prefs["canvas_grid_enabled"])
        self.save(key)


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
        self.swatch = Gtk.DrawingArea(content_width=36, content_height=20)
        self.swatch.set_draw_func(self.draw_accent)
        self.color = action("Choose tab accent color", self.choose_accent)
        self.color.set_child(self.swatch)
        self.follow = Gtk.CheckButton(label="Follow wallpaper", active=not self.prefs["accent_color"])
        self.follow.connect("toggled", self.toggle_accent)
        self.append(line(text("Tab accent color"), self.follow, self.color))
        toggle = Gtk.Switch(active=self.prefs["icons"], valign=Gtk.Align.CENTER)
        toggle.connect("notify::active", lambda w, _: self.prefs.update(icons=w.get_active()))
        motion = Gtk.Switch(active=self.prefs["animations"], valign=Gtk.Align.CENTER)
        motion.connect("state-set", self.set_motion)
        effects = Gtk.MenuButton(label="Animation effects")
        self.append(line(text("Show desktop icons"), toggle, text("Desktop animations"), motion, effects))
        rates = [50, 75, 100, 150, 200]
        rate = self.prefs["animation_speed"]
        self.speed = options([f"{r}%" for r in rates], rates.index(rate) if rate in rates else 2,
                             lambda i: self.set_speed(rates[i]))
        self.speed.set_sensitive(self.prefs["animations"])
        self.syncing_spaces = False
        self.spaces = spaces = options(["1 (off)", *map(str, range(2, 10))], self.prefs["workspaces"]-1,
                         lambda i: self.set_workspaces(i+1))
        self.append(line(text("Animation speed"), self.speed, text("Workspaces"), spaces))
        popup = Gtk.Popover()
        rows = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        for key, name in (("windows", "Launch and minimize"), ("layout", "Layout changes"),
                          ("overview", "Overview"), ("swipe", "Swipe feedback"), ("momentum", "Canvas momentum")):
            check = Gtk.CheckButton(label=name, active=self.prefs["effects"][key])
            check.connect("toggled", self.set_effect, key)
            rows.append(check)
        popup.set_child(rows)
        effects.set_popover(popup)
        decorations = options(["Compact", "Adwaita (GNOME)"],
                              style.DECORATION_STYLES.index(self.prefs["decoration_style"]),
                              self.set_decoration_style)
        decorations.set_tooltip_text("Window buttons on Seatwave title bars")
        self.append(line(text("Window decorations"), decorations))
        self.footer("Apply appearance", lambda: self.save("wallpaper", "fit", "accent", "accent_color", "icons"))
        self.refresh()

    def toggle_accent(self, button):
        if button.get_active():
            self.prefs["accent_color"] = ""
            self.refresh()
        elif not self.prefs["accent_color"]:
            self.prefs["accent_color"] = style.highlight(self.prefs["accent"], "")

    def draw_accent(self, area, cr, width, height):
        cr.set_source_rgb(self.accent.red, self.accent.green, self.accent.blue)
        cr.paint()

    def choose_accent(self):
        # The palette and custom editor have different natural sizes.
        # Let GTK resize the dialog to its content on each page change.
        dialog = Gtk.ColorChooserDialog(title="Tab accent color", transient_for=self.get_root(),
                                        modal=True, use_alpha=False, resizable=False)
        dialog.set_rgba(self.accent)

        def selected(chooser, response):
            if response == Gtk.ResponseType.OK:
                self.accent = chooser.get_rgba()
                self.prefs["accent_color"] = "#" + "".join(
                    f"{round(c*255):02x}" for c in (self.accent.red, self.accent.green, self.accent.blue))
                self.follow.set_active(False)
                self.swatch.queue_draw()
            chooser.destroy()

        dialog.connect("response", selected)
        dialog.present()

    def update_workspaces(self):
        prefs = style.read()
        canvas = prefs["canvas"]
        self.syncing_spaces = True
        model = self.spaces.get_model()
        if prefs["mosaic"] and model.get_n_items() == 9:
            model.append("Automatic")
        elif not prefs["mosaic"] and model.get_n_items() == 10:
            model.remove(9)
        self.spaces.set_selected(9 if prefs["mosaic"] else 0 if canvas else prefs["workspaces"]-1)
        self.syncing_spaces = False
        self.spaces.set_sensitive(not canvas and not prefs["mosaic"])
        self.spaces.set_tooltip_text("Mosaic manages workspaces automatically." if prefs["mosaic"] else
                                     "Workspaces are suspended while Canvas is enabled." if canvas else
                                     "Windows on removed workspaces move to a remaining workspace.")

    def set_workspaces(self, count):
        if self.syncing_spaces or count > 9:
            return
        self.prefs["workspaces"] = count
        self.save("workspaces")

    def set_decoration_style(self, index):
        self.prefs["decoration_style"] = style.DECORATION_STYLES[index]
        self.save("decoration_style")

    def set_speed(self, rate):
        self.prefs["animation_speed"] = rate
        self.save("animation_speed")

    def set_effect(self, check, key):
        self.prefs["effects"][key] = check.get_active()
        self.save("effects")

    def set_motion(self, switch, enabled):
        try:
            style.update(animations=enabled)
        except OSError as exc:
            self.status.set_label(str(exc))
            switch.set_active(self.prefs["animations"])
            return True
        self.prefs["animations"] = enabled
        self.speed.set_sensitive(enabled)
        Gtk.Settings.get_default().set_property("gtk-enable-animations", enabled)
        self.status.set_label("Animations enabled" if enabled else "Animations disabled")
        return False

    def change_fit(self, mode):
        self.prefs["fit"] = mode
        self.refresh()

    def select(self, name):
        self.prefs.update(wallpaper="", accent=name)
        self.refresh()

    def refresh(self, texture=None):
        if self.picture:
            self.preview.remove_overlay(self.picture)
        color = Gdk.RGBA()
        color.parse(style.highlight(self.prefs["accent"], self.prefs["accent_color"]))
        self.accent = color
        self.swatch.queue_draw()
        self.picture = background(self.prefs, texture)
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
        images.add_mime_type("image/webp")
        images.add_suffix("webp")
        dialog.add_filter(images)

        def selected(chooser, response):
            if response == Gtk.ResponseType.ACCEPT:
                path = chooser.get_file().get_path()
                try:
                    texture = wallpaper_texture(path)
                    self.prefs["wallpaper"] = path
                    self.refresh(texture)
                except (GLib.Error, TypeError, OSError, ImportError):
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
        self.editor.append(placement)
        self.rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
        self.editor.append(Gtk.ScrolledWindow(child=self.rows, vexpand=True))
        self.positions = {key: side for side in style.SIDES for key in p[side] if key in style.WIDGETS}
        self.order = list(dict.fromkeys([*self.positions, *style.WIDGETS]))
        self.populate()

    def populate(self):
        clear(self.rows)
        positions = ["off", *style.SIDES]
        parameters = {
            "apps": [("apps_label", "Show label", True)],
            "tasks": [("compact", "Icons only", False)],
            "battery": [("battery_percent", "Percentage", True)],
            "pulseaudio": [("volume_percent", "Percentage", False)],
            "clock": [("clock_date", "Date", True), ("clock12", "12 hour", False)],
        }
        for key in self.order:
            position = self.positions.get(key, "off")
            selector = options(["Hidden", "Left", "Centre", "Right"], positions.index(position),
                               lambda i, k=key: self.place(k, positions[i]))
            controls = []
            for name, label, default in parameters.get(key, []):
                check = Gtk.CheckButton(label=label, active=self.item.get(name, default))
                check.connect("toggled", lambda w, k=name: self.change(k, w.get_active()))
                controls.append(check)
            self.rows.append(line(text(style.WIDGETS[key]), *controls, selector,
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
