"""Position a layer-shell popup beside the clicked panel widget."""
from gi.repository import GLib


def create_popup(namespace, connector, x, top, bottom, above):
    import ctypes
    ctypes.CDLL("libgtk4-layer-shell.so.0", mode=ctypes.RTLD_GLOBAL)
    import gi
    gi.require_version("Gtk4LayerShell", "1.0")
    gi.require_version("Gdk", "4.0")
    gi.require_version("Gtk", "4.0")
    from gi.repository import Gtk4LayerShell as Layer, Gdk, Gtk, Pango

    Gtk.init()
    display = Gdk.Display.get_default()
    monitors = list(display.get_monitors())
    monitor = next((m for m in monitors if m.get_connector() == connector), monitors[0])
    bounds = monitor.get_geometry()
    loop = GLib.MainLoop()
    window = Gtk.Window()
    Layer.init_for_window(window)
    Layer.set_namespace(window, namespace)
    Layer.set_monitor(window, monitor)
    Layer.set_layer(window, Layer.Layer.OVERLAY)
    Layer.set_exclusive_zone(window, -1)
    Layer.set_keyboard_mode(window, Layer.KeyboardMode.ON_DEMAND)
    for edge in (Layer.Edge.TOP, Layer.Edge.BOTTOM, Layer.Edge.LEFT, Layer.Edge.RIGHT):
        Layer.set_anchor(window, edge, True)
    css = Gtk.CssProvider()
    css.load_from_string("""
        window { background: transparent; }
        .menu { background: #161c2a; border: 1px solid #35435e; border-radius: 12px;
                padding: 6px; color: #eef4ff; font-size: 13px; }
        button { background: transparent; color: #eef4ff; box-shadow: none;
                 border: 0; border-radius: 7px; padding: 7px 10px; }
        .choices { background: #101623; border-radius: 9px; padding: 3px; }
        .choices button { font-size: 12px; padding: 4px 3px; min-height: 26px; }
        .device { background: #202a3d; border-radius: 8px; padding: 6px; }
        .device button { background: #284570; padding: 5px 8px; }
        .device button:hover { background: #3169bb; }
        .subtle { color: #aabbd6; font-size: 12px; }
        entry { background: #101623; color: #eef4ff; border-radius: 7px; }
        button:hover, button:focus-visible { background: #284570; }
        button:checked { background: #3169bb; }
        button:disabled { color: #8793ab; }
        separator { background: #35435e; margin: 4px; }
    """)
    Gtk.StyleContext.add_provider_for_display(display, css, 600)
    background = Gtk.Box()
    close = Gtk.GestureClick(button=0)
    close.connect("pressed", lambda *_: loop.quit())
    background.add_controller(close)
    overlay = Gtk.Overlay(child=background)
    window.set_child(overlay)
    width = min(300, bounds.width - 16)
    scroll = Gtk.ScrolledWindow(width_request=width, propagate_natural_height=True,
                                max_content_height=max(40, bounds.height-top-bottom-36),
                                hscrollbar_policy=Gtk.PolicyType.NEVER, halign=Gtk.Align.START,
                                valign=Gtk.Align.END if above else Gtk.Align.START,
                                margin_start=max(8, min(x-width//2, bounds.width-width-8)),
                                margin_top=top+8, margin_bottom=bottom+8)
    scroll.add_css_class("menu")
    overlay.add_overlay(scroll)
    return Gtk, Gdk, Pango, loop, window, scroll
