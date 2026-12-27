"""Desktop backgrounds shared by the preview and the layer-shell client."""
from pathlib import Path

import cairo
from gi.repository import Gtk

from appearance import PALETTES


def rgb(text):
    return tuple(int(text[i:i+2], 16)/255 for i in (1, 3, 5))


def draw(area, cr, width, height, palette):
    cr.scale(width, height)
    deep, middle, light = map(rgb, PALETTES[palette])
    sky = cairo.LinearGradient(0.08, 0, 0.94, 0.65)
    for position, color in [(0, deep), (0.66, middle), (1, light)]:
        sky.add_color_stop_rgb(position, *color)
    cr.set_source(sky)
    cr.paint()
    for i in range(5):
        y = 0.64 + i * 0.094
        cr.move_to(-0.02, y)
        cr.curve_to(0.36, y+0.29, 0.48+i*0.03, y-0.65, 1.03, y-0.48+i*0.035)
        cr.line_to(1.03, 1.1)
        cr.line_to(-0.02, 1.1)
        cr.close_path()
        wave = cairo.LinearGradient(0.3, y, 0.95, y-0.27)
        wave.add_color_stop_rgba(0, *deep, 0.68)
        wave.add_color_stop_rgba(0.6, *middle, 0.85)
        wave.add_color_stop_rgba(1, *light, 0.4)
        cr.set_source(wave)
        cr.fill_preserve()
        cr.set_source_rgba(1, 1, 1, 0.12)
        cr.set_line_width(0.0015)
        cr.stroke()


def background(prefs):
    path = prefs["wallpaper"]
    if path and Path(path).is_file():
        picture = Gtk.Picture.new_for_filename(path)
        picture.set_can_shrink(True)
        picture.set_content_fit({"cover": Gtk.ContentFit.COVER, "contain": Gtk.ContentFit.CONTAIN,
                                 "fill": Gtk.ContentFit.FILL}[prefs["fit"]])
        return picture
    canvas = Gtk.DrawingArea()
    canvas.set_draw_func(draw, prefs["accent"])
    return canvas


def lock_background(prefs, target):
    """Prepare a dimmed wallpaper so locking never waits on image generation."""
    from gi.repository import Gdk, GdkPixbuf

    width, height = 1920, 1080
    surface = cairo.ImageSurface(cairo.FORMAT_RGB24, width, height)
    cr = cairo.Context(surface)
    if prefs["wallpaper"] and Path(prefs["wallpaper"]).is_file():
        mode = prefs["fit"]
        picture = GdkPixbuf.Pixbuf.new_from_file_at_scale(
            prefs["wallpaper"], width, height, mode != "fill")
        w, h = picture.get_width(), picture.get_height()
        scale = max(width / w, height / h) if mode == "cover" else 1
        cr.save()
        cr.translate((width - scale*w)/2, (height - scale*h)/2)
        cr.scale(scale, scale)
        Gdk.cairo_set_source_pixbuf(cr, picture, 0, 0)
        cr.paint()
        cr.restore()
    else:
        cr.save()
        draw(None, cr, width, height, prefs["accent"])
        cr.restore()
    cr.set_source_rgba(0.06, 0.09, 0.14, 0.48)
    cr.paint()
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_suffix(".tmp")
    surface.write_to_png(str(temporary))
    temporary.replace(target)
