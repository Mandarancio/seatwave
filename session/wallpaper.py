"""Desktop backgrounds shared by the preview and the layer-shell client."""
from pathlib import Path

import cairo
from gi.repository import Gdk, GdkPixbuf, GLib, Gtk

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


def webp_pixels(path):
    """Decode the first frame when the system has no working WebP loader."""
    from PIL import Image

    try:
        with Image.open(path, formats=["WEBP"]) as image:
            rgba = image.convert("RGBA")
    except (Image.DecompressionBombError, KeyError, ValueError) as error:
        raise OSError("Cannot decode WebP wallpaper") from error
    return rgba.width, rgba.height, GLib.Bytes.new(rgba.tobytes())


def wallpaper_texture(path):
    try:
        return Gdk.Texture.new_from_filename(path)
    except GLib.Error:
        if Path(path).suffix.lower() != ".webp":
            raise
        w, h, data = webp_pixels(path)
        return Gdk.MemoryTexture.new(w, h, Gdk.MemoryFormat.R8G8B8A8, data, w * 4)


def paint_wallpaper(cr, prefs, width, height):
    """Paint the same centered image on Canvas and the lock screen."""
    path, fit = prefs["wallpaper"], prefs["fit"]
    if not path or not Path(path).is_file():
        return False
    try:
        picture = GdkPixbuf.Pixbuf.new_from_file_at_scale(path, width, height, fit != "fill")
    except GLib.Error:
        if Path(path).suffix.lower() != ".webp":
            return False
        try:
            w, h, data = webp_pixels(path)
            picture = GdkPixbuf.Pixbuf.new_from_bytes(
                data, GdkPixbuf.Colorspace.RGB, True, 8, w, h, w * 4)
        except (OSError, ImportError):
            return False
    w, h = picture.get_width(), picture.get_height()
    sx, sy = width / w, height / h
    if fit != "fill":
        sx = sy = max(sx, sy) if fit == "cover" else min(sx, sy)
    cr.save()
    cr.translate((width - sx*w)/2, (height - sy*h)/2)
    cr.scale(sx, sy)
    cr.rectangle(0, 0, w, h)
    cr.clip()
    Gdk.cairo_set_source_pixbuf(cr, picture, 0, 0)
    cr.get_source().set_extend(cairo.EXTEND_PAD)
    cr.paint()
    cr.restore()
    return True


def background(prefs, texture=None):
    path = prefs["wallpaper"]
    if path and Path(path).is_file():
        try:
            picture = Gtk.Picture.new_for_paintable(texture or wallpaper_texture(path))
        except (GLib.Error, OSError, ImportError):
            pass
        else:
            picture.set_can_shrink(True)
            picture.set_content_fit({"cover": Gtk.ContentFit.COVER, "contain": Gtk.ContentFit.CONTAIN,
                                     "fill": Gtk.ContentFit.FILL}[prefs["fit"]])
            return picture
    canvas = Gtk.DrawingArea()
    canvas.set_draw_func(draw, prefs["accent"])
    return canvas


def lock_background(prefs, target):
    """Prepare a dimmed wallpaper so locking never waits on image generation."""
    width, height = 1920, 1080
    surface = cairo.ImageSurface(cairo.FORMAT_RGB24, width, height)
    cr = cairo.Context(surface)
    if not paint_wallpaper(cr, prefs, width, height):
        cr.save()
        draw(None, cr, width, height, prefs["accent"])
        cr.restore()
    cr.set_source_rgba(0.06, 0.09, 0.14, 0.48)
    cr.paint()
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_suffix(".tmp")
    surface.write_to_png(str(temporary))
    temporary.replace(target)


def canvas_offsets(x, y, width, height):
    """The dots travel with windows. The more distant wallpaper moves slowly."""
    import math
    # Keep a small overscan on every edge, even after long trips across the canvas.
    def drift(distance, size):
        margin = max(1, round(size * 0.06))
        return round(margin * (1 + math.sin(distance / (margin * 12))))

    return drift(x, width), drift(y, height), -x % 30, -y % 30


class CanvasBackground(Gtk.DrawingArea):
    def __init__(self, prefs):
        super().__init__()
        self.prefs = prefs
        self.offset = (0, 0)
        self.size = None
        self.set_draw_func(self.paint)

    def move(self, x, y):
        if self.offset != (x, y):
            self.offset = x, y
            self.queue_draw()

    def prepare(self, width, height):
        self.image = cairo.ImageSurface(cairo.FORMAT_RGB24, width, height)
        cr = cairo.Context(self.image)
        cr.save()
        draw(None, cr, width, height, self.prefs["accent"])
        cr.restore()
        paint_wallpaper(cr, self.prefs, width, height)

    def paint(self, area, cr, width, height):
        # Reuse the initial wallpaper texture across scale changes. In
        # particular, never reload a large photo while the display resizes.
        if self.size is None:
            self.size = width, height
            self.prepare(width + 2*max(1, round(width*0.06)), height + 2*max(1, round(height*0.06)))
        base_w, base_h = self.size
        dx, dy, gx, gy = canvas_offsets(*self.offset, base_w, base_h)
        cr.save()
        cr.scale(width/base_w, height/base_h)
        cr.set_source_surface(self.image, -dx, -dy)
        cr.paint()
        cr.restore()
        if not self.prefs["canvas_grid_enabled"]:
            return
        cr.set_source_rgba(0.88, 0.95, 1, 0.32)
        for y in range(gy, height+1, 30):
            for x in range(gx, width+1, 30):
                cr.rectangle(x-1, y-1, 2, 2)
        cr.fill()
