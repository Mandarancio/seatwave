// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include <gio/gdesktopappinfo.h>
#include <gtk/gtk.h>
#include <math.h>
#include <json-c/json.h>
#include <pango/pangocairo.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "jrwm.h"
#include "viewporter.h"
#include <wayland-cursor.h>
#include "palette.h"
#include <xkbcommon/xkbcommon.h>

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wp_viewporter *viewporter;
static struct wl_registry *globals;
static GPtrArray *apps;

enum Action {
	FULL,
	MINIMIZE,
	UNMINIMIZE,
	ZOOM,
	CLOSE,
	SETTINGS,
	STATUS,
	APPS,
	PREV,
	NEXT,
	TASK,
	DESKTOP,
	PAGE,
	SEARCH,
	CLEAR_SEARCH,
	CATEGORY,
	LAUNCH,
	LOCK,
	POWER,
	POWER_PICK,
	POWER_RUN,
	CANCEL,
	TILE,
	SPACE_PAGE,
	SNAP,
	WORKSPACE,
	SWITCH_SPACE,
	SEND,
	PAIR,
	SELECT_TAB,
	STACK_TAB,
	PAUSE_PAIR
};

struct Button {
	struct Rect rect;
	enum Action action;
	struct Window *window;
	int value;
};

struct Surface {
	struct wl_surface *wl;
	struct wp_viewport *viewport;
	int dest_width, dest_height;
	struct river_decoration_v1 *decoration;
	struct river_shell_surface_v1 *shell;
	struct river_node_v1 *node;
	struct Output *output;
	struct Window *window;
	int width, height, count, edge;
	int offset_x, offset_y;
	uint32_t seats, tab_signature;
	char *caption;
	bool maximized, csd, paired, tabbed, tab_preview, hint_below, adwaita, fixed;
	unsigned hint_accent;
	int shadow;
	bool panel;
	int64_t fade_start;
	enum Snap preview_snap;
	int index;
	json_object *status, *items[128];
	struct Button buttons[128];
	GArray *cards;
	GPtrArray *catalog;
	struct Palette *palette;
};

static void drop(struct Surface **slot) {
	struct Surface *s = *slot;
	if (!s)
		return;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->hover == s)
			seat->hover = NULL;
	if (s->node)
		river_node_v1_destroy(s->node);
	if (s->shell)
		river_shell_surface_v1_destroy(s->shell);
	if (s->decoration)
		river_decoration_v1_destroy(s->decoration);
	if (s->viewport)
		wp_viewport_destroy(s->viewport);
	wl_surface_destroy(s->wl);
	g_clear_pointer(&s->cards, g_array_unref);
	g_clear_pointer(&s->palette,palette_free);
	g_clear_pointer(&s->catalog, g_ptr_array_unref);
	free(s->caption);
	json_object_put(s->status);
	free(s);
	*slot = NULL;
}

void desktop_resize_panels(struct Output *o, int count) {
	if (count == o->panel_count)
		return;
	for (int i = count; i < o->panel_count; i++) {
		drop(&o->panels[i].surface);
		json_object_put(o->panels[i].config);
	}
	o->panels = g_renew(struct Panel, o->panels, count);
	for (int i = o->panel_count; i < count; i++)
		o->panels[i] = (struct Panel){0};
	o->panel_count = count;
}

static void invalidate_window(struct Surface *s, struct Window *w) {
	for (int j = 0; s && j < s->count; j++)
		if (s->buttons[j].window == w)
			s->buttons[j] = (struct Button){0};
}

void desktop_remove_window(struct Window *w) {
	drop(&w->minimize_surface);
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link)
		invalidate_window(p->frame[0], w);
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		invalidate_window(seat->view.surface, w);
		if (seat->view.drag == w) {
			if (seat->view.mode == VIEW_CANVAS)
				history_end(seat);
			seat->view.drag = NULL;
			seat->view.pressed = false;
		}
		if (seat->view.surface && seat->view.surface->cards)
			g_array_set_size(seat->view.surface->cards, 0);
		seat->recent = g_list_remove(seat->recent, w);
		if (seat->switch_target == w)
			seat->switch_target = NULL;
		if (seat->detach_target == w)
			seat->detach_target = NULL;
		if (seat->desktop_focus == w)
			seat->desktop_focus = NULL;
	}
	for (int i = 0; i < 4; i++)
		drop(&w->frame[i]);
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		if (o->menu_window == w) {
			o->menu_window = NULL;
			o->menu_open = false;
		}
		// Invalidate only controls referencing this window before the next render.
		invalidate_window(o->unzoom, w);
		invalidate_window(o->menu, w);
		for (int i = 0; i < o->panel_count; i++)
			invalidate_window(o->panels[i].surface, w);
	}
}

void desktop_remove_output(struct Output *o) {
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->view.surface && seat->view.surface->output == o) {
			seat->view.mode = VIEW_NONE;
			seat->view.transition = 0;
			drop(&seat->view.surface);
		}
	drop(&o->dismiss);
	drop(&o->unzoom);
	drop(&o->tip);
	desktop_resize_panels(o, 0);
	drop(&o->menu);
}

void desktop_global(struct wl_registry *registry, uint32_t id, const char *name, uint32_t version) {
	globals = registry;
	if (!strcmp(name, "wp_viewporter"))
		viewporter = wl_registry_bind(registry, id, &wp_viewporter_interface, 1);
	if (!strcmp(name, "wl_compositor"))
		compositor = wl_registry_bind(registry, id, &wl_compositor_interface, 1);
	if (!strcmp(name, "wl_shm"))
		shm = wl_registry_bind(registry, id, &wl_shm_interface, 1);
}

bool desktop_ready(void) { return compositor && shm; }

static struct Surface *surface(struct Surface **slot, struct Window *w, struct Output *o) {
	if (*slot)
		return *slot;
	struct Surface *s = calloc(1, sizeof *s);
	s->wl = wl_compositor_create_surface(compositor);
	wl_surface_set_user_data(s->wl, s);
	s->window = w;
	s->output = o;
	if (!w) {
		s->shell = river_window_manager_v1_get_shell_surface(window_manager_v1, s->wl);
		s->node = river_shell_surface_v1_get_node(s->shell);
		if (!o) {
			struct wl_region *empty = wl_compositor_create_region(compositor);
			wl_surface_set_input_region(s->wl, empty);
			wl_region_destroy(empty);
		}
	}
	*slot = s;
	return s;
}

// Shell controls are drawn in the original UI pixels. Map their buffers
// to the corresponding logical rectangle, including fractional output zoom.
static void destination(struct Surface *s, int width, int height) {
	if (!viewporter)
		return;
	if (!s->viewport)
		s->viewport = wp_viewporter_get_viewport(viewporter, s->wl);
	s->dest_width = MAX(1, width);
	s->dest_height = MAX(1, height);
	wp_viewport_set_destination(s->viewport, s->dest_width, s->dest_height);
}

static int logical(struct Output *o, int size) {
	return round(size/(o->ui_scale ?: 1.));
}

static int pixels(struct Output *o, int size) {
	return round(size*(o->ui_scale ?: 1.));
}

static void release(void *data, struct wl_buffer *buffer) { wl_buffer_destroy(buffer); }
static const struct wl_buffer_listener listener = {.release = release};

static void color(cairo_t *cr, unsigned rgb) {
	cairo_set_source_rgb(cr, (rgb >> 16) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255.);
}

static void rounded(cairo_t *cr, int x, int y, int w, int h, int radius) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - radius, y + radius, radius, -G_PI_2, 0);
	cairo_arc(cr, x + w - radius, y + h - radius, radius, 0, G_PI_2);
	cairo_arc(cr, x + radius, y + h - radius, radius, G_PI_2, G_PI);
	cairo_arc(cr, x + radius, y + radius, radius, G_PI, 3 * G_PI_2);
	cairo_close_path(cr);
}

static void box(cairo_t *cr, int x, int y, int w, int h, int radius, unsigned rgb) {
	color(cr, rgb);
	rounded(cr, x, y, w, h, radius);
	cairo_fill(cr);
}

static cairo_t *begin(struct Surface *s, int width, int height, unsigned bg) {
	s->width = width;
	s->height = height;
	s->count = 0;
	cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
	cairo_t *cr = cairo_create(image);
	cairo_surface_destroy(image);
	color(cr, bg);
	cairo_paint(cr);
	return cr;
}

// Copy the finished frame to an anonymous file. River retains its
// own fd after pool destruction and releases the buffer asynchronously.
static void commit(struct Surface *s, cairo_t *cr) {
	if (s->output && s == s->output->menu && s->fade_start) {
		cairo_set_operator(cr, CAIRO_OPERATOR_DEST_IN);
		cairo_set_source_rgba(cr, 0, 0, 0, 1 - 0.8*animation_step(&s->fade_start));
		cairo_paint(cr);
	}
	cairo_surface_t *image = cairo_get_target(cr);
	cairo_surface_flush(image);
	int stride = cairo_image_surface_get_stride(image);
	int size = stride * s->height;
	int fd = memfd_create("seatwave-shell", MFD_CLOEXEC);
	if (fd < 0 || !size || write(fd, cairo_image_surface_get_data(image), size) != size) {
		if (fd >= 0)
			close(fd);
		cairo_destroy(cr);
		return;
	}
	cairo_destroy(cr);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buffer =
	    wl_shm_pool_create_buffer(pool, 0, s->width, s->height, stride, WL_SHM_FORMAT_ARGB8888);
	wl_buffer_add_listener(buffer, &listener, NULL);
	wl_shm_pool_destroy(pool);
	close(fd);
	if (s->shell)
		river_shell_surface_v1_sync_next_commit(s->shell);
	else
		river_decoration_v1_sync_next_commit(s->decoration);
	wl_surface_attach(s->wl, buffer, 0, 0);
	wl_surface_damage(s->wl, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(s->wl);
}

static void styled_label(cairo_t *cr, const char *str, int x, int y, int width, unsigned rgb,
                         bool center, const char *description) {
	if (!str || width < 6)
		return;
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *font = pango_font_description_from_string(description);
	pango_layout_set_font_description(l, font);
	pango_font_description_free(font);
	pango_layout_set_single_paragraph_mode(l, true);
	pango_layout_set_text(l, str, -1);
	pango_layout_set_width(l, width * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	if (center)
		pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	int height;
	pango_layout_get_pixel_size(l, NULL, &height);
	cairo_move_to(cr, x, y - height / 2);
	color(cr, rgb);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

static void label(cairo_t *cr, const char *str, int x, int y, int width, unsigned rgb, bool center) {
	styled_label(cr, str, x, y, width, rgb, center, "Sans Medium 13px");
}

static const char *title(struct Window *w) {
	return w->title && *w->title ? w->title : w->app_id ? w->app_id : "Window";
}

static unsigned seat_rgb(struct Seat *s) {
	uint32_t *c =
	    s->index >= 0 && s->index < seat_color_count ? seat_colors[s->index] : focused_color;
	return (c[0] >> 24 << 16) | (c[1] >> 24 << 8) | (c[2] >> 24);
}

static struct Output *seat_menu(struct Seat *seat) {
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link)
		if (o->menu_open && o->menu_seat == seat)
			return o;
	return NULL;
}

static bool window_has_focus(struct Seat *seat, struct Window *w) {
	return !seat->ls_focused && seat_window(seat) == w && !seat_menu(seat);
}

static int badges(cairo_t *cr, struct Window *w, int x, int y, int limit, int diameter) {
	struct Seat *seat;
	wl_list_for_each_reverse(seat, &wm.seats, link) {
		if (!window_has_focus(seat, w) || x + diameter > limit)
			continue;
		char id[12];
		snprintf(id, sizeof id, "%d", seat->index + 1);
		box(cr, x, y - diameter/2, diameter, diameter, diameter/2, seat_rgb(seat));
		label(cr, seat->index < 0 ? "D" : id, x, y, diameter, 0x09131f, true);
		x += diameter + 4;
	}
	return x;
}

// Use GTK only for icon theme lookup. Wayland input stays on River's
// seat-specific connection. Reuse decoded icons across panel redraws.
static void app_icon(cairo_t *cr, int x, int y, const char *id, GAppInfo *app, int size) {
	static GtkIconTheme *theme;
	static GHashTable *cache;
	if (!theme) {
		theme = gtk_icon_theme_new();
		gtk_icon_theme_set_custom_theme(theme, "Papirus");
		cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
	}
	if (!id || !*id)
		id = "application-x-executable";
	g_autofree char *key = g_strdup_printf("%d:%s", size, id);
	GdkPixbuf *pixels = g_hash_table_lookup(cache, key);
	if (!pixels) {
		g_autoptr(GDesktopAppInfo) desktop = NULL;
		if (!app && !g_str_has_prefix(id, "rgba:") && !strchr(id, '/') && !g_str_has_prefix(id, "applications-")) {
			g_autofree char *file = g_strconcat(id, ".desktop", NULL);
			desktop = g_desktop_app_info_new(file);
			app = G_APP_INFO(desktop);
		}
		GIcon *icon = app ? g_app_info_get_icon(app) : NULL;
		g_autoptr(GtkIconInfo) info = icon ? gtk_icon_theme_lookup_by_gicon(
		    theme, icon, size, GTK_ICON_LOOKUP_FORCE_SIZE) : NULL;
		if (g_str_has_prefix(id, "rgba:")) {
			gsize len;
			g_autofree guchar *data = g_base64_decode(id+5, &len);
			if (len == 22*22*4) {
				g_autoptr(GdkPixbuf) raw = gdk_pixbuf_new_from_data(
				    data, GDK_COLORSPACE_RGB, true, 8, 22, 22, 22*4, NULL, NULL);
				pixels = gdk_pixbuf_scale_simple(raw, size, size, GDK_INTERP_BILINEAR);
			}
		} else if (g_path_is_absolute(id)) {
			pixels = gdk_pixbuf_new_from_file_at_scale(id, size, size, true, NULL);
		} else if (info) {
			pixels = gtk_icon_info_load_icon(info, NULL);
		} else {
			pixels = gtk_icon_theme_load_icon(theme, id, size, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
		}
		if (!pixels)
			pixels = gtk_icon_theme_load_icon(theme, "application-x-executable", size,
							  GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
		if (!pixels)
			return;
		if (g_hash_table_size(cache) >= 512)
			g_hash_table_remove_all(cache);
		g_hash_table_insert(cache, g_steal_pointer(&key), pixels);
	}
	gdk_cairo_set_source_pixbuf(cr, pixels, x, y);
	cairo_paint(cr);
}

static bool hovered(struct Surface *s, struct Rect r) {
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->hover == s && seat->x >= r.x && seat->x < r.x + r.width &&
		    seat->y >= r.y && seat->y < r.y + r.height)
			return true;
	return false;
}

static void button(struct Surface *s, cairo_t *cr, int x, int y, int width, const char *text,
		   enum Action action, struct Window *w, int value, unsigned bg) {
	if (s->count >= G_N_ELEMENTS(s->buttons))
		return;
	struct Rect hit = {x, y, width, 32};
	// Include the screen edge and the padding around the painted taskbar.
	if (s->panel) {
		hit.y = 0;
		hit.height = s->height;
		if (x == 6) {
			hit.width += x;
			hit.x = 0;
		}
		if (x + width == s->width - 6)
			hit.width += 6;
	}
	s->buttons[s->count++] = (struct Button){hit, action, w, value};
	bool hot = hovered(s, s->buttons[s->count - 1].rect);
	bool warning = action == STATUS && value > 0;
	if (warning)
		bg = value == 2 ? 0x7e2339 : 0x472536;
	box(cr, x + 2, y + 1, width - 4, 30, 9, hot && !warning ? 0x405579 : bg);
	int left = x + 9;
	if (action == TASK && width >= 32 && s->output->panels[s->index].compact) {
		app_icon(cr, left, y+5, w->app_id, NULL, 22);
		badges(cr, w, left+26, y+16, x+width-2, 20);
		return;
	}
	if (action == TASK && width >= 60) {
		app_icon(cr, left, y+5, w->app_id, NULL, 22);
		left = badges(cr, w, left+28, y+16, x+width-24, 20);
	}
	bool center = action != TASK;
	label(cr, text, center ? x : left, y + 16, center ? width : x + width - left - 6,
	      warning ? 0xff9aa6 : action == TASK && w->minimized ? 0x95a6bb : 0xf2f6ff, center);
}

// Use the same center distance from the top and side of the Adwaita frame.
enum { BADGE_RADIUS = 9, ADWAITA_CENTER = FRAME + ADWAITA_TITLE / 2 };

struct ControlLayout {
	int inset, step;
};

static struct ControlLayout controls_for(bool adwaita) {
	return adwaita ? (struct ControlLayout){ADWAITA_CENTER, 31} : (struct ControlLayout){26, 34};
}

static void adwaita_control(cairo_t *cr, enum Action action, bool hot, bool focused, bool maximized) {
	// GNOME-style buttons have a 22 px disc and small, square-ended glyphs.
	unsigned hover = action == CLOSE ? 0xcd475e : 0x3a4b67;
	color(cr, hot ? hover : focused ? 0x2b364d : 0x252f41);
	cairo_arc(cr, 0, 0, 11, 0, 2 * G_PI);
	cairo_fill(cr);
	color(cr, hot || focused ? 0xf3f6ff : 0x8992a1);
	cairo_set_line_width(cr, 2);
	if (action == CLOSE) {
		cairo_move_to(cr, -3.5, -3.5);
		cairo_line_to(cr, 3.5, 3.5);
		cairo_move_to(cr, 3.5, -3.5);
		cairo_line_to(cr, -3.5, 3.5);
	} else if (action == MINIMIZE) {
		cairo_move_to(cr, -4, 3);
		cairo_line_to(cr, 4, 3);
	} else if (maximized) {
		cairo_rectangle(cr, -3, -1, 5, 5);
		cairo_move_to(cr, -2, -4);
		cairo_line_to(cr, 4, -4);
		cairo_line_to(cr, 4, 2);
	} else {
		cairo_rectangle(cr, -3, -3, 6, 6);
	}
	cairo_stroke(cr);
}

// Keep the full title row clickable around each icon.
static void window_control(struct Surface *s, cairo_t *cr, struct Window *w,
			   int x, int y, int width, enum Action action) {
	int height = s->window ? titlebar_height : COMPACT_TITLE;
	struct Rect hit = {x, y + FRAME, width, height};
	s->buttons[s->count++] = (struct Button){hit, action, w, 0};
	bool hot = hovered(s, hit);
	cairo_save(cr);
	cairo_translate(cr, x + width / 2, y + (s->adwaita ? ADWAITA_CENTER : (FRAME + height) / 2));
	if (s->adwaita) {
		adwaita_control(cr, action, hot, s->seats != 0, is_maximized(w));
		cairo_restore(cr);
		return;
	}
	if (s->window) {
		if (action == CLOSE)
			box(cr, -width/2, -7, 1, 14, 0, 0x627588);
		if (hot)
			box(cr, -width/2+2, -12, width-4, 24, 6, action == CLOSE ? 0xd44957 : 0x5379a2);
		color(cr, hot ? 0xffffff : action == CLOSE ? 0xffa99e : 0xdfebfb);
		cairo_set_line_width(cr, 1.7);
	} else {
		// Overview controls sit on top of arbitrary application content.
		color(cr, hot ? (action == CLOSE ? 0xcd475e : 0x526581) : 0x39465e);
		cairo_arc(cr, 0, 0, 10, 0, 2 * G_PI);
		cairo_fill(cr);
		color(cr, 0xf2f6ff);
		cairo_set_line_width(cr, 1.5);
	}
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	double half = s->window ? 5 : 3.5;
	if (action == CLOSE) {
		double d = half - 0.5;
		cairo_move_to(cr, -d, -d);
		cairo_line_to(cr, d, d);
		cairo_move_to(cr, d, -d);
		cairo_line_to(cr, -d, d);
	} else if (action == UNMINIMIZE) {
		cairo_move_to(cr, -4, 2);
		cairo_line_to(cr, 0, -2);
		cairo_line_to(cr, 4, 2);
	} else if (action == MINIMIZE) {
		cairo_move_to(cr, -half, s->window ? 1 : 2);
		cairo_line_to(cr, half, s->window ? 1 : 2);
	} else if (is_maximized(w)) {
		if (s->window)
			cairo_scale(cr, 1.25, 1.25);
		cairo_rectangle(cr, -4, -2, 6, 6);
		cairo_move_to(cr, -2, -4);
		cairo_line_to(cr, 4, -4);
		cairo_line_to(cr, 4, 2);
	} else {
		cairo_rectangle(cr, -half, -half, 2*half, 2*half);
	}
	cairo_stroke(cr);
	cairo_restore(cr);
}

// Paint each of the four strips in the same frame-relative coordinates.
// Client-side headers keep their own input and a backing under the corner arcs.
// Match libadwaita's --window-radius. The outer contour and the
// client mask must share a centre to keep the border uniformly thick.
enum { SHADOW = 24, CLIENT_RADIUS = 15, RADIUS = CLIENT_RADIUS + FRAME };

static int frame_overlap(int width, int height, int title, int shadow) {
	return shadow ? MIN(CLIENT_RADIUS, MIN(width, height+title)/2) : 0;
}

static void frame_background(cairo_t *cr, struct Window *w, int title, int shadow, int cw, int ch) {
	int width = cw + 2 * FRAME;
	int height = ch + title + 2 * FRAME;
	int radius = shadow ? MIN(RADIUS, MIN(width, height) / 2) : 0;
	if (shadow) {
		// Nested contours give a soft shadow with a slight downward offset.
		for (int spread = 18; spread > 0; spread--) {
			rounded(cr, -spread, 5-spread, width+2*spread, height+2*spread,
				radius+spread);
			cairo_set_source_rgba(cr, 0.01, 0.02, 0.05, (19-spread)*0.0035);
			cairo_fill(cr);
		}
	}
	// A 4 px rectangular inset can still cross the 19 px arc by 2 px.
	// Back the exposed corner with the shadow colour before drawing the rim.
	if (shadow) {
		cairo_rectangle(cr, FRAME, FRAME+title, cw, ch);
		color(cr, 0x0b1120);
		cairo_fill(cr);
	}
	struct Seat *seat;
	int count = 0;
	wl_list_for_each(seat, &wm.seats, link)
		if (window_has_focus(seat, w))
			count++;
	cairo_pattern_t *accent = cairo_pattern_create_linear(0, 0, width, 0);
	int index = 0;
	wl_list_for_each_reverse(seat, &wm.seats, link) {
		if (!window_has_focus(seat, w))
			continue;
		unsigned rgb = seat_rgb(seat);
		double stop = count > 1 ? (double)index / (count-1) : 0;
		cairo_pattern_add_color_stop_rgb(accent, stop, (rgb >> 16) / 255.,
			((rgb >> 8) & 255) / 255., (rgb & 255) / 255.);
		index++;
	}
	if (!count)
		cairo_pattern_add_color_stop_rgb(accent, 0, 0.38, 0.45, 0.56);
	rounded(cr, 0, 0, width, height, radius);
	cairo_clip(cr);
	color(cr, 0x161c2a);
	cairo_paint(cr);
	cairo_set_source(cr, accent);
	cairo_paint_with_alpha(cr, count ? 0.16 : 0.04);
	rounded(cr, 1, 1, width-2, height-2, MAX(0, radius-1));
	cairo_set_line_width(cr, count ? 2 : 1);
	cairo_stroke(cr);
	cairo_pattern_destroy(accent);
}

// Side strips sit above the client. Their inner arc covers square client
// corners. The top and bottom strips back transparent CSD corners from below.
void frame_clip(cairo_t *cr, int width, int height, int title, int shadow, int edge, int backing) {
	int margin = FRAME+shadow;
	if (edge == 4 || edge == 8) {
		int inner = frame_overlap(width, height, title, shadow);
		cairo_rectangle(cr, -shadow, FRAME+title, width+2*margin, height);
		rounded(cr, FRAME, FRAME, width, height+title, inner);
	} else if (backing) {
		cairo_rectangle(cr, -shadow, edge == 1 ? -shadow : height+FRAME, width+2*margin, margin);
		cairo_rectangle(cr, FRAME, FRAME, width, height);
		rounded(cr, FRAME, FRAME, width, height, backing);
	} else {
		return;
	}
	cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
	cairo_clip(cr);
}

enum { TAB_RADIUS = 8, TAB_RISE = 6, TAB_JOIN = 10, TAB_LINE = 2 };

// Tiled and maximized tabs share one baseline and leave the top border
// clear. The drop preview and pointer target use this same geometry.
int tab_height(struct Window *w, bool active, int available) {
	if (!active || !w->floating || w->snap != FREE)
		return titlebar_height - 2;
	return titlebar_height + FRAME + CLAMP(available, 0, TAB_RISE);
}

// Paint last so both concave corners extend over the neighboring tabs.
// Each quarter circle is tangent to the tab edge and the accent line.
void draw_tab_base(cairo_t *cr, struct Rect tab, unsigned accent) {
	int left = tab.x, right = left + tab.width;
	int y = tab.y + tab.height - TAB_LINE - TAB_JOIN;
	cairo_new_path(cr);
	cairo_arc_negative(cr, left-TAB_JOIN, y, TAB_JOIN, G_PI_2, 0);
	cairo_line_to(cr, left, y+TAB_JOIN);
	cairo_close_path(cr);
	// Leave the label and icon between the two corners untouched.
	cairo_move_to(cr, right, y+TAB_JOIN);
	cairo_arc_negative(cr, right+TAB_JOIN, y, TAB_JOIN, G_PI, G_PI_2);
	cairo_close_path(cr);
	color(cr, accent);
	cairo_fill(cr);
}

static int tab_inset(int row, int height) {
	if (row < TAB_RADIUS) {
		double d = TAB_RADIUS-row-0.5;
		return round(TAB_RADIUS-sqrt(TAB_RADIUS*TAB_RADIUS-d*d));
	}
	double d = row+0.5-(height-TAB_LINE-TAB_JOIN);
	if (d <= 0 || d >= TAB_JOIN)
		return 0;
	return round(sqrt(TAB_JOIN*TAB_JOIN-d*d)-TAB_JOIN);
}

bool tab_contains(struct Window *w, int x, int y) {
	struct Rect r = w->tab_rect;
	if (!w->stack_id || y < r.y || y >= r.y+r.height)
		return false;
	int inset = tab_inset(y-r.y, r.height);
	return x >= r.x+inset && x < r.x+r.width-inset;
}

static void frame_input(struct Surface *s, int underlay) {
	// Exclude every shadow pixel so clicks pass through to the next window.
	struct wl_region *region = wl_compositor_create_region(compositor);
	bool side = s->edge == 4 || s->edge == 8;
	int x = s->edge == 8 ? s->width-s->shadow-FRAME : s->shadow;
	int y = s->edge == 1 ? s->shadow : (s->edge == 2 ? underlay : 0);
	int width = side ? FRAME : s->width - 2*s->shadow;
	int height = side ? s->height : s->height - s->shadow - underlay;
	wl_region_add(region, x, y, width, height);
	if (s->edge == 1 && s->tabbed) {
		struct Rect r = s->window->tab_rect;
		for (int row = 0; row < r.height && r.y+row-s->offset_y < y; row++) {
			int inset = tab_inset(row, r.height);
			wl_region_add(region, r.x-s->offset_x+inset, r.y+row-s->offset_y, r.width-2*inset, 1);
		}
	}
	wl_surface_set_input_region(s->wl, region);
	wl_region_destroy(region);
}

static unsigned tab_ink(unsigned accent) {
	double light = 0;
	const double weights[] = {0.0722, 0.7152, 0.2126};
	for (int i = 0; i < 3; i++, accent >>= 8) {
		double c = (accent & 255)/255.;
		light += weights[i]*(c <= .04045 ? c/12.92 : pow((c+.055)/1.055, 2.4));
	}
	return light > .179 ? 0x000000 : 0xffffff;
}

// Allocate hit targets only for the visible portion. The stack itself has
// no fixed size. Scrolling moves the active tab and the visible range.
static void draw_tabs(struct Surface *s, cairo_t *cr, struct Window *w, int x, int center, int width,
                      int rise, unsigned accent) {
	w->tab_rect = (struct Rect){0};
	g_autoptr(GPtrArray) tabs = g_ptr_array_new();
	struct Window *p;
	int selected = 0;
	wl_list_for_each_reverse(p, &wm.windows, link) {
		if (p != w && !same_stack(w, p))
			continue;
		if (p == w)
			selected = tabs->len;
		g_ptr_array_add(tabs, p);
	}
	int n = tabs->len;
	if (!n || width < 24)
		return;
	int visible = MIN(n, CLAMP(width/90, 1, 120));
	if (visible < n && width > 96) {
		char progress[32];
		snprintf(progress, sizeof progress, "%d/%d", selected+1, n);
		struct Rect counter = {x+width-50, center-11, 50, 22};
		struct Window *next = tabs->pdata[(selected+1)%n];
		s->buttons[s->count++] = (struct Button){counter, SELECT_TAB, next, 1};
		box(cr, counter.x, counter.y, 50, 22, 7, hovered(s, counter) ? 0x405579 : 0x192132);
		label(cr, progress, counter.x, center, 50, 0xc3d0e4, true);
		width -= 52;
		visible = CLAMP(width/90, 1, visible);
	}
	struct Rect selected_tab = {0};
	int bottom = s->height;
	int first = CLAMP(selected-visible/2, 0, n-visible);
	for (int i = 0; i < visible; i++) {
		p = tabs->pdata[first+i];
		int left = x+width*i/visible, length = x+width*(i+1)/visible-left;
		bool active = p == w;
		int top = bottom - tab_height(w, active, rise);
		int mid = (top+bottom)/2-1;
		struct Rect hit = {left, top, length, bottom-top};
		if (active) {
			selected_tab = (struct Rect){left+1, top, length-3, bottom-top};
			w->tab_rect = (struct Rect){selected_tab.x+s->offset_x, top+s->offset_y,
			                            selected_tab.width, selected_tab.height};
		} else {
			s->buttons[s->count++] = (struct Button){hit, SELECT_TAB, p, 0};
		}

		// The client seam clips the lower arcs flat.
		box(cr, left+1, top, length-3, bottom-top+TAB_RADIUS, TAB_RADIUS, active ? accent : 0x547495);
		if (!active)
			box(cr, left+2, top+1, length-5, bottom-top+TAB_RADIUS, TAB_RADIUS-1,
			    hovered(s, hit) ? 0x405579 : 0x293c55);
		int inset = 8;
		if (length >= 80) {
			app_icon(cr, left+8, mid-8, p->app_id, NULL, 16);
			inset += 21;
		}
		unsigned ink = active ? tab_ink(accent) : 0xd3e0f1;
		styled_label(cr, title(p), left+inset, mid, length-inset-8,
		             ink, false, active ? "Sans Bold 13px" : "Sans Medium 13px");
	}
	draw_tab_base(cr, selected_tab, accent);
	box(cr, s->shadow+FRAME, bottom-TAB_LINE, s->width-2*(s->shadow+FRAME), TAB_LINE, 0, accent);
}

void render_frame(struct Window *w) {
	// A size proposal can be delayed or rejected. Frame the content River
	// actually has, including when a client rounds to its own size increments.
	int width = w->client_width, height = w->client_height;
	if (w->fullscreen || width <= 0 || height <= 0) {
		for (int i = 0; i < 4; i++)
			drop(&w->frame[i]);
		return;
	}
	// Suppress the client's exterior shadow, never its header or controls.
	river_window_v1_set_content_clip_box(w->obj, 0, 0, w->csd ? width : 0, w->csd ? height : 0);
	bool native = w->csd && !w->stack_id;
	bool adwaita = !native && adwaita_controls();
	int title_height = native ? 0 : titlebar_height;
	int shadow = w->floating && w->snap == FREE ? SHADOW : 0;
	int margin = shadow + FRAME;
	int underlay = native ? MIN(20, MIN(height, width)/2) : 0;
	int overlap = frame_overlap(width, height, title_height, shadow);
	int edges[] = {1, 4, 8, 2};
	struct Rect rects[] = {
		{-margin, -title_height-margin, width+2*margin, title_height+margin+underlay},
		{-margin, 0, margin+overlap, height},
		{width-overlap, 0, margin+overlap, height},
		{-margin, height-underlay, width+2*margin, margin+underlay}
	};
	uint32_t seats = 0;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (window_has_focus(seat, w) && seat->index < 30)
			seats |= 1u << (seat->index + 1);
	uint32_t signature = 0;
	int rise = 0;
	unsigned accent = 0;
	if (w->stack_id) {
		struct Output *o = w->space->output;
		if (o && shadow)
			rise = CLAMP(w->layout.y-titlebar_height-FRAME-o->windowed.y, 0, TAB_RISE);
		accent = tab_accent();
		signature = accent | (rise << 24);
		struct Window *p;
		wl_list_for_each(p, &wm.windows, link)
			if (same_stack(w, p))
				signature = signature*33u + g_str_hash(title(p)) + window_id(p);
	}
	for (int i = 0; i < 4; i++) {
		if (w->frame[i] && w->frame[i]->csd != native)
			drop(&w->frame[i]);
		struct Surface *s = surface(&w->frame[i], w, NULL);
		struct Rect r = rects[i];
		s->edge = edges[i];
		if (!s->decoration) {
			bool below = native && (i == 0 || i == 3);
			s->decoration = below ? river_window_v1_get_decoration_below(w->obj, s->wl)
			                      : river_window_v1_get_decoration_above(w->obj, s->wl);
		}
		s->offset_x = r.x;
		s->offset_y = r.y;
		river_decoration_v1_set_offset(s->decoration, r.x, r.y);
		bool header = !i && !native;
		if ((!header || (s->tab_signature == signature && s->adwaita == adwaita)) && s->tabbed == !!w->stack_id && s->fixed == fixed_size(w) &&
		    s->width == r.width && s->height == r.height && s->seats == seats &&
		    s->shadow == shadow && s->paired == (w->group && !w->pair_paused) &&
		    (!header || (s->maximized == is_maximized(w) && s->caption &&
				 !strcmp(s->caption, title(w)))))
			continue;
		s->seats = seats;
		s->shadow = shadow;
		s->paired = w->group && !w->pair_paused;
		s->csd = native;
		s->tabbed = w->stack_id;
		s->fixed = fixed_size(w);
		s->tab_signature = signature;
		if (header) {
			s->adwaita = adwaita;
			s->maximized = is_maximized(w);
			free(s->caption);
			s->caption = strdup(title(w));
		}
		cairo_t *cr = begin(s, r.width, r.height, 0);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_save(cr);
		cairo_translate(cr, -r.x - FRAME, -r.y - title_height - FRAME);
		frame_clip(cr, width, height, title_height, shadow, s->edge, underlay);
		frame_background(cr, w, title_height, shadow, width, height);
		cairo_restore(cr);
		if (header) {
			struct ControlLayout controls = controls_for(adwaita);
			int step = MIN(controls.step, width / 4);
			// Mirror the badge and close control around the frame. Reduce
			// padding before sacrificing the last badge on a narrow client.
			int inset_limit = (width + 2*FRAME - 3*step + step/2 - BADGE_RADIUS)/2;
			int edge = adwaita ? controls.inset :
			           shadow ? CLAMP(inset_limit, FRAME + step/2, controls.inset) : FRAME + step/2;
			int start = shadow + width + 2*FRAME - edge - 2*step - step/2;
			int center = shadow + (adwaita ? ADWAITA_CENTER : (FRAME + titlebar_height) / 2);
			if (adwaita) {
				// Match the GTK header inside the seat-colored frame.
				box(cr, margin, margin, width, title_height+CLIENT_RADIUS,
				    shadow ? MIN(CLIENT_RADIUS, width/2) : 0, 0x1c2537);
			}
			int x = badges(cr, w, shadow + edge - BADGE_RADIUS, center, start, 2*BADGE_RADIUS);
			if (s->paired && x+24 <= start) {
				color(cr, 0x9dcaff);
				cairo_set_line_width(cr, 1.5);
				rounded(cr, x+2, center-5, 10, 7, 3);
				rounded(cr, x+8, center-1, 10, 7, 3);
				cairo_stroke(cr);
				x += 24;
			}
			int inset = MAX(x, r.width - start);
			if (w->stack_id)
				draw_tabs(s, cr, w, x+4, center, start-x-8, rise, accent);
			else {
				bool centered = width >= 380;
				int left = centered ? inset : x;
				int room = centered ? r.width - 2*inset : start - x - 6;
				if (adwaita)
					styled_label(cr, title(w), left, center, room, seats ? 0xeef4ff : 0x8992a1,
					             centered, "Inter, Noto Sans Bold 13px");
				else
					label(cr, title(w), left, center, room, 0xe7edf5, centered);
			}
			if (step >= 24) {
				window_control(s, cr, w, start + (s->fixed ? step : 0), s->shadow, step, MINIMIZE);
				if (!s->fixed)
					window_control(s, cr, w, start + step, s->shadow, step, ZOOM);
				window_control(s, cr, w, start + 2 * step, s->shadow, step, CLOSE);
			}
		}
		frame_input(s, underlay);
		commit(s, cr);
	}
}

static const struct { const char *name, *icon; } sections[CATEGORY_COUNT] = {
	[ALL_APPS] = {"All apps", "applications-all"},
	[INTERNET] = {"Internet", "applications-internet"},
	[OFFICE] = {"Office", "applications-office"},
	[GRAPHICS] = {"Graphics", "applications-graphics"},
	[MEDIA] = {"Music & video", "applications-multimedia"},
	[GAMES] = {"Games", "applications-games"},
	[DEVELOPMENT] = {"Development", "applications-development"},
	[EDUCATION] = {"Education", "applications-education"},
	[SYSTEM_TOOLS] = {"System", "applications-system"},
	[UTILITIES] = {"Utilities", "applications-utilities"},
	[OTHER] = {"Other", "applications-other"}
};

static int compare_apps(const void *a, const void *b) {
	const struct App *left = *(struct App *const *)a, *right = *(struct App *const *)b;
	return g_utf8_collate(left->name, right->name);
}

static void load_apps(void) {
	// Keep launch indices stable while another output has an open menu.
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link)
		if (o->menu && o->menu_open && !o->menu_window && apps)
			return;
	g_clear_pointer(&apps, g_ptr_array_unref);
	apps = g_ptr_array_new_with_free_func(app_free);
	GList *all = g_app_info_get_all();
	for (GList *p = all; p; p = p->next)
		if (G_IS_DESKTOP_APP_INFO(p->data) && g_app_info_should_show(p->data) &&
		    g_desktop_app_info_get_filename(p->data))
			g_ptr_array_add(apps, app_new(p->data));
	g_list_free_full(all, g_object_unref);
	g_ptr_array_sort(apps, compare_apps);
}

void launch_origin(struct Seat *seat) {
	wm.last_seat = seat;
	seat->launch_time = g_get_monotonic_time();
	seat->launch_source = (struct Rect){seat->pointer_x-16,seat->pointer_y-16,32,32};
}

void start_app(struct Seat *seat, struct App *app) {
	launch_origin(seat);
	const char *file = g_desktop_app_info_get_filename(G_DESKTOP_APP_INFO(app->info));
	if (file)
		binding_spawn(seat, (union Arg){.v = (char *[]){"seatwave-launch", (char *)file, NULL}});
}

static bool target(struct Surface *s, struct Rect rect, enum Action action, int value) {
	if (s->count >= G_N_ELEMENTS(s->buttons))
		return false;
	s->buttons[s->count++] = (struct Button){rect, action, NULL, value};
	return hovered(s, rect);
}

// Position in panel pixels before converting to the output's logical coordinates.
struct Rect launcher_rect(struct Output *o, int width, int height) {
	int gap = MIN(8, (MIN(width, height)-1)/2);
	int w = MIN(width-2*gap, 734), h = MIN(height-2*gap, 564);
	int x = CLAMP(o->menu_x-w/2, gap, width-w-gap);
	int y = o->menu_panel < 0 ? (height-h)/2 :
	        o->panels[o->menu_panel].top ? gap : height-h-gap;
	return (struct Rect){x, y, w, h};
}

enum PowerChoice { P_LOCK, P_SUSPEND, P_HIBERNATE, P_LOGOUT, P_REBOOT, P_SHUTDOWN };
static const struct {
	const char *name, *icon, *command;
} power_choices[] = {
	[P_LOCK] = {"Lock", "", NULL},
	[P_SUSPEND] = {"Suspend", "", "suspend"},
	[P_HIBERNATE] = {"Hibernate", "", "hibernate"},
	[P_LOGOUT] = {"Log out", "", NULL},
	[P_REBOOT] = {"Reboot", "", "reboot"},
	[P_SHUTDOWN] = {"Shut down", "", "poweroff"},
};

static void render_power(struct Output *o, struct Surface *s, struct Rect b) {
	int choice = o->power_confirm;
	bool confirm = choice >= P_LOGOUT;
	int width = 460, height = confirm ? 168 : 312;
	double scale = MIN(1., MIN((double)b.width/width, (double)b.height/height))/(o->ui_scale ?: 1.);
	int dw = MAX(1, round(width*scale)), dh = MAX(1, round(height*scale));
	destination(s, dw, dh);
	river_node_v1_set_position(s->node, b.x+(o->windowed.width-dw)/2, b.y+(o->windowed.height-dh)/2);
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, width, height, 0);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	box(cr, 0, 0, width, height, 18, 0x536785);
	box(cr, 1, 1, width-2, height-2, 17, 0x151d2e);
	g_autofree char *heading = confirm ? g_strdup_printf("%s?", power_choices[choice].name) : g_strdup("Power");
	styled_label(cr, heading, 20, 32, width-40, 0xf1f5ff, true, "Sans Bold 20px");
	label(cr, confirm ? "All seats will lose this session. Save your work first." :
	      "These actions affect everyone using this computer.", 16, 59, width-32, 0xb5c4db, true);
	if (!confirm) {
		for (int i = 0; i < G_N_ELEMENTS(power_choices); i++) {
			struct Rect r = {20+i%3*142, 82+i/3*86, 136, 80};
			bool hot = target(s, r, POWER_PICK, i) || o->selection == i;
			box(cr, r.x, r.y, r.width, r.height, 12, hot ? 0x32527c : 0x222e43);
			styled_label(cr, power_choices[i].icon, r.x, r.y+26, r.width,
			             i == P_SHUTDOWN ? 0xff9f9f : 0xa2caff, true, "Sans 21px");
			label(cr, power_choices[i].name, r.x, r.y+57, r.width, 0xf1f5ff, true);
		}
	}
	struct Rect cancel = {20, height-54, confirm ? 205 : 420, 36};
	bool hot = o->selection == s->count;
	hot |= target(s, cancel, CANCEL, 0);
	box(cr, cancel.x, cancel.y, cancel.width, cancel.height, 10, hot ? 0x3268b7 : 0x283850);
	label(cr, "Cancel", cancel.x, cancel.y+18, cancel.width, 0xffffff, true);
	if (confirm) {
		struct Rect r = {235, cancel.y, 205, 36};
		hot = target(s, r, POWER_RUN, choice) || o->selection == 1;
		box(cr, r.x, r.y, r.width, r.height, 10, hot ? 0xba4855 : 0x8c3544);
		label(cr, power_choices[choice].name, r.x, r.y+18, r.width, 0xffffff, true);
	}
	commit(s, cr);
}

static void render_launcher(struct Output *o, struct Surface *s, struct Rect b) {
	struct Rect menu = launcher_rect(o, b.width, b.height);
	int width = menu.width, height = menu.height;
	int side = width < 500 ? 48 : 178;
	int content = width - side - 28;
	o->columns = content >= 400 ? 2 : 1;
	int rows = CLAMP((height - 156) / 46, 1, 9);
	o->page_size = rows * o->columns;
	int cell = content / o->columns;
	g_autoptr(GArray) results = app_matches(apps, o->category, o->query);
	int total = results->len;
	int pages = MAX(1, (total + o->page_size - 1) / o->page_size);
	o->app_page = CLAMP(o->app_page, 0, pages - 1);
	int first = o->app_page * o->page_size;
	if (o->selection < first || o->selection >= MIN(total, first+o->page_size))
		o->selection = first;

	destination(s, logical(o, width), logical(o, height));
	river_node_v1_set_position(s->node, b.x + logical(o, menu.x), b.y + logical(o, menu.y));
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, width, height, 0x151d2e);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	box(cr, 0, 0, width, height, 18, 0x384763);
	box(cr, 1, 1, width-2, height-2, 17, 0x151d2e);
	box(cr, 14, 14, width-74, 40, 12, 0x719ce0);
	box(cr, 15, 15, width-76, 38, 11, 0x202c42);
	color(cr, 0xaacbff);
	cairo_set_line_width(cr, 2);
	cairo_arc(cr, 34, 33, 6, 0, 2*G_PI);
	cairo_move_to(cr, 38, 37);
	cairo_line_to(cr, 43, 42);
	cairo_stroke(cr);
	target(s, (struct Rect){14,14,width-114,40}, SEARCH, 0);
	if (o->menu_seat) {
		char number[12];
		int index = o->menu_seat->index;
		snprintf(number, sizeof number, "%d", index+1);
		int badge = width - (*o->query ? 124 : 92);
		box(cr, badge, 24, 20, 20, 10, seat_rgb(o->menu_seat));
		label(cr, index < 0 ? "D" : number, badge, 34, 20, 0x09131f, true);
	}
	// Scroll long queries to keep the insertion point visible.
	g_autoptr(PangoLayout) input = pango_cairo_create_layout(cr);
	g_autoptr(PangoFontDescription) font = pango_font_description_from_string("Sans Medium 14px");
	pango_layout_set_font_description(input, font);
	pango_layout_set_text(input, *o->query ? o->query : "Search applications", -1);
	int tw, th;
	pango_layout_get_pixel_size(input, &tw, &th);
	cairo_save(cr);
	cairo_rectangle(cr, 53, 16, width-185, 36);
	cairo_clip(cr);
	color(cr, *o->query ? 0xf2f6ff : 0xb5c4db);
	int tx = *o->query ? MIN(55, width-136-tw) : 58;
	cairo_move_to(cr, tx, 34-th/2);
	pango_cairo_show_layout(cr, input);
	color(cr, 0x98c2ff);
	cairo_rectangle(cr, *o->query ? tx+tw+1 : 54, 25, 1, 18);
	cairo_fill(cr);
	cairo_restore(cr);
	if (*o->query)
		button(s, cr, width-98, 18, 34, "×", CLEAR_SEARCH, NULL, 0, 0x314562);
	button(s, cr, width-48, 18, 34, "×", CANCEL, NULL, 0, 0x26344c);

	int counts[CATEGORY_COUNT] = {0}, visible = 1;
	for (int i = 0; i < apps->len; i++) {
		struct App *app = apps->pdata[i];
		if (!counts[app->category]++)
			visible++;
	}
	int step = MAX(1, MIN(40, (height-128) / visible));
	int y = 68;
	box(cr, 10, 64, side, height-122, 12, 0x101726);
	for (int i = 0; i < CATEGORY_COUNT; i++) {
		if (i && !counts[i])
			continue;
		struct Rect r = {14, y, side-8, step};
		bool hot = target(s, r, CATEGORY, i);
		if (o->category == i || hot)
			box(cr, r.x, y+1, r.width, step-2, MIN(9, step/2), o->category == i ? 0x284977 : 0x23324b);
		if (step >= 24)
			app_icon(cr, 23, y+step/2-11, sections[i].icon, NULL, 22);
		if (side > 48 || step < 24)
			label(cr, sections[i].name, step >= 24 ? 55 : 18, y+step/2,
			      side-(step >= 24 ? 51 : 16), 0xe2ebfa, false);
		y += step;
	}

	int left = side+18;
	char heading[80], page[32];
	snprintf(heading, sizeof heading, "%s  ·  %d", *o->query ? "Results" : sections[o->category].name, total);
	label(cr, heading, left+8, 82, content-130, 0xa9caff, false);
	if (pages > 1) {
		snprintf(page, sizeof page, "%d / %d", o->app_page+1, pages);
		button(s, cr, width-135, 66, 32, "‹", PAGE, NULL, -1, 0x273650);
		label(cr, page, width-103, 82, 57, 0xc3d1e8, true);
		button(s, cr, width-46, 66, 32, "›", PAGE, NULL, 1, 0x273650);
	}
	for (int i = 0; i < o->page_size && first+i < total; i++) {
		int index = g_array_index(results, int, first+i);
		struct App *app = apps->pdata[index];
		struct Rect r = {left + i%o->columns*cell, 100 + i/o->columns*46, cell, 46};
		bool hot = target(s, r, LAUNCH, index);
		if (hot || first+i == o->selection)
			box(cr, r.x+1, r.y+1, cell-2, 44, 10, hot ? 0x34527c : 0x263957);
		app_icon(cr, r.x+9, r.y+7, g_app_info_get_id(app->info), app->info, 32);
		label(cr, g_app_info_get_display_name(app->info), r.x+52, r.y+23, cell-60, 0xf0f4fc, false);
	}
	if (!total) {
		label(cr, "No matching applications", left, height/2-15, content, 0xe0eafa, true);
		button(s, cr, left+content/2-66, height/2+4, 132, "Show all apps", CLEAR_SEARCH, NULL, 0, 0x284977);
	}

	int bottom = height-43;
	int limit = width-270;
	if (width >= 520 && static_spaces > 1)
		label(cr, "Desktops", 20, bottom+16, 75, 0xaebed8, false);
	int start = width >= 520 ? 96 : 10;
	int slot = MIN(36, (limit-start)/static_spaces);
	int i = 0;
	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link) {
		if (static_spaces == 1 || ++i > static_spaces || slot < 15)
			break;
		char n[16];
		snprintf(n, sizeof n, "%d", i);
		button(s, cr, start+(i-1)*slot, bottom, slot, n, WORKSPACE, NULL, i,
		       space == o->active ? 0x3169bb : 0x232f46);
	}
	button(s, cr, width-264, bottom, 74, "Power", POWER, NULL, 0, 0x283850);
	button(s, cr, width-188, bottom, 66, "Lock", LOCK, NULL, 0, 0x283850);
	button(s, cr, width-120, bottom, 108, "Log out", POWER_PICK, NULL, P_LOGOUT, 0x493040);
	commit(s, cr);
}

void window_menu(struct Window *w, struct Seat *seat, int x, int y) {
	struct Output *o = active_on_output(w->space);
	if (!o || wm.locked)
		return;
	struct Output *other;
	wl_list_for_each(other, &wm.outputs, link)
		if (other != o && seat && other->menu_seat == seat)
			other->menu_open = false;
	o->menu_seat = seat;
	o->menu_window = w;
	o->power_menu = false;
	o->menu_open = true;
	o->menu_panel = -1;
	o->menu_x = pixels(o, x-o->windowed.x);
	o->menu_y = pixels(o, y-o->windowed.y);
	o->selection = -1;
	o->app_page = 0;
}

static bool menu_item(struct Surface *s, struct Rect r, enum Action action, int value) {
	struct Output *o = s->output;
	bool selected = o->selection == s->count;
	bool hot = target(s, r, action, value);
	s->buttons[s->count-1].window = o->menu_window;
	return selected || (o->selection < 0 && hot);
}

static void menu_row(struct Surface *s, cairo_t *cr, int y, enum Action action, const char *name) {
	struct Rect r = {7, y, s->width-14, 34};
	bool hot = menu_item(s, r, action, 0);
	if (hot)
		box(cr, r.x, r.y, r.width, r.height, 7, action == CLOSE ? 0x673245 : 0x284570);
	label(cr, name, 46, y+17, s->width-58, action == CLOSE ? 0xffa4ac : 0xeef4ff, false);
	cairo_save(cr);
	cairo_translate(cr, 26, y+17);
	color(cr, action == CLOSE ? 0xffa4ac : 0x9dcaff);
	cairo_set_line_width(cr, 1.6);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	if (action == CLOSE) {
		cairo_move_to(cr, -5, -5);
		cairo_line_to(cr, 5, 5);
		cairo_move_to(cr, 5, -5);
		cairo_line_to(cr, -5, 5);
	} else if (action == MINIMIZE) {
		cairo_move_to(cr, -6, 4);
		cairo_line_to(cr, 6, 4);
	} else if (action == FULL) {
		for (int i = 0; i < 4; i++) {
			cairo_move_to(cr, -6, -2);
			cairo_line_to(cr, -6, -6);
			cairo_line_to(cr, -2, -6);
			cairo_rotate(cr, G_PI_2);
		}
	} else {
		rounded(cr, -7, -6, 14, 12, 2);
		if (action == TILE) {
			cairo_move_to(cr, 0, -6);
			cairo_line_to(cr, 0, 6);
		}
	}
	cairo_stroke(cr);
	cairo_restore(cr);
}

static void menu_positions(struct Surface *s, cairo_t *cr, int y) {
	static const enum Snap snaps[] = {LEFT_HALF, RIGHT_HALF, BOTTOM_HALF, TOP_LEFT, TOP_RIGHT,
	                                  BOTTOM_LEFT, BOTTOM_RIGHT};
	static const char *names[] = {"Left half", "Right half", "Bottom half", "Top left", "Top right",
	                              "Bottom left", "Bottom right"};
	const char *hint = "Snap to edge or corner";
	int step = (s->width-20)/G_N_ELEMENTS(snaps);
	for (int i = 0; i < G_N_ELEMENTS(snaps); i++) {
		struct Rect r = {10+i*step, y+24, step, 32};
		bool hot = menu_item(s, r, SNAP, snaps[i]);
		if (hot)
			hint = names[i];
		bool active = s->output->menu_window->snap == snaps[i];
		box(cr, r.x+1, r.y, step-3, 32, 6, hot ? 0x345884 : active ? 0x28558d : 0x222e43);
		int x = r.x+step/2-10;
		rounded(cr, x, r.y+9, 18, 14, 2);
		color(cr, 0x98b5d8);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		struct Rect tile = snap_bounds((struct Rect){x+2, r.y+11, 14, 10}, snaps[i]);
		box(cr, tile.x, tile.y, tile.width, tile.height, 1, hot ? 0xffffff : 0x90bffc);
	}
	label(cr, hint, 13, y+10, s->width-26, 0xb6c7df, false);
}

static void menu_workspaces(struct Surface *s, cairo_t *cr, int y) {
	struct Output *o = s->output;
	int pages = (static_spaces+8)/9;
	o->app_page = CLAMP(o->app_page, 0, pages-1);
	int first = o->app_page*9+1;
	int step = (s->width-20)/MIN(9, static_spaces);
	label(cr, "Move to workspace", 13, y+10, s->width-78, 0xb6c7df, false);
	if (pages > 1) {
		for (int i = 0; i < 2; i++) {
			struct Rect r = {s->width-68+i*29, y-2, 28, 24};
			bool hot = menu_item(s, r, SPACE_PAGE, (o->app_page+pages+(i ? 1 : -1))%pages);
			box(cr, r.x, r.y, 26, 23, 6, hot ? 0x345884 : 0x222e43);
			label(cr, i ? "›" : "‹", r.x, y+9, 26, 0xeef4ff, true);
		}
	}
	int n = 0;
	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link) {
		if (++n < first || n >= first+9)
			continue;
		struct Rect r = {10+(n-first)*step, y+25, step, 29};
		bool active = space == o->active;
		bool hot = !active && menu_item(s, r, SEND, n);
		char number[16];
		snprintf(number, sizeof number, "%d", n);
		box(cr, r.x+1, r.y, step-3, r.height, 6, hot ? 0x345884 : active ? 0x3169bb : 0x222e43);
		label(cr, number, r.x, r.y+14, step-1, active ? 0xffffff : 0xcadbf4, true);
	}
}

static void render_menu(struct Output *o) {
	struct Surface *s = surface(&o->menu, NULL, o);
	if (!s->width)
		s->fade_start = -1;
	struct Rect b = o->windowed;
	b.width = pixels(o, b.width);
	b.height = pixels(o, b.height);
	struct Window *w = o->menu_window;
	if (o->power_menu) {
		render_power(o, s, b);
		return;
	}
	if (!w) {
		render_launcher(o, s, b);
		return;
	}
	int width = 286;
	bool pair = w->group || pair_target(w, false);
	bool stack = w->stack_id || tab_target(w, NULL);
	bool fixed = fixed_size(w);
	int height = 50 + (fixed ? 2 : 3)*34 + (pair ? 34 : 0) + (w->group ? 34 : 0) + (stack ? 34 : 0) +
	             (fixed || canvas_grid ? 0 : scroll_mode ? 34 : 34+66) + (static_spaces > 1 ? 64 : 0) + 52;
	double scale = MIN(1., MIN((double)b.width/width, (double)b.height/height))/(o->ui_scale ?: 1.);
	int dw = MAX(1, round(width*scale)), dh = MAX(1, round(height*scale));
	destination(s, dw, dh);
	int x = logical(o, o->menu_x), y = logical(o, o->menu_y);
	if (x+dw > o->windowed.width)
		x -= dw;
	if (y+dh > o->windowed.height)
		y -= dh;
	river_node_v1_set_position(s->node, b.x+CLAMP(x, 0, MAX(0, o->windowed.width-dw)),
	                           b.y+CLAMP(y, 0, MAX(0, o->windowed.height-dh)));
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, width, height, 0);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	box(cr, 0, 0, width, height, 13, 0x43536e);
	box(cr, 1, 1, width-2, height-2, 12, 0x161c2a);
	app_icon(cr, 14, 12, w->app_id, NULL, 22);
	label(cr, title(w), 46, 23, width-92, 0xb6c7df, false);
	struct Rect cancel = {width-39, 8, 30, 30};
	if (menu_item(s, cancel, CANCEL, 0))
		box(cr, cancel.x, cancel.y, 30, 30, 7, 0x284570);
	label(cr, "×", cancel.x, 23, 30, 0xb6c7df, true);
	box(cr, 12, 45, width-24, 1, 0, 0x35435e);
	y = 50;
	menu_row(s, cr, y, w->minimized ? UNMINIMIZE : MINIMIZE, w->minimized ? "Show window" : "Minimize");
	if (!fixed) {
		y += 34;
		menu_row(s, cr, y, ZOOM, is_maximized(w) ? "Restore window" : "Maximize");
	}
	menu_row(s, cr, y+34, FULL, "Full screen");
	y += 68;
	if (stack) {
		menu_row(s, cr, y, STACK_TAB, w->stack_id ? "Detach tab" : "Stack with nearest window");
		y += 34;
	}
	if (w->group) {
		menu_row(s, cr, y, PAUSE_PAIR, w->pair_paused ? "Restore group layout" : "Pause group");
		y += 34;
	}
	if (pair) {
		menu_row(s, cr, y, PAIR, w->group ? "Leave group" : "Group with neighbor");
		y += 34;
	}
	if (!fixed && scroll_mode) {
		menu_row(s, cr, y, TILE, "Join or leave split column");
		y += 34;
	} else if (!fixed && !canvas_grid) {
		bool floating = mosaic ? w->detached : w->floating && w->snap == FREE;
		menu_row(s, cr, y, TILE, floating ? (mosaic ? "Rejoin Mosaic" : "Tile window") : "Float window");
		menu_positions(s, cr, y+38);
		y += 100;
	}
	if (static_spaces > 1) {
		menu_workspaces(s, cr, y+2);
		y += 64;
	}
	box(cr, 12, y+3, width-24, 1, 0, 0x35435e);
	menu_row(s, cr, y+10, CLOSE, "Close window");
	commit(s, cr);
}

static int task_count(struct Output *o) {
	int n = 0;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link)
		if (w->space == o->active)
			n++;
	return n;
}

static void render_tasks(struct Output *o, struct Panel *bar, cairo_t *cr, int left, int y,
                         int space, int n) {
	struct Surface *s = bar->surface;
	struct Window *w;
	int cell = bar->compact ? 64 : 136;
	// Prefer narrower labels over splitting a stack across pages.
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space == o->active && w->stack_id) {
			cell = bar->compact ? 48 : 94;
			break;
		}
	}
	int slots = CLAMP(space / cell, 1, 100);
	if (n > slots && space >= 100) {
		button(s, cr, left, y, 32, "‹", PREV, NULL, 0, 0x20293c);
		button(s, cr, left+space-32, y, 32, "›", NEXT, NULL, 0, 0x20293c);
		left += 32;
		space -= 64;
		slots = CLAMP(space / cell, 1, 100);
	}
	int width = MIN(bar->compact ? 64 : 216, space / MAX(1, MIN(slots, n)));
	bar->page = CLAMP(bar->page, 0, MAX(0, n-1) / slots);
	int i = -slots * bar->page;
	struct Window *previous = NULL;
	wl_list_for_each_reverse(w, &wm.windows, link) {
		if (w->space != o->active)
			continue;
		if (i >= 0 && i < slots && width > 20) {
			w->task_button = (struct Rect){o->windowed.x+logical(o, left+i*width), bar->y,
			                               logical(o, width), bar->height};
			int x = left + i*width;
			bool linked = w->stack_id && same_stack(previous, w);
			if (linked)
				box(cr, x-8, y+1, 16, 30, 0, w->minimized ? 0x141b2a : 0x293c55);
			button(s, cr, x, y, width, title(w), TASK, w, 0,
			       w->minimized ? 0x141b2a : w == o->active->focused ? 0x284570 :
			       w->stack_id ? 0x293c55 : 0x20293c);
			if (w->stack_id) {
				// Join the strip across cell boundaries, keeping each task clickable.
				int start = x + (linked ? -8 : 8);
				box(cr, start, y+29, x+width-8-start, 2, 0, tab_accent());
				if (!w->tab_hidden)
					box(cr, x+8, y+26, width-16, 5, 2, tab_accent());
			}
			previous = w;
		}
		i++;
	}
}

static const char *field(json_object *obj, const char *key) {
	return json_object_get_string(json_object_object_get(obj, key));
}

struct Widget {
	enum Action action;
	int width, side;
	const char *text;
	json_object *item;
};

static void render_panel(struct Output *o, int index) {
	struct Panel *bar = &o->panels[index];
	int width = pixels(o, o->windowed.width);
	if (width < 1 || !bar->height) {
		drop(&bar->surface);
		return;
	}
	struct Surface *s = surface(&bar->surface, NULL, o);
	s->panel = true;
	s->index = index;
	json_object_put(s->status);
	s->status = json_object_get(panel_status());
	river_node_v1_set_position(s->node, o->windowed.x, bar->y);
	river_node_v1_place_top(s->node);
	destination(s, o->windowed.width, bar->height);
	cairo_t *cr = begin(s, width, bar->draw_height, 0x0f1522);
	int y = (bar->draw_height - 32) / 2;
	const char *sides[] = {"left", "center", "right"};
	struct Widget widgets[128];
	int count = 0, fixed = 0, task_side = -1;
	int sizes[3] = {0};
	for (int side = 0; side < 3; side++) {
		json_object *keys = json_object_object_get(bar->config, sides[side]);
		if (!json_object_is_type(keys, json_type_array))
			continue;
		for (size_t j = 0; j < json_object_array_length(keys) && count < 128; j++) {
			const char *key = json_object_get_string(json_object_array_get_idx(keys, j));
			if (!key)
				continue;
			if (!strcmp(key, "tasks")) {
				if (task_side < 0) {
					task_side = side;
					widgets[count++] = (struct Widget){TASK, 0, side};
				}
			} else if (!strcmp(key, "apps")) {
				bool show = panel_flag(bar->config, "apps_label", true);
				widgets[count++] = (struct Widget){APPS, show ? 84 : 38, side, show ? "▦  Apps" : "▦"};
			} else if (!strcmp(key, "workspace")) {
				if (static_spaces > 1)
					widgets[count++] = (struct Widget){SWITCH_SPACE, 38, side};
			} else if (!strcmp(key, "desktop")) {
				widgets[count++] = (struct Widget){DESKTOP, 38, side, ""};
			} else if (!strcmp(key, "custom/settings")) {
				widgets[count++] = (struct Widget){SETTINGS, 38, side, ""};
			} else if (!strcmp(key, "custom/power")) {
				widgets[count++] = (struct Widget){POWER, 38, side, ""};
			} else if (!strcmp(key, "custom/lock")) {
				widgets[count++] = (struct Widget){LOCK, 38, side, ""};
			} else {
				if (!strcmp(key, "clock") && json_object_get_boolean(
				    json_object_object_get(bar->config, "clock12")))
					key = "clock12";
				json_object *items = json_object_object_get(s->status, key);
				if (!json_object_is_type(items, json_type_array))
					continue;
				for (size_t k = 0; k < json_object_array_length(items) && count < 128; k++) {
					json_object *item = json_object_array_get_idx(items, k);
					int size = json_object_get_int(json_object_object_get(item, "width"));
					const char *text = field(item, "text");
					bool clock = !strcmp(key, "clock") || !strcmp(key, "clock12");
					if (field(item, "short") &&
					    ((clock && !panel_flag(bar->config, "clock_date", true)) ||
					     (!strcmp(key, "battery") && !panel_flag(bar->config, "battery_percent", true)))) {
						text = field(item, "short");
						size = clock ? size - 54 : 36;
					} else if (!strcmp(key, "pulseaudio") && field(item, "detailed") &&
					           panel_flag(bar->config, "volume_percent", false)) {
						text = field(item, "detailed");
						size = 72;
					}
					widgets[count++] = (struct Widget){STATUS, CLAMP(size, 36, 200), side, text, item};
				}
			}
		}
	}
	// Keep the centre group centred while space permits. Running windows
	// fill the remaining room in their own section.
	for (int i = 0; i < count; i++)
		fixed += widgets[i].width;
	int room = MAX(0, width-12);
	int budget = MAX(0, room - (task_side < 0 ? 0 : MIN(120, room/4)));
	for (int i = 0; i < count; i++) {
		struct Widget *w = &widgets[i];
		if (fixed > budget)
			w->width = w->width * budget / fixed;
		sizes[w->side] += w->width;
	}
	int extra = room - sizes[0] - sizes[1] - sizes[2];
	int n = task_side >= 0 ? task_count(o) : 0;
	int tasks = MIN(extra, n * (bar->compact ? 64 : 216));
	if (task_side >= 0) {
		if (sizes[1] && task_side != 1)
			tasks = CLAMP((room-sizes[1])/2 - sizes[task_side], MIN(120, tasks), tasks);
		sizes[task_side] += tasks;
	}
	int x[] = {6, 6 + CLAMP((room-sizes[1])/2, sizes[0], room-sizes[2]-sizes[1]),
	           width-6-sizes[2]};
	for (int i = 0; i < count; i++) {
		struct Widget w = widgets[i];
		int pos = x[w.side];
		if (w.action == TASK) {
			render_tasks(o, bar, cr, pos, y, tasks, n);
			x[w.side] += tasks;
			continue;
		}
		x[w.side] += w.width;
		if (w.width < 12 || s->count >= G_N_ELEMENTS(s->buttons))
			continue;
		char number[24];
		if (w.action == SWITCH_SPACE) {
			int desktop = 0;
			struct Space *space;
			wl_list_for_each(space, &wm.spaces, link) {
				desktop++;
				if (o->active == space)
					break;
			}
			snprintf(number, sizeof number, "%d", desktop);
			int pulse = MIN(48, (ABS(o->swipe_x)+ABS(o->swipe_y))*48/MAX(1,o->windowed.width));
			unsigned tint = 0x284570 + (pulse/2 << 16) + (pulse << 8) + pulse*2;
			button(s, cr, pos, y, w.width, number, SWITCH_SPACE, NULL, 1, tint);
			continue;
		}
		const char *level = field(w.item, "battery_level");
		int warning = !g_strcmp0(level, "critical") ? 2 : !g_strcmp0(level, "low");
		button(s, cr, pos, y, w.width, w.text, w.action, NULL, warning,
		       w.action == APPS ? 0x3169bb : 0x20293c);
		s->items[s->count-1] = w.item;
		const char *icon = field(w.item, "icon");
		if (icon) {
			int size = MIN(22, w.width-4);
			app_icon(cr, pos+(w.width-size)/2, y+(32-size)/2, icon, NULL, size);
		}
	}
	commit(s, cr);
}

static bool has_visible_windows(struct Output *o);

static void render_tip(struct Output *o) {
	for (int i = 0; i < o->panel_count && !o->menu_open; i++) {
		struct Surface *s = o->panels[i].surface;
		for (int j = 0; s && j < s->count; j++) {
			struct Button b = s->buttons[j];
			if (!hovered(s, b.rect))
				continue;
			const char *text = NULL;
			if (b.action == STATUS)
				text = field(s->items[j], "tip");
			else if (b.action == POWER)
				text = "Power menu · Right-click for power settings";
			else if (b.action == DESKTOP)
				text = has_visible_windows(o) ? "Show desktop" : "Hide desktop";
			else if (b.action == SWITCH_SPACE)
				text = "Left-click for next workspace · Right-click for previous";
			if (!text || !*text)
				continue;
			struct Surface *tip = surface(&o->tip, NULL, NULL);
			PangoContext *context = pango_font_map_create_context(pango_cairo_font_map_get_default());
			g_autoptr(PangoLayout) layout = pango_layout_new(context);
			g_object_unref(context);
			g_autoptr(PangoFontDescription) font = pango_font_description_from_string(
			    strchr(text, '\n') ? "Monospace 14px" : "Sans 13px");
			pango_layout_set_font_description(layout, font);
			pango_layout_set_text(layout, text, -1);
			pango_layout_set_width(layout, MAX(1, MIN(320, s->width-24))*PANGO_SCALE);
			pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
			pango_layout_set_height(layout, -10);
			pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
			int width, height;
			pango_layout_get_pixel_size(layout, &width, &height);
			width = MIN(s->width, width+24);
			height += 16;
			struct Rect r = o->windowed;
			destination(tip, logical(o, width), logical(o, height));
			river_node_v1_set_position(tip->node,
			    r.x + logical(o, CLAMP(b.rect.x+(b.rect.width-width)/2, 0, s->width-width)),
			    o->panels[i].top ? r.y+4 : r.y+r.height-logical(o, height)-4);
			river_node_v1_place_top(tip->node);
			cairo_t *cr = begin(tip, width, height, 0x20293c);
			cairo_move_to(cr, 12, 8);
			color(cr, 0xf2f6ff);
			pango_cairo_show_layout(cr, layout);
			commit(tip, cr);
			return;
		}
	}
	drop(&o->tip);
}

// Keep focus order separate from the window list used by the tiling layout.
void record_focus(struct Seat *seat, struct Window *w) {
	seat->switch_target = NULL;
	if (!seat->recent || seat->recent->data != w) {
		seat->recent = g_list_remove(seat->recent, w);
		seat->recent = g_list_prepend(seat->recent, w);
	}
}

static GPtrArray *switch_candidates(struct Seat *seat) {
	GPtrArray *list = g_ptr_array_new();
	for (GList *item = seat->recent; item; item = item->next) {
		struct Window *w = item->data;
		if (w->space == seat->focused)
			g_ptr_array_add(list, w);
	}
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link)
		if (w->space == seat->focused && !g_ptr_array_find(list, w, NULL))
			g_ptr_array_add(list, w);
	return list;
}

void binding_switch(struct Seat *seat, union Arg arg) {
	if (wm.locked || seat->op_window || !seat->focused)
		return;
	g_autoptr(GPtrArray) list = switch_candidates(seat);
	int count = list->len;
	if (!count)
		return;
	struct Window *from = seat->switch_target ? seat->switch_target : seat_window(seat);
	guint index;
	int current = g_ptr_array_find(list, from, &index) ? (int)index : (arg.i > 0 ? -1 : 0);
	seat->switch_target = list->pdata[(current + arg.i + count) % count];
	struct Output *o = active_on_output(seat->focused);
	if (o)
		o->menu_open = false;
}

void finish_switch(struct Seat *seat, bool select) {
	struct Window *w = seat->switch_target;
	seat->switch_target = NULL;
	if (select && !wm.locked && w && w->space == seat->focused)
		seat_focus_window(seat, w);
}

static void render_switcher(struct Seat *seat) {
	struct Output *o = seat->focused ? active_on_output(seat->focused) : NULL;
	if (!seat->switch_target || !o || wm.locked || seat->switch_target->space != seat->focused) {
		seat->switch_target = NULL;
		drop(&seat->switcher);
		return;
	}
	g_autoptr(GPtrArray) list = switch_candidates(seat);
	guint index;
	if (!g_ptr_array_find(list, seat->switch_target, &index))
		return;
	struct Rect b = o->windowed;
	int count = list->len;
	int slots = MIN(count, CLAMP((b.width-48)/140, 1, 6));
	int first = CLAMP((int)index - slots/2, 0, count-slots);
	int cell = CLAMP((b.width-48)/slots, 64, 156);
	int width = cell*slots + 24, height = 152;
	struct Surface *s = surface(&seat->switcher, NULL, NULL);
	river_node_v1_set_position(s->node, b.x+(b.width-width)/2, b.y+(b.height-height)/2);
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, width, height, 0x161c2a);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	box(cr, 0, 0, width, height, 18, 0x42506a);
	box(cr, 1, 1, width-2, height-2, 17, 0x161c2a);
	char heading[64];
	snprintf(heading, sizeof heading, "Windows   ·   %u / %d", index+1, count);
	label(cr, heading, 0, 21, width, 0xb6c3db, true);
	for (int i = first; i < first+slots; i++) {
		struct Window *w = list->pdata[i];
		int x = 14+(i-first)*cell;
		bool selected = w == seat->switch_target;
		box(cr, x, 40, cell-4, 98, 12, selected ? seat_rgb(seat) : 0x20293c);
		if (selected)
			box(cr, x+2, 42, cell-8, 94, 10, 0x284570);
		app_icon(cr, x+(cell-52)/2, 52, w->app_id, NULL, 48);
		label(cr, title(w), x+8, 119, cell-20, w->minimized ? 0xb6c3db : 0xeef4ff, true);
	}
	commit(s, cr);
}

// The overview and canvas use separate per-seat shell surfaces. Hit rectangles
// follow the rendered frame, even when windows close between pointer events.
struct Card {
	struct Window *window;
	int app_index;
	struct Rect rect;
	int workspace;
};

static void close_view(struct Seat *seat) {
	if (seat->view.mode == VIEW_CANVAS && seat->view.drag) {
		if (seat->view.moved)
			canvas_drop(seat->view.drag);
		history_end(seat);
	}
	seat->view.transition = 0;
	seat->view.mode = VIEW_NONE;
	seat->view.drag = NULL;
	seat->view.drag_space = 0;
	seat->view.pressed = false;
}

// Release keyboard focus immediately. Only the outgoing visual stays alive.
static void dismiss_view(struct Seat *seat) {
	bool animate = seat->view.mode == VIEW_OVERVIEW && seat->view.surface;
	close_view(seat);
	if (animate)
		seat->view.transition = -1;
}

static void visit_map(struct Seat *seat) {
	struct Navigation *v = &seat->view;
	struct Rect b = seat->focused->output->windowed;
	canvas_pan(seat->focused, v->x - b.x - b.width/2, v->y - b.y - b.height/2);
	close_view(seat);
}

void binding_view(struct Seat *seat, union Arg arg) {
	struct Output *o = seat->focused ? active_on_output(seat->focused) : NULL;
	if (!o || wm.locked || seat->op_window || (arg.i == VIEW_CANVAS && (!canvas_grid || !camera_allowed(seat,o))))
		return;
	struct Navigation *v = &seat->view;
	if (v->mode == arg.i) {
		if (v->mode == VIEW_CANVAS)
			visit_map(seat);
		else
			dismiss_view(seat);
		return;
	}
	struct Seat *other;
	wl_list_for_each(other, &wm.seats, link)
		if (other != seat && other->focused == seat->focused &&
		    !(arg.i == VIEW_PALETTE && other->view.mode == VIEW_PALETTE))
			close_view(other);
	finish_switch(seat, false);
	o->menu_open = false;
	if (v->surface)
		g_clear_pointer(&v->surface->palette,palette_free);
	*v = (struct Navigation){.mode = arg.i, .surface = v->surface, .columns = 1, .page_size = 1};
	if (v->mode == VIEW_CANVAS)
		canvas_fit(seat);
	else
		v->transition = -1;
}

static GArray *overview_items(struct Navigation *v) {
	const char *query = v->query;
	GArray *items = g_array_new(false, false, sizeof(struct Card));
	g_autofree char *filter = g_utf8_casefold(query, -1);
	g_strstrip(filter);
	struct Space *space;
	int number = 0;
	wl_list_for_each(space, &wm.spaces, link) {
		number++;
		struct Window *w;
		wl_list_for_each(w, &wm.windows, link) {
			if (w->space != space)
				continue;
			if (*filter) {
				g_autofree char *name = g_utf8_casefold(title(w), -1);
				g_autofree char *id = g_utf8_casefold(w->app_id ? w->app_id : "", -1);
				if (!strstr(name, filter) && !strstr(id, filter))
					continue;
			}
			struct Card item = {.window = w, .workspace = number};
			g_array_append_val(items, item);
		}
	}
	if (*filter) {
		// Keep click targets stable if another seat reloads the launcher.
		if (!v->surface->catalog) {
			load_apps();
			v->surface->catalog = g_ptr_array_ref(apps);
		}
		g_autoptr(GArray) results = app_matches(v->surface->catalog, ALL_APPS, query);
		for (int i = 0; i < results->len; i++) {
			struct Card item = {.app_index = g_array_index(results, int, i)};
			g_array_append_val(items, item);
		}
	}
	return items;
}

static bool draw_preview(cairo_t *cr, struct Window *w, int x, int y, int width, int height) {
	cairo_surface_t *thumbnail = preview_get(w->identifier, shm);
	if (!thumbnail || height <= 0 || width <= 0)
		return false;
	int tw = cairo_image_surface_get_width(thumbnail);
	int th = cairo_image_surface_get_height(thumbnail);
	double scale = preview_scale(tw, th, width, height);
	cairo_save(cr);
	cairo_translate(cr, x+(width-tw*scale)/2, y+(height-th*scale)/2);
	rounded(cr, 0, 0, tw*scale, th*scale, 6);
	cairo_clip(cr);
	cairo_scale(cr, scale, scale);
	cairo_set_source_surface(cr, thumbnail, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
	return true;
}

// Keep the full set of cards searchable while giving each workspace drop
// target a spatial view, including columns beyond the current Scroll viewport.
static void workspace_map(struct Seat *seat, cairo_t *cr, struct Space *space,
                          struct Rect area, struct Window *selected) {
	struct Output *o = space->output ? space->output : seat->view.surface->output;
	struct Rect bounds = o->windowed;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != space || w->minimized || w->tab_hidden)
			continue;
		struct Rect r = w->layout;
		if (r.width <= 0 || r.height <= 0)
			continue;
		int right = MAX(bounds.x+bounds.width, r.x+r.width);
		int bottom = MAX(bounds.y+bounds.height, r.y+r.height);
		bounds.x = MIN(bounds.x, r.x);
		bounds.y = MIN(bounds.y, r.y);
		bounds.width = right-bounds.x;
		bounds.height = bottom-bounds.y;
	}
	double scale = MIN((double)area.width/MAX(1, bounds.width), (double)area.height/MAX(1, bounds.height));
	int ox = area.x+(area.width-bounds.width*scale)/2;
	int oy = area.y+(area.height-bounds.height*scale)/2;
	box(cr, ox, oy, bounds.width*scale, bounds.height*scale, 4, 0x101a2b);
	for (int pass = 0; pass < 2; pass++) {
		wl_list_for_each_reverse(w, &wm.windows, link) {
			bool active = w == space->focused;
			if (w->space != space || w->minimized || w->tab_hidden || active != pass)
				continue;
			struct Rect r = w->layout;
			int x = ox+(r.x-bounds.x)*scale, y = oy+(r.y-bounds.y)*scale;
			int width = r.width*scale, height = r.height*scale;
			if (width < 3 || height < 3)
				continue;
			box(cr, x, y, width, height, 3, w == selected ? seat_rgb(seat) : 0x617da4);
			if (width < 8 || height < 8)
				continue;
			box(cr, x+1, y+1, width-2, height-2, 2, 0x253550);
			if (!draw_preview(cr, w, x+1, y+1, width-2, height-2)) {
				int size = MIN(24, MIN(width, height)-2);
				app_icon(cr, x+(width-size)/2, y+(height-size)/2, w->app_id, NULL, size);
			}
		}
	}
}

static void draw_overview(struct Seat *seat, cairo_t *cr, struct Surface *s, double progress) {
	struct Navigation *v = &seat->view;
	g_autoptr(GArray) items = overview_items(v);
	int n = items->len;
	bool strip = !canvas_grid && static_spaces > 1 && s->height >= 320;
	int step = strip ? MIN(228, (s->width-32)/static_spaces) : 0;
	int map_height = step >= 64 && s->height >= 450 ? MIN(step/2, s->height/6) : 0;
	int area = s->height - (strip ? 178+map_height : 130);
	if (strip) {
		struct Window *selected = n ? g_array_index(items, struct Card, CLAMP(v->selection, 0, n-1)).window : NULL;
		int x = (s->width-step*static_spaces)/2;
		struct Space *space;
		int number = 0;
		wl_list_for_each(space, &wm.spaces, link) {
			if (++number > static_spaces || step < 16)
				break;
			struct Rect r = {x, s->height-91-map_height, step-4, 36+map_height};
			bool hot = target(s, r, WORKSPACE, number);
			bool current = space == seat->focused;
			box(cr, x, r.y, r.width, r.height, 9, hot ? 0x4675b7 : current ? 0x294978 : 0x222f46);
			char name[16];
			if (mosaic && number == static_spaces)
				g_strlcpy(name, "+", sizeof name);
			else
				snprintf(name, sizeof name, "%d", number);
			if (map_height)
				workspace_map(seat, cr, space, (struct Rect){x+6, r.y+6, r.width-12, map_height}, selected);
			label(cr, name, x, r.y+map_height+18, r.width, 0xf0f6ff, true);
			x += step;
		}
	}
	int cols = v->enlarged ? 1 : CLAMP(s->width/330, 1, 5);
	int rows = v->enlarged ? 1 : CLAMP(area/210, 1, 7);
	int used_rows = MIN(rows, MAX(1, (n+cols-1)/cols));
	cols = v->columns = CLAMP((n+used_rows-1)/used_rows, 1, cols);
	int page = v->page_size = cols*rows;
	v->selection = CLAMP(v->selection, 0, MAX(0, n-1));
	int first = v->selection/page*page;
	char heading[128];
	int windows = 0;
	while (windows < n && g_array_index(items, struct Card, windows).window)
		windows++;
	snprintf(heading, sizeof heading, "%s    ·    %d window%s", canvas_grid ? "Canvas" : "All workspaces",
	         windows, windows == 1 ? "" : "s");
	if (*v->query)
		g_snprintf(heading+strlen(heading), sizeof heading-strlen(heading), "    ·    %d app%s",
		           n-windows, n-windows == 1 ? "" : "s");
	label(cr, heading, 36, 36, s->width/2-36, 0xe7efff, false);
	box(cr, s->width/2, 16, s->width/2-36, 40, 12, 0x222f46);
	label(cr, *v->query ? v->query : "Find a window or launch an app", s->width/2+16, 36, s->width/2-64,
	      *v->query ? 0xf0f6ff : 0xb5c4db, false);
	int cw = v->enlarged ? s->width-60 : MIN(630, (s->width-60)/cols);
	int ch = v->enlarged ? area : MIN(410, area/used_rows);
	int offset = (s->width-60-cols*cw)/2;
	for (int i = first; i < MIN(n, first+page); i++) {
		struct Card card = g_array_index(items, struct Card, i);
		struct Window *w = card.window;
		int x = offset + 36 + (i-first)%cols*cw, y = 78 + (area-used_rows*ch)/2 + (i-first)/cols*ch;
		int width = cw-12, height = ch-12;
		card.rect = (struct Rect){x, y, width, height};
		if (w && w->space == s->output->active && !w->minimized && progress < 1) {
			card.rect = overview_rect(card.rect, w->layout, s->output->windowed, progress);
			x = card.rect.x;
			y = card.rect.y;
			width = card.rect.width;
			height = card.rect.height;
		}
		g_array_append_val(s->cards, card);
		bool selected = i == v->selection;
		box(cr, x, y, width, height, 15, selected ? seat_rgb(seat) : 0x354763);
		box(cr, x+2, y+2, width-4, height-4, 13, selected ? 0x243f65 : 0x1b273d);
		if (!w) {
			struct App *app = s->catalog->pdata[card.app_index];
			bool hot = target(s, card.rect, LAUNCH, card.app_index);
			int size = CLAMP(height/3, 24, 80);
			int mid = y+height/2;
			if (hot && !selected)
				box(cr, x+2, y+2, width-4, height-4, 13, 0x243650);
			app_icon(cr, x+(width-size)/2, mid-size/2-14, g_app_info_get_id(app->info), app->info, size);
			label(cr, g_app_info_get_display_name(app->info), x+12, mid+size/2+6, width-24, 0xf1f6ff, true);
			label(cr, "Launch app", x+12, mid+size/2+28, width-24, 0xb6cff6, true);
			continue;
		}
		char tag[64];
		if (canvas_grid)
			snprintf(tag, sizeof tag, "%s%s", w->space->output && w->space->output->connector ?
			         w->space->output->connector : "Canvas", w->minimized ? "   ·   Minimized" : "");
		else
			snprintf(tag, sizeof tag, "Workspace %d%s", card.workspace, w->minimized ? "   ·   Minimized" : "");
		app_icon(cr, x+14, y+10, w->app_id, NULL, 22);
		bool controls = width >= 180 && s->count+3 <= G_N_ELEMENTS(s->buttons);
		label(cr, tag, x+44, y+21, width-(controls ? 140 : 56), 0xb6cff6, false);
		if (controls) {
			int left = x+width-96, top = y+21-(FRAME+COMPACT_TITLE)/2;
			window_control(s, cr, w, left, top, 30, w->minimized ? UNMINIMIZE : MINIMIZE);
			window_control(s, cr, w, left+30, top, 30, ZOOM);
			window_control(s, cr, w, left+60, top, 30, CLOSE);
		}
		if (!draw_preview(cr, w, x+12, y+40, width-24, height-80)) {
			app_icon(cr, x+width/2-24, y+height/2-22, w->app_id, NULL, 48);
		}
		label(cr, title(w), x+12, y+height-22, width-24, 0xf1f6ff, true);
	}
	if (!n)
		label(cr, *v->query ? "No matching windows or apps" : "No open windows", 0, s->height/2, s->width, 0xcad9ed, true);
	if (strip && v->pressed && v->moved && (v->drag || v->drag_space)) {
		int x = CLAMP(seat->x-100, 4, MAX(4, s->width-204));
		int y = MAX(4, seat->y-48);
		box(cr, x, y, 200, 36, 10, 0x365782);
		snprintf(heading, sizeof heading, "Workspace %d", v->drag_space);
		label(cr, v->drag ? title(v->drag) : heading, x+10, y+18, 180, 0xffffff, true);
	}
	const char *hint = "Type to search";
	if (n && v->selection >= windows)
		hint = "Enter to launch   ·   Arrows to select";
	else if (n)
		hint = *v->query ? "Enter to focus   ·   Middle-click to zoom" : "Enter to focus   ·   Space to zoom";
	snprintf(heading, sizeof heading, "%s   ·   %sEsc to %s      %d / %d", hint,
	         strip && windows ? "Drag a window to a workspace   ·   " : "", v->enlarged ? "return" : "close",
	         first/page+1, MAX(1, (n+page-1)/page));
	label(cr, heading, 0, s->height-28, s->width, 0xb6c8e4, true);
}

static struct Rect projected(struct Navigation *v, struct Rect r) {
	struct Surface *s = v->surface;
	return (struct Rect){s->width/2 + (r.x-v->x)*v->scale, s->height/2 + (r.y-v->y)*v->scale,
	                     MAX(1, r.width*v->scale), MAX(1, r.height*v->scale)};
}

static void draw_canvas(struct Seat *seat, cairo_t *cr, struct Surface *s) {
	struct Navigation *v = &seat->view;
	int width = s->width, height = s->height;
	if (canvas_grid > 1) {
		double step = canvas_grid*v->scale;
		while (step < 23)
			step *= 2;
		double x0 = width/2 - v->x*v->scale, y0 = height/2 - v->y*v->scale;
		x0 -= (int)(x0/step)*step;
		y0 -= (int)(y0/step)*step;
		color(cr, 0x374963);
		for (double x = x0; x < width; x += step)
			for (double y = y0; y < height; y += step)
				cairo_rectangle(cr, (int)x, (int)y, 2, 2);
		cairo_fill(cr);
	}
	struct Rect b = projected(v, seat->focused->output->windowed);
	cairo_rectangle(cr, b.x, b.y, b.width, b.height);
	cairo_set_source_rgba(cr, 0.25, 0.54, 0.92, 0.12);
	cairo_fill_preserve(cr);
	color(cr, 0x6498df);
	cairo_set_line_width(cr, 2);
	cairo_stroke(cr);
	struct Window *w;
	int count = 0;
	// Draw the focused or dragged window above neighbouring cards.
	for (int pass = 0; pass < 2; pass++) {
		wl_list_for_each_reverse(w, &wm.windows, link) {
			bool active = w == (v->drag ? v->drag : seat_window(seat));
			if (w->space != seat->focused || !canvas_window(w) || active != pass)
				continue;
			count++;
			struct Rect r = projected(v, w->layout);
			int x = r.x, y = r.y, ww = MAX(16, r.width), h = MAX(16, r.height);
			if (x+ww < 0 || y+h < 0 || x >= width || y >= height)
				continue;
			struct Card card = {.window = w, .rect = {x, y, ww, h}};
			g_array_append_val(s->cards, card);
			box(cr, x, y, ww, h, 8, active ? seat_rgb(seat) : 0x557198);
			box(cr, x+2, y+2, ww-4, h-4, 6, w->minimized ? 0x192030 : active ? 0x244268 : 0x202e46);
			if (ww >= 48 && h >= 40 && !w->minimized) {
				int bar = ww >= 100 && h >= 78 ? 24 : 0;
				if (draw_preview(cr, w, x+3, y+3+bar, ww-6, h-6-bar)) {
					if (bar) {
						app_icon(cr, x+8, y+7, w->app_id, NULL, 16);
						label(cr, title(w), x+30, y+15, ww-38, 0xe9f2ff, false);
					}
					continue;
				}
			}
			if (ww > 64 && h > 76)
				app_icon(cr, x+ww/2-22, y+h/2-32, w->app_id, NULL, 44);
			if (ww > 48 && h > 24)
				label(cr, title(w), x+6, y+h/2+(h > 76 ? 26 : 0), ww-12, 0xe9f2ff, true);
		}
	}
	char header[160];
	const char *grid = canvas_grid == 1 ? "Free placement" : canvas_grid == 5 ? "5 px grid" : "10 px grid";
	snprintf(header, sizeof header, "Canvas    ·    %d floating    ·    %g%%    ·    %s",
	         count, (double)(int)(v->scale*10000)/100, grid);
	box(cr, 16, 12, 360, 38, 12, 0x263855);
	label(cr, header, 32, 31, 332, 0xe4efff, false);
	if (!count)
		label(cr, "Open a window to start using the canvas", 0, height/2, width, 0xd7e9ff, true);
	box(cr, width/2-350, height-52, 700, 38, 12, 0x263855);
	label(cr, "Scroll to zoom   ·   Drag to move or pan   ·   G to arrange   ·   0 to fit   ·   Enter to visit   ·   Esc to close",
	      0, height-33, width, 0xe4efff, true);
}

static void draw_palette(struct Seat *seat, cairo_t *cr, struct Surface *s) {
	struct Navigation *v = &seat->view;
	if (!s->palette) {
		s->palette = palette_new();
		g_clear_pointer(&s->catalog, g_ptr_array_unref);
		load_apps();
		s->catalog = g_ptr_array_ref(apps);
	}
	struct Palette *p = s->palette;
	palette_update(p, seat, s->catalog);
	int width = s->width, height = s->height;
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	box(cr, 0, 0, width, height, 18, 0x40516e);
	box(cr, 1, 1, width - 2, height - 2, 17, 0x151e2f);
	box(cr, 14, 14, width - 28, 48, 12, 0x243450);
	label(cr, "⌕", 26, 38, 28, 0x9ac4ff, true);
	label(cr, *v->query ? v->query : "Search windows, apps, files and actions", 58, 38, width - 162,
	      *v->query ? 0xf3f7ff : 0xb5c4db, false);
	box(cr, width - 106, 24, 80, 28, 9, seat_rgb(seat));
	label(cr, seat->name ?: "default", width - 106, 38, 80, 0x101a2b, true);
	int n = p->rows->len;
	v->page_size = MAX(1, (height - 122) / 48);
	v->selection = CLAMP(v->selection, 0, MAX(0, n - 1));
	int first = v->selection / v->page_size * v->page_size;
	if (p->confirm) {
		label(cr, p->confirm->name, 24, 98, width - 48, 0xffffff, false);
		g_auto(GStrv) lines = g_strsplit(p->confirm->detail, "\n", -1);
		for (int i = 0; lines[i] && 136 + i * 30 < height - 100; i++)
			label(cr, lines[i], 24, 136 + i * 30, width - 48, 0xbfd2ef, false);
		struct Rect r = {20, height - 96, width - 40, 40};
		bool hot = target(s, r, LAUNCH, 0);
		box(cr, r.x, r.y, r.width, r.height, 10, hot ? 0x417fde : 0x305da1);
		label(cr, "Confirm   ·   Enter", 20, height - 76, width - 40, 0xffffff, true);
		label(cr, "Esc to go back", 16, height - 26, width - 32, 0xc0cfe7, true);
		return;
	}
	for (int i = first; i < MIN(n, first + v->page_size); i++) {
		struct Result *result = p->rows->pdata[i];
		struct Rect r = {14, 72 + (i - first) * 48, width - 28, 46};
		bool hot = target(s, r, LAUNCH, i);
		if (i == v->selection || hot)
			box(cr, r.x, r.y, r.width, r.height, 10, i == v->selection ? 0x294978 : 0x222f46);
		const char *icons[] = {"preferences-system-windows",
		                       "application-x-executable",
		                       "preferences-system",
		                       "system-run",
		                       "text-x-generic",
		                       "accessories-calculator",
		                       "document-save",
		                       "folder",
		                       "edit-undo",
		                       "go-next",
		                       "view-restore"};
		struct App *app = result->kind == RESULT_APP ? s->catalog->pdata[result->id] : NULL;
		const char *icon = result->kind == RESULT_WINDOW || app ? result->value : icons[result->kind];
		app_icon(cr, 26, r.y + 10, icon, app ? app->info : NULL, 26);
		label(cr, result->name, 64, r.y + 23, width - 202, 0xeff4ff, false);
		label(cr, result_type(result->kind), width - 132, r.y + 23, 112, 0xa9c8f6, true);
	}
	if (!n)
		label(cr, "No results", 20, height / 2, width - 40, 0xb9cbe7, true);
	box(cr, 18, height - 42, width - 36, 1, 0, 0x31415a);
	const char *hint = "↑ ↓ to select     ·     Enter to open     ·     Try  = 2 * 3  or  save Work";
	if (p->message[0])
		hint = p->message;
	else if (n) {
		struct Result *current = p->rows->pdata[v->selection];
		if (current->kind == RESULT_FILE)
			hint = current->value;
		else if (current->kind == RESULT_NUMBER)
			hint = "Enter to use this result in another calculation";
		else if (current->detail)
			hint = "Enter to preview     ·     Esc to cancel";
	}
	label(cr, hint, 18, height - 22, width - 36, 0xb4c5df, true);
}

static void choose_result(struct Seat *seat) {
	struct Navigation *v = &seat->view;
	struct Surface *s = v->surface;
	if (!s || !s->palette || wm.locked)
		return;
	struct Palette *p = s->palette;
	palette_update(p, seat, s->catalog);
	if (v->selection < 0 || v->selection >= p->rows->len)
		return;
	struct Result *r = p->confirm ?: p->rows->pdata[v->selection];
	if (r->detail && !p->confirm) {
		p->confirm = r;
		return;
	}
	if (r->kind == RESULT_NUMBER) {
		g_strlcpy(v->query, r->name, sizeof v->query);
		v->selection = 0;
		return;
	}
	p->confirm = NULL;
	g_autofree char *key = g_strdup(r->key);
	close_view(seat);
	bool ok;
	if (r->kind == RESULT_SAVE)
		ok = activity_save(r->name);
	else if (r->kind == RESULT_LOAD)
		ok = activity_load(seat, p->activities->pdata[r->id], s->catalog);
	else
		ok = palette_run(seat, r, s->catalog);
	if (!ok) {
		v->mode = VIEW_PALETTE;
		g_strlcpy(p->message, "Unavailable or busy. Check the current window and display.",
		          sizeof p->message);
		return;
	}
	GList *old = g_list_find_custom(seat->favorites, key, (GCompareFunc)g_strcmp0);
	if (old) {
		g_free(old->data);
		seat->favorites = g_list_delete_link(seat->favorites, old);
	}
	seat->favorites = g_list_prepend(seat->favorites, g_steal_pointer(&key));
	old = g_list_nth(seat->favorites, 20);
	if (old) {
		g_free(old->data);
		seat->favorites = g_list_delete_link(seat->favorites, old);
	}
}

static void render_view(struct Seat *seat) {
	struct Navigation *v = &seat->view;
	struct Output *o = active_on_output(seat->focused);
	bool exiting = !v->mode && v->transition && v->surface && v->surface->output == o &&
	               !seat->switch_target && !seat_menu(seat);
	if (!effect("overview"))
		v->transition = 0;
	double remaining = v->mode || exiting ? animation_step(&v->transition) : 0;
	if ((!v->mode && (!exiting || !remaining)) || !o || wm.locked || (v->mode == VIEW_CANVAS && !canvas_grid)) {
		close_view(seat);
		drop(&v->surface);
		return;
	}
	struct Rect b = o->windowed;
	if (v->mode == VIEW_PALETTE) {
		struct Seat *peer;
		int count = 0, index = 0;
		wl_list_for_each(peer,&wm.seats,link)
			if (peer->view.mode == VIEW_PALETTE && peer->focused == seat->focused) {
				if (peer == seat)
					index = count;
				count++;
			}
		int slot = b.width/MAX(1,count);
		int width = MIN(680,slot-16), height = MIN(506,b.height-20);
		b.x += slot*index+(slot-width)/2;
		b.y += (b.height-height)/3;
		b.width = width;
		b.height = height;
	}
	if (b.width < 160 || b.height < 210) {
		close_view(seat);
		drop(&v->surface);
		return;
	}
	struct Surface *s = surface(&v->surface, NULL, o);
	s->output = o;
	if (!s->cards)
		s->cards = g_array_new(false, false, sizeof(struct Card));
	g_array_set_size(s->cards, 0);
	river_node_v1_set_position(s->node, b.x, b.y);
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, b.width, b.height, 0x101a2b);
	if (exiting) {
		struct wl_region *empty = wl_compositor_create_region(compositor);
		wl_surface_set_input_region(s->wl, empty);
		wl_region_destroy(empty);
	} else {
		wl_surface_set_input_region(s->wl, NULL);
	}
	if (v->mode == VIEW_PALETTE) {
		draw_palette(seat,cr,s);
	} else if (v->mode == VIEW_CANVAS) {
		draw_canvas(seat, cr, s);
	} else {
		double progress = exiting ? remaining : 1-remaining;
		draw_overview(seat, cr, s, progress);
		if (progress < 1) {
			cairo_set_operator(cr, CAIRO_OPERATOR_DEST_IN);
			cairo_set_source_rgba(cr, 0, 0, 0, progress);
			cairo_paint(cr);
		}
	}
	commit(s, cr);
}

static struct Window *card_at(struct Seat *seat) {
	struct Surface *s = seat->view.surface;
	for (int i = s->cards->len-1; i >= 0; i--) {
		struct Card card = g_array_index(s->cards, struct Card, i);
		struct Rect r = card.rect;
		if (seat->x >= r.x && seat->y >= r.y && seat->x < r.x+r.width && seat->y < r.y+r.height)
			return card.window;
	}
	return NULL;
}

static int hover_index(struct Seat *seat);

static void overview_press(struct Seat *seat, uint32_t code, uint32_t state) {
	struct Navigation *v = &seat->view;
	struct Surface *s = v->surface;
	int index = hover_index(seat);
	struct Button *button = index >= 0 ? &s->buttons[index] : NULL;
	if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (!v->pressed || code != BTN_LEFT)
			return;
		struct Window *w = v->drag;
		v->pressed = false;
		v->drag = NULL;
		int from = v->drag_space;
		v->drag_space = 0;
		if (button && button->action == WORKSPACE) {
			if (v->moved && w)
				overview_move(seat, w, button->value);
			else if (v->moved && from)
				overview_reorder(from, button->value);
			else if (from == button->value) {
				dismiss_view(seat);
				binding_activate_space(seat, (union Arg){.i = from});
			}
		} else if (!v->moved && w && !button && card_at(seat) == w) {
			dismiss_view(seat);
			focus_from_overview(seat, w);
		}
		return;
	}
	if (v->pressed)
		return;
	if (button && code == BTN_LEFT) {
		struct Window *w = button->window;
		switch (button->action) {
		case LAUNCH:
			start_app(seat, s->catalog->pdata[button->value]);
			dismiss_view(seat);
			break;
		case WORKSPACE:
			v->drag_space = button->value;
			v->pressed = true;
			v->moved = false;
			v->start_x = seat->x;
			v->start_y = seat->y;
			break;
		case MINIMIZE:
			minimize_window(w);
			break;
		case ZOOM:
		case UNMINIMIZE:
			if (w->minimized) {
				w->reveal_start = -1;
				w->source = w->task_button;
			}
			restore_group(w);
			w->minimized = w->desktop_hidden = false;
			w->raise = true;
			if (button->action == ZOOM)
				set_snap(w, is_maximized(w) ? FREE : MAXIMIZE);
			break;
		case CLOSE:
			w->close = true;
			break;
		default:
			break;
		}
		return;
	}
	struct Window *w = card_at(seat);
	if (!w)
		return;
	if (code == BTN_MIDDLE) {
		for (int i = 0; i < s->cards->len; i++)
			if (g_array_index(s->cards, struct Card, i).window == w)
				v->selection = v->selection/v->page_size*v->page_size + i;
		v->enlarged = !v->enlarged;
		return;
	}
	v->pressed = true;
	v->moved = false;
	v->drag = w;
	v->start_x = seat->x;
	v->start_y = seat->y;
}

static void view_press(struct Seat *seat, uint32_t code, uint32_t state) {
	struct Navigation *v = &seat->view;
	if (!v->mode || wm.locked)
		return;
	if (code == BTN_RIGHT) {
		dismiss_view(seat);
		return;
	}
	if (v->mode == VIEW_PALETTE) {
		int i = hover_index(seat);
		if (code == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED && i >= 0) {
			v->selection = v->surface->buttons[i].value;
			choose_result(seat);
		}
		return;
	}
	if (v->mode == VIEW_OVERVIEW) {
		history_begin(seat);
		overview_press(seat, code, state);
		history_end(seat);
		return;
	}
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		struct Window *w = code == BTN_LEFT ? card_at(seat) : NULL;
		if (w && canvas_held(w))
			return;
		v->pressed = true;
		v->moved = false;
		v->drag = w;
		seat->edge_time = 0;
		v->start_x = seat->x;
		v->start_y = seat->y;
		if (w)
			history_begin(seat);
		v->origin_x = w ? w->layout.x : 0;
		v->origin_y = w ? w->layout.y : 0;
	} else if (v->pressed) {
		v->pressed = false;
		struct Window *w = v->drag;
		v->drag = NULL;
		if (v->moved && w) {
			canvas_drop(w);
			history_end(seat);
		} else if (!v->moved && w) {
			history_end(seat);
			dismiss_view(seat);
			focus_from_overview(seat, w);
		} else if (!v->moved && code == BTN_LEFT) {
			v->x = CLAMP(v->x + (seat->x-v->surface->width/2)/v->scale, -1e8, 1e8);
			v->y = CLAMP(v->y + (seat->y-v->surface->height/2)/v->scale, -1e8, 1e8);
			visit_map(seat);
		}
	}
}

static void view_motion(struct Seat *seat) {
	struct Navigation *v = &seat->view;
	int dx = seat->x-v->start_x, dy = seat->y-v->start_y;
	if (!v->pressed || (!v->moved && abs(dx) < 3 && abs(dy) < 3))
		return;
	v->moved = true;
	if (v->mode == VIEW_OVERVIEW) {
		river_window_manager_v1_manage_dirty(window_manager_v1);
		return;
	}
	if (!v->drag) {
		int x = canvas_snap(CLAMP(dx/v->scale, -1e8, 1e8));
		int y = canvas_snap(CLAMP(dy/v->scale, -1e8, 1e8));
		canvas_pan(seat->focused, v->origin_x-x, v->origin_y-y);
		v->origin_x = x;
		v->origin_y = y;
	} else if (canvas_window(v->drag) && v->drag->space == seat->focused) {
		canvas_move(v->drag, round(CLAMP(v->origin_x + dx/v->scale, -1e8, 1e8)),
		            round(CLAMP(v->origin_y + dy/v->scale, -1e8, 1e8)));
	}
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static void view_key(struct Seat *seat, xkb_keysym_t sym, uint32_t code) {
	struct Navigation *v = &seat->view;
	bool enter = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
	if (v->mode == VIEW_PALETTE && v->surface && v->surface->palette && v->surface->palette->confirm) {
		if (sym == XKB_KEY_Escape)
			v->surface->palette->confirm = NULL;
		else if (enter)
			choose_result(seat);
		return;
	}
	if (v->mode == VIEW_PALETTE && enter) {
		choose_result(seat);
		return;
	}
	if (sym == XKB_KEY_Escape && v->enlarged) {
		v->enlarged = false;
	} else if (sym == XKB_KEY_Escape) {
		dismiss_view(seat);
	} else if (v->mode == VIEW_CANVAS) {
		if (enter)
			visit_map(seat);
		else if (v->pressed)
			return;
		else if (sym == XKB_KEY_g)
			canvas_arrange(seat);
		else if (sym == XKB_KEY_0)
			canvas_fit(seat);
		else if (sym == XKB_KEY_plus || sym == XKB_KEY_equal || sym == XKB_KEY_minus)
			canvas_zoom(v, sym == XKB_KEY_minus ? 0.8 : 1.25, 0, 0);
		else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Up || sym == XKB_KEY_Down)
			binding_pan(seat, (union Arg){.i = sym == XKB_KEY_Left ? RIVER_WINDOW_V1_EDGES_LEFT :
			            sym == XKB_KEY_Right ? RIVER_WINDOW_V1_EDGES_RIGHT :
			            sym == XKB_KEY_Up ? RIVER_WINDOW_V1_EDGES_TOP : RIVER_WINDOW_V1_EDGES_BOTTOM});
	} else if (v->mode == VIEW_OVERVIEW && sym == XKB_KEY_space && !*v->query) {
		v->enlarged = !v->enlarged;
	} else if (enter) {
		g_autoptr(GArray) items = overview_items(v);
		if (v->selection < items->len) {
			struct Card card = g_array_index(items, struct Card, v->selection);
			dismiss_view(seat);
			if (card.window)
				focus_from_overview(seat, card.window);
			else
				start_app(seat, v->surface->catalog->pdata[card.app_index]);
		}
	} else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Up || sym == XKB_KEY_Down ||
	           sym == XKB_KEY_Page_Up || sym == XKB_KEY_Page_Down || sym == XKB_KEY_Tab) {
		int delta = sym == XKB_KEY_Left ? -1 : sym == XKB_KEY_Up ? -v->columns :
		            sym == XKB_KEY_Down ? v->columns : sym == XKB_KEY_Page_Up ? -v->page_size :
		            sym == XKB_KEY_Page_Down ? v->page_size : 1;
		v->selection = MAX(0, v->selection + delta);
	} else {
		size_t len = strlen(v->query);
		if (sym == XKB_KEY_BackSpace && len)
			*g_utf8_find_prev_char(v->query, v->query+len) = 0;
		else {
			uint32_t c = xkb_state_key_get_utf32(seat->key_state, code+8);
			if (!g_unichar_isprint(c) || len+4 >= sizeof v->query)
				return;
			len += g_unichar_to_utf8(c, v->query+len);
			v->query[len] = 0;
		}
		v->selection = 0;
		v->enlarged = false;
	}
}

// An empty background belongs to a different Wayland client. Listen below
// the windows while a menu is open so a click there dismisses the menu.
static void menu_background(struct Output *o) {
	if (!o->menu_open || !viewporter || wm.locked) {
		drop(&o->dismiss);
		return;
	}
	struct Surface *s = surface(&o->dismiss, NULL, o);
	struct Rect b = o->windowed;
	river_node_v1_set_position(s->node, b.x, b.y);
	river_node_v1_place_bottom(s->node);
	if (s->dest_width != b.width || s->dest_height != b.height) {
		destination(s, b.width, b.height);
		cairo_t *cr = begin(s, 1, 1, 0);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		commit(s, cr);
	}
}

// An outgoing surface takes no input. The minimized client is already hidden.
static void render_minimize(struct Window *w) {
	struct Output *o = active_on_output(w->space);
	if (!o || !w->minimized || wm.locked || !effect("windows") || !w->task_button.width)
		w->minimize_start = 0;
	double t = animation_step(&w->minimize_start);
	if (!t) {
		drop(&w->minimize_surface);
		return;
	}
	struct Rect a = w->layout, b = w->task_button;
	int x = b.x+(a.x-b.x)*t, y = b.y+(a.y-b.y)*t;
	int width = MAX(1, b.width+(a.width-b.width)*t);
	int height = MAX(1, b.height+(a.height-b.height)*t);
	struct Surface *s = surface(&w->minimize_surface, NULL, NULL);
	river_node_v1_set_position(s->node, x, y);
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, width, height, 0x1b273d);
	if (!draw_preview(cr, w, 0, 0, width, height)) {
		int size = MIN(48, MIN(width, height));
		app_icon(cr, (width-size)/2, (height-size)/2, w->app_id, NULL, size);
	}
	cairo_set_operator(cr, CAIRO_OPERATOR_DEST_IN);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.35+0.65*t);
	cairo_paint(cr);
	commit(s, cr);
}

// Keep the hint anchored to the destination, clear of the two title bars.
struct Rect tab_hint_rect(struct Window *stack, struct Rect bounds) {
	struct Rect r = stack->layout;
	int top = r.y - (stack->csd && !stack->stack_id ? 0 : titlebar_height);
	int width = MIN(192, bounds.width), height = 58;
	int x = CLAMP(r.x+(r.width-width)/2, bounds.x, bounds.x+bounds.width-width);
	int y = top - FRAME - TAB_RISE - height;
	if (y < bounds.y)
		y = MIN(top+titlebar_height+FRAME+TAB_RISE, bounds.y+bounds.height-height);
	return (struct Rect){x, MAX(y, bounds.y), width, height};
}

static void render_tab_hint(struct Seat *seat, struct Window *stack, struct Output *o) {
	struct Surface *s = surface(&seat->preview, NULL, NULL);
	struct Rect r = tab_hint_rect(stack, o->windowed);
	river_node_v1_set_position(s->node, r.x, r.y);
	river_node_v1_place_top(s->node);
	unsigned accent = tab_accent();
	bool below = r.y >= stack->layout.y;
	if (s->tab_preview && s->width == r.width && s->hint_accent == accent && s->hint_below == below)
		return;
	s->tab_preview = true;
	s->hint_accent = accent;
	s->hint_below = below;
	cairo_t *cr = begin(s, r.width, r.height, 0);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	int y = below ? 15 : 5, mid = y+19;
	for (int i = 5; i > 0; i--) {
		rounded(cr, 6-i, y+2-i, r.width-12+2*i, 38+2*i, 12+i);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.07);
		cairo_fill(cr);
	}
	box(cr, 6, y, r.width-12, 38, 12, 0x45536b);
	box(cr, 7, y+1, r.width-14, 36, 11, 0x171f2e);
	int cx = r.width/2, edge = below ? y : y+38;
	color(cr, 0x171f2e);
	cairo_move_to(cr, cx-8, edge+(below ? 1 : -1));
	cairo_line_to(cr, cx, edge+(below ? -6 : 6));
	cairo_line_to(cr, cx+8, edge+(below ? 1 : -1));
	cairo_fill_preserve(cr);
	color(cr, 0x45536b);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	box(cr, 18, mid-10, 20, 20, 6, accent);
	box(cr, 23, mid-1, 10, 2, 1, tab_ink(accent));
	box(cr, 27, mid-5, 2, 10, 1, tab_ink(accent));
	styled_label(cr, "Release to add tab", 47, mid, r.width-60, 0xf2f5fc, false, "Sans Bold 13px");
	commit(s, cr);
}

void desktop_render(void) {
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->minimize_start || w->minimize_surface)
			render_minimize(w);
		if (!w->minimize_start)
			w->task_button = (struct Rect){0};
	}
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		if (wm.locked || (o->menu_window && o->menu_window->space != o->active)) {
			o->menu_open = false;
			o->menu_window = NULL;
		}
		menu_background(o);
		if (o->active->focused && o->active->focused->fullscreen) {
			if (o->menu_window)
				o->menu_open = false;
			if (o->menu_open)
				render_menu(o);
			else
				drop(&o->menu);
			drop(&o->tip);
			for (int i = 0; i < o->panel_count; i++)
				drop(&o->panels[i].surface);
			struct Surface *s = surface(&o->unzoom, NULL, o);
			river_node_v1_set_position(s->node, o->real.x + o->real.width / 2 - 54,
						   o->real.y);
			river_node_v1_place_top(s->node);
			cairo_t *cr = begin(s, 108, 32, 0x141b2a);
			button(s, cr, 0, 0, 108, "Exit full screen", FULL, o->active->focused, 0,
			       0x304157);
			commit(s, cr);
			continue;
		}
		drop(&o->unzoom);
		for (int i = 0; i < o->panel_count; i++)
			render_panel(o, i);
		render_tip(o);
		if (o->menu_open && o->windowed.width > 0)
			render_menu(o);
		else
			drop(&o->menu);
	}
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		render_switcher(seat);
		render_view(seat);
		o = pointer_output(seat);
		int dest = edge_workspace(seat, o);
		if (dest) {
			struct Surface *hint = surface(&seat->preview, NULL, NULL);
			int x = seat->pointer_x < o->real.x+20 ? o->real.x+16 : o->real.x+o->real.width-196;
			int y = CLAMP(seat->pointer_y-24, o->windowed.y, o->windowed.y+o->windowed.height-48);
			river_node_v1_set_position(hint->node, x, y);
			river_node_v1_place_top(hint->node);
			hint->tab_preview = true;
			cairo_t *cr = begin(hint, 180, 48, 0);
			cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
			cairo_paint(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
			box(cr, 2, 4, 176, 40, 12, seat_rgb(seat));
			box(cr, 3, 5, 174, 38, 11, 0x171f2e);
			char text[48];
			snprintf(text, sizeof text, "Move to workspace %d", dest);
			label(cr, text, 4, 24, 172, 0xf0f6ff, true);
			commit(hint, cr);
			continue;
		}
		enum Snap snap = !canvas_grid && !scroll_mode && o && seat->dragged && !seat->op_edges &&
		                 seat->op_window && !fixed_size(seat->op_window) && (!seat->op_window->group || seat->op_window->pair_paused)
				     ? snap_at(o->real, seat->pointer_x, seat->pointer_y)
				     : FREE;
		struct Window *stack = o && seat->op_title && seat->op_window && seat->dragged
		                       ? tab_target(seat->op_window, seat) : NULL;
		if (stack) {
			render_tab_hint(seat, stack, o);
			continue;
		}
		bool aligned = o && seat->op_window && seat->dragged && seat->aligned && snap == FREE;
		struct Rect split = {0};
		if (o && seat->dragged && !seat->op_edges && in_strip(seat->op_window))
			split = scroll_drop(seat->op_window, seat->pointer_x, seat->pointer_y, false);
		if (snap == FREE && !aligned && !split.width) {
			drop(&seat->preview);
			continue;
		}
		struct Surface *s = surface(&seat->preview, NULL, NULL);
		struct Rect r = split.width ? split : aligned ? seat->op_window->layout : snap_rect(o->windowed, snap, false);
		int header = split.width || (aligned && seat->op_window->csd && !seat->op_window->stack_id) ? 0 : titlebar_height;
		river_node_v1_set_position(s->node, r.x, r.y - header);
		river_node_v1_place_top(s->node);
		if (s->tab_preview || s->preview_snap != snap) {
			s->tab_preview = false;
			s->shadow = 0;
			s->preview_snap = snap;
			s->fade_start = -1;
		}
		if (!s->fade_start && s->width == r.width && s->height == r.height + header)
			continue;
		cairo_t *cr = begin(s, r.width, r.height + header, seat_rgb(seat));
		cairo_set_operator(cr, CAIRO_OPERATOR_DEST_IN);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.27 - 0.19*animation_step(&s->fade_start));
		cairo_paint(cr);
		commit(s, cr);
	}
}

static bool has_visible_windows(struct Output *o) {
	struct Window *w;

	wl_list_for_each(w, &wm.windows, link)
		if (w->space == o->active && !w->minimized)
			return true;
	return false;
}

void set_desktop_visible(struct Output *o, bool visible) {
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		if (seat->focused != o->active)
			continue;
		if (visible && seat_window(seat))
			seat->desktop_focus = seat_window(seat);
		if (!visible && seat->desktop_focus && seat->desktop_focus->space == o->active) {
			if (!seat_window(seat) && seat->desktop_focus->desktop_hidden) {
				seat->focused_window = o->active->focused = seat->desktop_focus;
				seat->warp = true;
			}
			seat->desktop_focus = NULL;
		}
	}
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != o->active)
			continue;
		if (!visible && w->desktop_hidden) {
			w->minimized = w->desktop_hidden = false;
			w->reveal_start = w->tab_hidden ? 0 : -1;
		} else if (visible && !w->minimized) {
			w->desktop_hidden = true;
			minimize_window(w);
		}
	}
}

static void click(struct Seat *seat, struct Output *o, struct Button b, bool right) {
	struct Window *w = b.window;
	if (wm.locked || (o && o->menu_open && o->power_menu && o->menu_seat != seat))
		return;
	if (b.action == POWER_RUN && (!o || !o->menu_open || !o->power_menu ||
	    b.value != o->power_confirm || b.value < P_LOGOUT))
		return;
	wm.last_seat = seat;
	if (o && seat->focused != o->active) {
		seat->focused = o->active;
		seat->focused_window = NULL;
	}
	if (o && b.action == SPACE_PAGE) {
		o->app_page = b.value;
		o->selection = -1;
		return;
	}
	if (o && (b.action == CATEGORY || b.action == SEARCH || b.action == CLEAR_SEARCH ||
	          b.action == PAGE || b.action == APPS)) {
		struct Output *other;
		wl_list_for_each(other, &wm.outputs, link)
			if (other != o && other->menu_seat == seat)
				other->menu_open = false;
		o->menu_seat = seat;
		o->power_menu = false;
	} else if (o) {
		o->menu_open = o->power_menu = false;
		o->menu_window = NULL;
	}
	if (w && !right && !seat->op_window)
		history_begin(seat);
	switch (b.action) {
	case SELECT_TAB:
		seat_focus_window(seat, w);
		seat->warp = false;
		break;
	case STACK_TAB:
		seat_focus_window(seat, w);
		binding_tabs(seat, (union Arg){0});
		break;
	case PAUSE_PAIR:
		pause_pair(w);
		break;
	case PAIR:
		if (w && w->tab_hidden)
			seat_focus_window(seat, w);
		toggle_pair(w);
		break;
	case TILE:
		seat_focus_window(seat, w);
		if (!mosaic && is_maximized(w) && w->return_to_tile)
			w->return_to_tile = false;
		if (!mosaic && w->snap != FREE)
			set_snap(w, FREE);
		else
			toggle_tile(w);
		break;
	case FULL:
		seat_focus_window(seat, w);
		binding_toggle_fullscreen(seat, (union Arg){0});
		break;
	case UNMINIMIZE:
		seat_focus_window(seat, w);
		break;
	case MINIMIZE:
		minimize_window(w);
		break;
	case CLOSE:
		w->close = true;
		break;
	case ZOOM:
	case SNAP:
		seat_focus_window(seat, w);
		set_snap(w, b.action == SNAP ? b.value : is_maximized(w) ? FREE : MAXIMIZE);
		break;
	case SEARCH:
		break;
	case CLEAR_SEARCH:
	case CATEGORY:
		o->category = b.value;
		o->app_page = o->selection = 0;
		o->query[0] = 0;
		break;
	case APPS:
		o->category = o->app_page = o->selection = 0;
		o->query[0] = 0;
		o->menu_open = !o->menu_open || o->menu_window;
		o->menu_window = NULL;
		if (o->menu_open)
			load_apps();
		break;
	case TASK:
		if (right) {
			struct Panel *bar = &o->panels[seat->hover->index];
			window_menu(w, seat, o->windowed.x+logical(o, seat->x), bar->y+logical(o, seat->y));
		} else {
			seat_focus_window(seat, w);
		}
		break;
	case DESKTOP:
		set_desktop_visible(o, has_visible_windows(o));
		break;
	case PREV:
		o->panels[seat->hover->index].page--;
		break;
	case NEXT:
		o->panels[seat->hover->index].page++;
		break;
	case PAGE:
		o->app_page += b.value;
		break;
	case SWITCH_SPACE:
		cycle_workspace(seat, right ? -1 : b.value);
		break;
	case WORKSPACE:
		binding_activate_space(seat, (union Arg){.i = b.value});
		break;
	case SEND:
		seat_focus_window(seat, w);
		binding_move_to_space(seat, (union Arg){.i = b.value});
		break;
	case SETTINGS:
		launch_origin(seat);
		binding_spawn(seat, (union Arg){.v = (char *[]){"seatwave-settings", right ? "--panel" : NULL, NULL}});
		break;
	case LOCK:
		binding_spawn(seat, (union Arg){.v = (char *[]){"seatwave-lock", NULL}});
		break;
	case POWER:
	case POWER_PICK:
	case POWER_RUN:
		if (right) {
			binding_spawn(seat, (union Arg){.v = (char *[]){"seatwave-settings", "--power", NULL}});
		} else if (b.action == POWER || (b.action == POWER_PICK && b.value >= P_LOGOUT)) {
			struct Output *other;
			wl_list_for_each(other, &wm.outputs, link)
				if (other != o && other->menu_seat == seat)
					other->menu_open = false;
			o->power_menu = o->menu_open = true;
			o->menu_seat = seat;
			o->menu_panel = -1;
			o->power_confirm = b.action == POWER ? -1 : b.value;
			o->selection = b.action == POWER ? G_N_ELEMENTS(power_choices) : 0;
		} else if (b.value == P_LOGOUT) {
			binding_exit(seat, (union Arg){0});
		} else if (b.value == P_LOCK) {
			binding_spawn(seat, (union Arg){.v = (char *[]){"seatwave-lock", NULL}});
		} else {
			binding_spawn(seat, (union Arg){.v = (char *[]){"seatwave-power", (char *)power_choices[b.value].command, NULL}});
		}
		break;
	case LAUNCH:
		start_app(seat, apps->pdata[b.value]);
		break;
	default:
		break;
	}
	if (w && !right && !seat->op_window)
		history_end(seat);
}

void binding_launcher(struct Seat *seat, union Arg arg) {
	struct Output *o = seat->focused ? active_on_output(seat->focused) : NULL;
	if (!o || wm.locked || seat->op_window)
		return;
	finish_switch(seat, false);
	// A keyboard-only layout has no Apps button to anchor the drawer to.
	o->menu_panel = -1;
	o->menu_x = pixels(o, o->windowed.width)/2;
	for (int i = 0; i < o->panel_count && o->menu_panel < 0; i++) {
		struct Surface *s = o->panels[i].surface;
		for (int j = 0; s && j < s->count; j++) {
			if (s->buttons[j].action != APPS)
				continue;
			struct Rect r = s->buttons[j].rect;
			o->menu_panel = i;
			o->menu_x = r.x + r.width/2;
			break;
		}
	}
	if (o->menu_seat != seat)
		o->menu_open = false;
	click(seat, o, (struct Button){.action = APPS}, false);
}

static int hover_index(struct Seat *seat) {
	struct Surface *s = seat->hover;
	if (!s)
		return -1;
	if (s->edge == 1 && s->tabbed &&
	    tab_contains(s->window, seat->x+s->offset_x, seat->y+s->offset_y))
		return -1;
	for (int i = 0; i < s->count; i++) {
		struct Rect r = s->buttons[i].rect;
		if (seat->x >= r.x && seat->x < r.x + r.width &&
		    seat->y >= r.y && seat->y < r.y + r.height)
			return i;
	}
	return -1;
}

struct Window *hovered_tab(struct Seat *seat) {
	struct Surface *s = seat->hover;
	if (!s || s->edge != 1 || !s->window || !s->window->stack_id)
		return NULL;
	if (tab_contains(s->window, seat->x+s->offset_x, seat->y+s->offset_y))
		return s->window;
	int i = hover_index(seat);
	if (i >= 0 && s->buttons[i].action == SELECT_TAB && !s->buttons[i].value)
		return s->buttons[i].window;
	return NULL;
}

// Use one hit test for both the cursor and the actual resize operation.
// Coordinates exclude shadows. The upper strip includes the title bar.
int frame_edges(int edge, bool csd, int width, int height, int x, int y) {
	if (edge == 1 || edge == 2) {
		if (edge == 1 && !csd && y >= FRAME) {
			if (x >= FRAME && x < width-FRAME)
				return 0;
			if (y >= 16)
				return x < FRAME ? 4 : 8;
		}
		if (x < 16)
			return edge | 4;
		if (x >= width-16)
			return edge | 8;
	} else if (y >= height-16) {
		return edge | 2;
	} else if (csd && y < 16) {
		return edge | 1;
	}
	return edge;
}

static int resize_edges(struct Surface *s, int x, int y) {
	if (s->edge == 1 && tab_contains(s->window, x+s->offset_x, y+s->offset_y))
		return 0;
	return frame_edges(s->edge, s->csd, s->width-2*s->shadow, s->height,
	                   x-s->shadow, s->edge == 1 ? y-s->shadow : y);
}

struct Window *hovered_title(struct Seat *seat) {
	struct Surface *s = seat->hover;
	if (!s || s->edge != 1 || !s->window || hover_index(seat) >= 0 ||
	    resize_edges(s, seat->x, seat->y))
		return NULL;
	return s->window;
}

const char *frame_cursor(int edges, bool button) {
	if (button)
		return "pointer";
	switch (edges) {
	case 1: case 2: return "ns-resize";
	case 4: case 8: return "ew-resize";
	case 5: case 10: return "nwse-resize";
	case 6: case 9: return "nesw-resize";
	default: return "default";
	}
}

static void update_cursor(struct Seat *seat) {
	struct Surface *s = seat->hover;
	if (!s || !seat->pointer || !shm || !compositor)
		return;
	if (!seat->cursor_theme) {
		char theme[32];
		snprintf(theme, sizeof theme, "seatwave-seat-%d", seat->index + 1);
		seat->cursor_theme = wl_cursor_theme_load(seat->index < 0 ? g_getenv("XCURSOR_THEME") : theme, 24, shm);
		if (!seat->cursor_theme)
			return;
	}
	int edges = s->window ? allowed_edges(s->window, resize_edges(s, seat->x, seat->y)) : 0;
	const char *name = frame_cursor(edges, hover_index(seat) >= 0);
	struct wl_cursor *cursor = wl_cursor_theme_get_cursor(seat->cursor_theme, name);
	if (!cursor || !cursor->image_count || cursor == seat->cursor)
		return;
	struct wl_cursor_image *image = cursor->images[0];
	struct wl_buffer *buffer = wl_cursor_image_get_buffer(image);
	if (!buffer)
		return;
	if (!seat->cursor_surface)
		seat->cursor_surface = wl_compositor_create_surface(compositor);
	seat->cursor = cursor;
	wl_pointer_set_cursor(seat->pointer, seat->enter_serial, seat->cursor_surface, image->hotspot_x, image->hotspot_y);
	wl_surface_attach(seat->cursor_surface, buffer, 0, 0);
	wl_surface_damage(seat->cursor_surface, 0, 0, image->width, image->height);
	wl_surface_commit(seat->cursor_surface);
}

static void refresh_hover(struct Surface *s) {
	if (s && s->count) {
		g_clear_pointer(&s->caption, free);
		river_window_manager_v1_manage_dirty(window_manager_v1);
	}
}

static void motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
	struct Seat *seat = data;
	struct Window *tab = hovered_tab(seat);
	struct Window *bar = hovered_title(seat);
	int old = hover_index(seat);
	struct Surface *s = seat->hover;
	seat->x = s && s->dest_width ? wl_fixed_to_double(x)*s->width/s->dest_width : wl_fixed_to_int(x);
	seat->y = s && s->dest_height ? wl_fixed_to_double(y)*s->height/s->dest_height : wl_fixed_to_int(y);
	if (seat->view.mode && seat->hover == seat->view.surface && !wm.locked)
		view_motion(seat);
	update_cursor(seat);
	if (s && s->output && s == s->output->menu && s->output->menu_window && s->output->selection >= 0) {
		s->output->selection = -1;
		refresh_hover(s);
	}
	if (old != hover_index(seat) || tab != hovered_tab(seat) || bar != hovered_title(seat))
		refresh_hover(seat->hover);
}

static void enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *wl,
		  wl_fixed_t x, wl_fixed_t y) {
	struct Seat *seat = data;
	seat->cursor = NULL;
	seat->enter_serial = serial;
	seat->hover = wl ? wl_surface_get_user_data(wl) : NULL;
	motion(data, p, 0, x, y);
	refresh_hover(seat->hover);
}

static void leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *wl) {
	struct Seat *seat = data;
	refresh_hover(seat->hover);
	seat->hover = NULL;
}

static void status_click(struct Seat *seat, json_object *item, const char *event) {
	json_object *args = json_object_object_get(item, event);
	if (!json_object_is_type(args, json_type_array))
		return;
	size_t n = json_object_array_length(args);
	if (!n || n > 32)
		return;
	char *argv[33] = {0};
	for (size_t i = 0; i < n; i++)
		argv[i] = (char *)json_object_get_string(json_object_array_get_idx(args, i));
	char coords[5][16];
	bool popup = n == 1 && (!g_strcmp0(argv[0], "seatwave-volume") || !g_strcmp0(argv[0], "seatwave-quick"));
	if ((n == 5 && !g_strcmp0(argv[0], "seatwave-tray")) || popup ||
	    (n == 2 && !g_strcmp0(argv[0], "seatwave-devices"))) {
		struct Surface *s = seat->hover;
		struct Output *o = s->output;
		struct Panel *bar = &o->panels[s->index];
		int top = o->windowed.y - o->real.y;
		int values[] = {o->windowed.x + logical(o, seat->x), bar->y + logical(o, seat->y),
		                o->windowed.x + logical(o, seat->x) - o->real.x, top,
		                o->real.height - top - o->windowed.height};
		argv[n++] = o->connector ? o->connector : "";
		for (size_t i = 0; i < G_N_ELEMENTS(values); i++) {
			snprintf(coords[i], sizeof coords[i], "%d", values[i]);
			argv[n++] = coords[i];
		}
		argv[n++] = bar->top ? "top" : "bottom";
		if (!strcmp(argv[0], "seatwave-quick") && seat->name)
			argv[n++] = seat->name;
	}
	if (!strcmp(argv[0], "seatwave-launch"))
		launch_origin(seat);
	binding_spawn(seat, (union Arg){.v = argv});
}

static void pressed(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t code,
		    uint32_t state) {
	struct Seat *seat = data;
	struct Surface *s = seat->hover;
	if (s && s->window && state == WL_POINTER_BUTTON_STATE_PRESSED && code == BTN_LEFT) {
		struct Output *o = active_on_output(s->window->space);
		if (o && o->menu_seat == seat) {
			o->menu_open = false;
			o->menu_window = NULL;
		}
	}
	if (s && s->cards) {
		if (seat->view.surface == s && (code == BTN_LEFT || code == BTN_RIGHT || code == BTN_MIDDLE)) {
			view_press(seat, code, state);
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		return;
	}
	if (!s || state != WL_POINTER_BUTTON_STATE_PRESSED || (code != BTN_LEFT && code != BTN_RIGHT))
		return;
	if (s->output && s == s->output->dismiss) {
		s->output->menu_open = false;
		s->output->menu_window = NULL;
		river_window_manager_v1_manage_dirty(window_manager_v1);
		return;
	}
	if (s->panel)
		close_view(seat);
	if (s->window && code == BTN_RIGHT) {
		// River can send pointer_position after the button event. Anchor to
		// the decoration that received this click, including its shadow.
		struct Rect r = s->window->layout;
		window_menu(s->window, seat, r.x+s->offset_x+seat->x, r.y+s->offset_y+seat->y);
		river_window_manager_v1_manage_dirty(window_manager_v1);
		return;
	}
	int x = seat->x, y = seat->y;
	river_window_manager_v1_manage_dirty(window_manager_v1);
	int index = hover_index(seat);
	if (index >= 0) {
		struct Button b = s->buttons[index];
		if (s->panel && ((b.action == APPS && code == BTN_LEFT) || b.action == TASK)) {
			s->output->menu_panel = s->index;
			s->output->menu_x = x;
		}
		if (b.action == STATUS)
			status_click(seat, s->items[index], code == BTN_RIGHT ? "right" : "click");
		else if (code == BTN_LEFT || b.action == TASK || b.action == SETTINGS || b.action == POWER || b.action == SWITCH_SPACE)
			click(seat, s->output, b, code == BTN_RIGHT);
		return;
	}
	struct Window *w = s->window;
	if (!w)
		return;
	int edge = resize_edges(s, x, y);
	if (!edge) {
		if (seat->last_title == w && time - seat->last_click < 350) {
			seat->last_title = NULL;
			click(seat, NULL, (struct Button){.action = ZOOM, .window = w}, false);
			return;
		}
		seat->last_title = w;
		seat->last_click = time;
	}
	start_pointer_op(seat, w, edge);
	if (seat->op_window == w)
		seat->op_title = !edge;
}

static void axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t v) {
	struct Seat *seat = data;
	struct Surface *s = seat->hover;
	if (s && s->edge == 1 && s->window && s->window->stack_id && v && !seat->op_window) {
		struct Window *next = tab_neighbor(s->window, v > 0 ? 1 : -1);
		if (next) {
			seat_focus_window(seat, next);
			seat->warp = false;
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		return;
	}
	if (!s || !s->output || !v)
		return;
	if (s->cards) {
		struct Navigation *nav = &seat->view;
		if (s != nav->surface || !nav->mode || nav->pressed || wm.locked)
			return;
		if (nav->mode == VIEW_CANVAS)
			canvas_zoom(nav, v > 0 ? 0.8 : 1.25, seat->x-s->width/2, seat->y-s->height/2);
		else
			nav->selection = MAX(0, nav->selection + (v > 0 ? 1 : -1)*nav->columns);
		river_window_manager_v1_manage_dirty(window_manager_v1);
		return;
	}
	struct Output *o = s->output;
	int i = hover_index(seat);
	if (s->panel && i >= 0 && s->buttons[i].action == STATUS)
		status_click(seat, s->items[i], v > 0 ? "down" : "up");
	else if (s->panel && i >= 0 && s->buttons[i].action == SWITCH_SPACE)
		click(seat, o, (struct Button){.action = SWITCH_SPACE, .value = v > 0 ? 1 : -1}, false);
	else if (s->panel)
		o->panels[s->index].page += v > 0 ? 1 : -1;
	else if (o && !o->menu_window)
		o->app_page += v > 0 ? 1 : -1;
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = enter, .leave = leave, .motion = motion, .button = pressed, .axis = axis};

bool desktop_focus_menu(struct Seat *seat) {
	if (seat->view.mode) {
		struct Output *o = active_on_output(seat->focused);
		if (!o || wm.locked || seat->switch_target || seat_menu(seat) ||
		    (seat->view.mode == VIEW_CANVAS && !canvas_grid)) {
			close_view(seat);
		} else {
			struct Surface *s = surface(&seat->view.surface, NULL, o);
			river_seat_v1_focus_shell_surface(seat->obj, s->shell);
			return true;
		}
	}
	if (seat->switch_target) {
		if (!wm.locked && seat->switch_target->space == seat->focused && active_on_output(seat->focused)) {
			struct Surface *s = surface(&seat->switcher, NULL, NULL);
			river_seat_v1_focus_shell_surface(seat->obj, s->shell);
			return true;
		}
		finish_switch(seat, false);
	}
	struct Output *o = seat_menu(seat);
	if (!o)
		return false;
	struct Surface *menu = surface(&o->menu, NULL, o);
	river_seat_v1_focus_shell_surface(seat->obj, menu->shell);
	return true;
}

static void keymap(void *data, struct wl_keyboard *keys, uint32_t format, int fd, uint32_t size) {
	struct Seat *seat = data;
	xkb_state_unref(seat->key_state);
	seat->key_state = NULL;
	if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
			struct xkb_keymap *km = xkb_keymap_new_from_buffer(ctx, map, size-1,
				XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
			if (km)
				seat->key_state = xkb_state_new(km);
			xkb_keymap_unref(km);
			xkb_context_unref(ctx);
			munmap(map, size);
		}
	}
	close(fd);
}

static void modifiers(void *data, struct wl_keyboard *keys, uint32_t serial, uint32_t depressed,
		      uint32_t latched, uint32_t locked, uint32_t group) {
	struct Seat *seat = data;
	if (seat->key_state)
		xkb_state_update_mask(seat->key_state, depressed, latched, locked, 0, 0, group);
	if (seat->switch_target && seat->key_state &&
	    !xkb_state_mod_name_is_active(seat->key_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_DEPRESSED)) {
		finish_switch(seat, true);
		river_window_manager_v1_manage_dirty(window_manager_v1);
	}
}

static void key(void *data, struct wl_keyboard *keys, uint32_t serial, uint32_t time,
		uint32_t code, uint32_t state) {
	struct Seat *seat = data;
	if (!seat->key_state || state != WL_KEYBOARD_KEY_STATE_PRESSED)
		return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(seat->key_state, code+8);
	if (seat->view.mode && !wm.locked) {
		view_key(seat, sym, code);
		river_window_manager_v1_manage_dirty(window_manager_v1);
		return;
	}
	if (seat->switch_target) {
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return)
			finish_switch(seat, sym == XKB_KEY_Return);
		else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right)
			binding_switch(seat, (union Arg){.i = sym == XKB_KEY_Left ? -1 : 1});
		river_window_manager_v1_manage_dirty(window_manager_v1);
		return;
	}
	struct Output *o = seat_menu(seat);
	if (!o)
		return;
	if (sym == XKB_KEY_Escape) {
		o->menu_open = false;
		o->menu_window = NULL;
	} else if (o->power_menu) {
		struct Surface *s = o->menu;
		int count = o->power_confirm < 0 ? G_N_ELEMENTS(power_choices)+1 : 2;
		if (!s || s->count != count)
			return;
		int step = count == 2 ? 1 : 3;
		if (sym == XKB_KEY_Left || sym == XKB_KEY_ISO_Left_Tab)
			o->selection = (o->selection+count-1)%count;
		else if (sym == XKB_KEY_Right || sym == XKB_KEY_Tab)
			o->selection = (o->selection+1)%count;
		else if (sym == XKB_KEY_Up)
			o->selection = o->selection < step ? count-1 : o->selection-step;
		else if (sym == XKB_KEY_Down)
			o->selection = o->selection == count-1 ? 0 : MIN(count-1, o->selection+step);
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space)
			click(seat, o, s->buttons[o->selection], false);
	} else if (o->menu_window) {
		struct Surface *s = o->menu;
		if (!s || !s->count)
			return;
		if (sym == XKB_KEY_Up || sym == XKB_KEY_Left)
			o->selection = o->selection <= 0 ? s->count-1 : o->selection-1;
		else if (sym == XKB_KEY_Down || sym == XKB_KEY_Right)
			o->selection = o->selection < 0 ? 1 : (o->selection+1)%s->count;
		else if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) &&
		         o->selection >= 0 && o->selection < s->count)
			click(seat, o, s->buttons[o->selection], false);
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		g_autoptr(GArray) results = app_matches(apps, o->category, o->query);
		if (o->selection < results->len)
			click(seat, o, (struct Button){.action=LAUNCH,
				.value=g_array_index(results, int, o->selection)}, false);
	} else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
		g_autoptr(GArray) results = app_matches(apps, o->category, o->query);
		int delta = sym == XKB_KEY_Up ? -o->columns : sym == XKB_KEY_Down ? o->columns :
		            sym == XKB_KEY_Left ? -1 : 1;
		o->selection = CLAMP(o->selection + delta, 0, MAX(0, (int)results->len-1));
		o->app_page = o->selection / MAX(1, o->page_size);
	} else {
		size_t len = strlen(o->query);
		if (sym == XKB_KEY_BackSpace) {
			if (len)
				*g_utf8_find_prev_char(o->query, o->query+len) = 0;
		} else {
			uint32_t c = xkb_state_key_get_utf32(seat->key_state, code+8);
			if (!g_unichar_isprint(c) || len+4 >= sizeof o->query)
				return;
			len += g_unichar_to_utf8(c, o->query+len);
			o->query[len] = 0;
		}
		o->category = o->selection = o->app_page = 0;
	}
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static void key_enter(void *data, struct wl_keyboard *k, uint32_t serial,
		      struct wl_surface *s, struct wl_array *keys) {}
static void key_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {}
static void repeat_info(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {}

static const struct wl_keyboard_listener key_listener = {
	.keymap=keymap, .enter=key_enter, .leave=key_leave, .key=key,
	.modifiers=modifiers, .repeat_info=repeat_info
};

static void release_keys(struct Seat *seat) {
	if (seat->keys)
		wl_keyboard_release(seat->keys);
	seat->keys = NULL;
	xkb_state_unref(seat->key_state);
	seat->key_state = NULL;
}

static void capabilities(void *data, struct wl_seat *input, uint32_t caps) {
	struct Seat *seat = data;
	seat->offline = !caps;
	if (seat->offline) {
		seat->focused_window = seat->entered = NULL;
		seat->warp = seat->moved = false;
		seat->switch_target = NULL;
		if (seat->op_window)
			finish_pointer_op(seat);
		close_view(seat);
		if (wm.last_seat == seat)
			wm.last_seat = NULL;
		camera_release(seat);
		struct Output *o;
		wl_list_for_each(o, &wm.outputs, link) {
			if (o->swipe_seat == seat)
				reset_slide(o);
			if (o->menu_seat == seat) {
				o->menu_seat = NULL;
				o->menu_open = false;
			}
		}
	}
	river_window_manager_v1_manage_dirty(window_manager_v1);
	seat->keyboard = caps & WL_SEAT_CAPABILITY_KEYBOARD;
	if (seat->keyboard && !seat->keys) {
		seat->keys = wl_seat_get_keyboard(input);
		wl_keyboard_add_listener(seat->keys, &key_listener, seat);
	} else if (!seat->keyboard && seat->keys)
		release_keys(seat);
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !seat->pointer) {
		seat->pointer = wl_seat_get_pointer(input);
		wl_pointer_add_listener(seat->pointer, &pointer_listener, seat);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && seat->pointer) {
		wl_pointer_release(seat->pointer);
		seat->pointer = NULL;
		seat->hover = NULL;
	}
}

static void named(void *data, struct wl_seat *input, const char *name) {
	struct Seat *seat = data;
	free(seat->name);
	seat->name = strdup(name);
	if (!strcmp(name, "default"))
		return;
	int index = !strncmp(name, "seat-", 5) && strlen(name) == 6 && name[5] >= 'a' && name[5] <= 'f'
			? name[5] - 'a'
			: 0;
	bool taken;
	do {
		taken = false;
		struct Seat *other;
		wl_list_for_each(other, &wm.seats, link)
			if (other != seat && other->index == index)
				taken = true;
		if (taken)
			index++;
	} while (taken);
	seat->index = index;
	seat->cursor_set = false;
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

void desktop_seat(struct Seat *seat, uint32_t id) {
	static const struct wl_seat_listener events = {.capabilities = capabilities, .name = named};
	seat->input = wl_registry_bind(globals, id, &wl_seat_interface, 4);
	wl_seat_add_listener(seat->input, &events, seat);
}

void desktop_remove_seat(struct Seat *seat) {
	drop(&seat->view.surface);
	drop(&seat->switcher);
	g_list_free(seat->recent);
	free(seat->name);
	if (wm.last_seat == seat)
		wm.last_seat = NULL;
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		if (o->swipe_seat == seat)
			reset_slide(o);
		if (o->menu_seat == seat) {
			o->menu_seat = NULL;
			o->menu_open = false;
			o->menu_window = NULL;
		}
	}
	release_keys(seat);
	if (seat->cursor_surface)
		wl_surface_destroy(seat->cursor_surface);
	if (seat->cursor_theme)
		wl_cursor_theme_destroy(seat->cursor_theme);
	drop(&seat->preview);
	if (seat->pointer)
		wl_pointer_release(seat->pointer);
	if (seat->input)
		wl_seat_destroy(seat->input);
}
