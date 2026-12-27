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
