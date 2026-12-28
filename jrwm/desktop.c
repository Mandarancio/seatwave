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
#include "catalog.h"
#include <xkbcommon/xkbcommon.h>

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wp_viewporter *viewporter;
static struct wl_registry *globals;
static GPtrArray *apps;

enum Action {
	FULL,
	MINIMIZE,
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
	LOGOUT,
	CANCEL,
	SNAP,
	WORKSPACE,
	SWITCH_SPACE,
	SEND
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
	int width, height, count, edge, zoom_percent;
	uint32_t seats;
	char *caption;
	bool maximized, csd;
	int shadow;
	bool panel;
	int64_t fade_start;
	enum Snap preview_snap;
	int index;
	json_object *status, *items[128];
	struct Button buttons[128];
	GArray *cards;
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
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		if (seat->view.drag == w) {
			seat->view.drag = NULL;
			seat->view.pressed = false;
		}
		if (seat->view.surface && seat->view.surface->cards)
			g_array_set_size(seat->view.surface->cards, 0);
		seat->recent = g_list_remove(seat->recent, w);
		if (seat->switch_target == w)
			seat->switch_target = NULL;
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
			drop(&seat->view.surface);
		}
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->scroll_surface && seat->scroll_surface->output == o)
			drop(&seat->scroll_surface);
	drop(&o->cover);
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
	if (w) {
		s->decoration = w->csd ? river_window_v1_get_decoration_below(w->obj, s->wl)
				       : river_window_v1_get_decoration_above(w->obj, s->wl);
	} else {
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
	int fd = memfd_create("mpx-shell", MFD_CLOEXEC);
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

static void label(cairo_t *cr, const char *str, int x, int y, int width, unsigned rgb, bool center) {
	if (!str || width < 6)
		return;
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *font = pango_font_description_from_string("Sans Medium 13px");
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
		if (o->menu_open && !o->menu_window && o->menu_seat == seat)
			return o;
	return NULL;
}

static bool window_has_focus(struct Seat *seat, struct Window *w) {
	return !seat->ls_focused && seat_window(seat) == w && !seat_menu(seat);
}

static int badges(cairo_t *cr, struct Window *w, int x, int y, int limit) {
	struct Seat *seat;
	wl_list_for_each_reverse(seat, &wm.seats, link) {
		if (!window_has_focus(seat, w) || x + 20 > limit)
			continue;
		char id[12];
		snprintf(id, sizeof id, "%d", seat->index + 1);
		box(cr, x, y - 10, 20, 20, 10, seat_rgb(seat));
		label(cr, seat->index < 0 ? "D" : id, x, y, 20, 0x09131f, true);
		x += 24;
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
	box(cr, x + 2, y + 1, width - 4, 30, 9, hot ? 0x405579 : bg);
	int left = x + 9;
	if (action == TASK && width >= 32 && s->output->panels[s->index].compact) {
		app_icon(cr, left, y+5, w->app_id, NULL, 22);
		badges(cr, w, left+26, y+16, x+width-2);
		return;
	}
	if (action == TASK && width >= 60) {
		app_icon(cr, left, y+5, w->app_id, NULL, 22);
		left = badges(cr, w, left+28, y+16, x+width-24);
	}
	bool center = action != TASK;
	label(cr, text, center ? x : left, y + 16, center ? width : x + width - left - 6,
	      action == TASK && w->minimized ? 0x95a6bb : 0xf2f6ff, center);
}

// Keep the full title row clickable around each smaller circular control.
static void window_control(struct Surface *s, cairo_t *cr, struct Window *w,
			   int x, int width, enum Action action) {
	struct Rect hit = {x, s->shadow + FRAME, width, TITLE};
	s->buttons[s->count++] = (struct Button){hit, action, w, 0};
	bool hot = hovered(s, hit);
	cairo_save(cr);
	cairo_translate(cr, x + width / 2, s->shadow + (FRAME + TITLE) / 2);
	color(cr, hot ? (action == CLOSE ? 0xcd475e : 0x526581) : 0x39465e);
	cairo_arc(cr, 0, 0, 10, 0, 2 * G_PI);
	cairo_fill(cr);

	color(cr, 0xf2f6ff);
	cairo_set_line_width(cr, 1.5);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	if (action == CLOSE) {
		cairo_move_to(cr, -3, -3);
		cairo_line_to(cr, 3, 3);
		cairo_move_to(cr, 3, -3);
		cairo_line_to(cr, -3, 3);
	} else if (action == MINIMIZE) {
		cairo_move_to(cr, -3.5, 2);
		cairo_line_to(cr, 3.5, 2);
	} else if (w->snap == MAXIMIZE) {
		cairo_rectangle(cr, -4, -2, 6, 6);
		cairo_move_to(cr, -2, -4);
		cairo_line_to(cr, 4, -4);
		cairo_line_to(cr, 4, 2);
	} else {
		cairo_rectangle(cr, -3.5, -3.5, 7, 7);
	}
	cairo_stroke(cr);
	cairo_restore(cr);
}

// Paint each of the four strips in the same frame-relative coordinates.
// Client-side headers keep their own input and a backing under the corner arcs.
enum { SHADOW = 24, RADIUS = 12 };

static void frame_background(cairo_t *cr, struct Window *w, int title, int shadow) {
	int width = w->layout.width + 2 * FRAME;
	int height = w->layout.height + title + 2 * FRAME;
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

static void frame_input(struct Surface *s, int underlay) {
	// Exclude every shadow pixel so clicks pass through to the next window.
	struct wl_region *region = wl_compositor_create_region(compositor);
	bool side = s->edge == 4 || s->edge == 8;
	int x = s->edge == 8 ? 0 : s->shadow;
	int y = s->edge == 1 ? s->shadow : (s->edge == 2 ? underlay : 0);
	int width = side ? FRAME : s->width - 2*s->shadow;
	int height = side ? s->height : s->height - s->shadow - underlay;
	wl_region_add(region, x, y, width, height);
	wl_surface_set_input_region(s->wl, region);
	wl_region_destroy(region);
}

void render_frame(struct Window *w) {
	int width = w->layout.width, height = w->layout.height;
	if (w->fullscreen || width <= 0 || height <= 0) {
		for (int i = 0; i < 4; i++)
			drop(&w->frame[i]);
		return;
	}
	// Suppress the client's exterior shadow, never its header or controls.
	river_window_v1_set_content_clip_box(w->obj, 0, 0, w->csd ? width : 0, w->csd ? height : 0);
	int title_height = w->csd ? 0 : TITLE;
	int shadow = w->floating && w->snap == FREE ? SHADOW : 0;
	int margin = shadow + FRAME;
	int underlay = w->csd && shadow ? MIN(16, MIN(height, width) / 2) : 0;
	int edges[] = {1, 4, 8, 2};
	struct Rect rects[] = {
		{-margin, -title_height-margin, width+2*margin, title_height+margin+underlay},
		{-margin, 0, margin, height},
		{width, 0, margin, height},
		{-margin, height-underlay, width+2*margin, margin+underlay}
	};
	uint32_t seats = 0;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (window_has_focus(seat, w) && seat->index < 30)
			seats |= 1u << (seat->index + 1);
	for (int i = 0; i < 4; i++) {
		if (w->frame[i] && w->frame[i]->csd != w->csd)
			drop(&w->frame[i]);
		struct Surface *s = surface(&w->frame[i], w, NULL);
		struct Rect r = rects[i];
		s->edge = edges[i];
		river_decoration_v1_set_offset(s->decoration, r.x, r.y);
		bool header = !i && !w->csd;
		if (s->width == r.width && s->height == r.height && s->seats == seats &&
		    s->shadow == shadow &&
		    (!header || (s->maximized == (w->snap == MAXIMIZE) && s->caption &&
				 !strcmp(s->caption, title(w)))))
			continue;
		s->seats = seats;
		s->shadow = shadow;
		s->csd = w->csd;
		if (header) {
			s->maximized = w->snap == MAXIMIZE;
			free(s->caption);
			s->caption = strdup(title(w));
		}
		cairo_t *cr = begin(s, r.width, r.height, 0);
		frame_input(s, underlay);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_save(cr);
		cairo_translate(cr, -r.x - FRAME, -r.y - title_height - FRAME);
		if (underlay && (i == 0 || i == 3)) {
			// Leave the interior clear, even for translucent CSD clients.
			cairo_rectangle(cr, -shadow, i == 0 ? -shadow : height + FRAME,
					width + 2*margin, margin);
			cairo_rectangle(cr, FRAME, FRAME, width, height);
			rounded(cr, FRAME, FRAME, width, height, underlay);
			cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
			cairo_clip(cr);
		}
		frame_background(cr, w, title_height, shadow);
		cairo_restore(cr);
		if (header) {
			int step = MIN(28, width / 4);
			int start = width + margin - 3 * step;
			int center = shadow + (FRAME + TITLE) / 2;
			int x = badges(cr, w, margin + 6, center, start);
			int inset = MAX(x, r.width - start);
			if (width >= 380)
				label(cr, title(w), inset, center, r.width - 2*inset, 0xe7edf5, true);
			else
				label(cr, title(w), x, center, start - x - 6, 0xe7edf5, false);
			if (step >= 24) {
				window_control(s, cr, w, start, step, MINIMIZE);
				window_control(s, cr, w, start + step, step, ZOOM);
				window_control(s, cr, w, start + 2 * step, step, CLOSE);
			}
		}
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

static GArray *matches(struct Output *o) {
	GArray *indices = g_array_new(false, false, sizeof(int));
	g_autofree char *q = g_utf8_casefold(o->query, -1);
	g_strstrip(q);
	for (int rank = 0; rank < (*q ? 3 : 1); rank++) {
		for (int i = 0; i < apps->len; i++) {
			struct App *app = apps->pdata[i];
			if ((!o->category || o->category == app->category) && app_rank(app, q) == rank)
				g_array_append_val(indices, i);
		}
	}
	return indices;
}

static bool target(struct Surface *s, struct Rect rect, enum Action action, int value) {
	if (s->count >= G_N_ELEMENTS(s->buttons))
		return false;
	s->buttons[s->count++] = (struct Button){rect, action, NULL, value};
	return hovered(s, rect);
}

static void render_launcher(struct Output *o, struct Surface *s, struct Rect b) {
	int width = MIN(b.width, 734), height = MIN(b.height, 564);
	int side = width < 500 ? 48 : 178;
	int content = width - side - 28;
	o->columns = content >= 400 ? 2 : 1;
	int rows = CLAMP((height - 156) / 46, 1, 9);
	o->page_size = rows * o->columns;
	int cell = content / o->columns;
	g_autoptr(GArray) results = matches(o);
	int total = results->len;
	int pages = MAX(1, (total + o->page_size - 1) / o->page_size);
	o->app_page = CLAMP(o->app_page, 0, pages - 1);
	int first = o->app_page * o->page_size;
	if (o->selection < first || o->selection >= MIN(total, first+o->page_size))
		o->selection = first;

	destination(s, logical(o, width), logical(o, height));
	int menu_y = o->menu_panel < 0 ? (b.height-height)/2 :
	        o->panels[o->menu_panel].top ? 0 : b.height-height;
	river_node_v1_set_position(s->node, b.x + logical(o, CLAMP(o->menu_x-width/2, 0, b.width-width)),
	                           b.y + logical(o, menu_y));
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
		char n[] = {'0'+i, 0};
		button(s, cr, start+(i-1)*slot, bottom, slot, n, WORKSPACE, NULL, i,
		       space == o->active ? 0x3169bb : 0x232f46);
	}
	button(s, cr, width-264, bottom, 74, "Power", POWER, NULL, 0, 0x283850);
	button(s, cr, width-188, bottom, 66, "Lock", LOCK, NULL, 0, 0x283850);
	button(s, cr, width-120, bottom, 108, o->confirm_exit ? "End session?" : "Log out",
	       LOGOUT, NULL, 0, o->confirm_exit ? 0x913d50 : 0x493040);
	commit(s, cr);
}

static void render_menu(struct Output *o) {
	struct Surface *s = surface(&o->menu, NULL, o);
	if (!s->width)
		s->fade_start = -1;
	struct Rect b = o->windowed;
	b.width = pixels(o, b.width);
	b.height = pixels(o, b.height);
	struct Window *w = o->menu_window;
	if (!w) {
		render_launcher(o, s, b);
		return;
	}
	int width = MIN(480, b.width), height = canvas_grid ? 114 : static_spaces == 1 ? 184 : 248;
	destination(s, logical(o, width), logical(o, height));
	int y = o->menu_panel >= 0 && o->panel_count && o->panels[o->menu_panel].top ? 0 : b.height-height;
	river_node_v1_set_position(s->node, b.x + logical(o, CLAMP(o->menu_x-width/2, 0, b.width-width)),
	                           b.y + logical(o, y));
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, width, height, 0x141b2a);
	label(cr, title(w), 14, 20, width - 66, 0xe5f0ff, false);
	button(s, cr, width - 44, 4, 40, "×", CANCEL, NULL, 0, 0x304157);
	const char *labels[] = {"Restore",  "Left",	 "Right",      "Maximize",   "Bottom",
				"Top left", "Top right", "Lower left", "Lower right"};
	if (canvas_grid) {
		button(s, cr, 6, 42, width-12, w->snap == MAXIMIZE ? "Restore" : "Maximize", ZOOM, w, 0, 0x304157);
	} else {
		for (int i = 0; i < 9; i++)
			button(s, cr, 6 + i % 3 * ((width - 12) / 3), 42 + i / 3 * 34, (width - 12) / 3,
			       labels[i], SNAP, w, i, 0x304157);
	}
	int row = canvas_grid ? 76 : 146;
	button(s, cr, 6, row, width / 3 - 4, "Minimize", MINIMIZE, w, 0, 0x304157);
	button(s, cr, width / 3 + 2, row, width / 3 - 4, "Full screen", FULL, w, 0, 0x304157);
	button(s, cr, 2 * width / 3 - 2, row, width / 3 - 4, "Close", CLOSE, w, 0, 0x913d50);
	if (static_spaces == 1) {
		commit(s, cr);
		return;
	}
	label(cr, "Move to desktop", 12, 195, 160, 0xbacee4, false);
	for (int i = 1; i <= static_spaces; i++) {
		char n[] = {'0' + i, 0};
		button(s, cr, 6 + (i - 1) * ((width - 12) / static_spaces), 210, (width - 12) / static_spaces, n, SEND,
		       w, i, 0x304157);
	}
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
	wl_list_for_each_reverse(w, &wm.windows, link) {
		if (w->space != o->active)
			continue;
		if (i >= 0 && i < slots && width > 20)
			button(s, cr, left + i * width, y, width, title(w), TASK, w, 0,
			       w->minimized ? 0x141b2a : w == o->active->focused ? 0x284570 : 0x20293c);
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
			int pulse = ABS(o->workspace_offset);
			unsigned tint = 0x284570 + (pulse/2 << 16) + (pulse << 8) + pulse*2;
			button(s, cr, pos, y, w.width, number, SWITCH_SPACE, NULL, 1, tint);
			continue;
		}
		button(s, cr, pos, y, w.width, w.text, w.action, NULL, 0,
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
			else if (b.action == DESKTOP)
				text = has_visible_windows(o) ? "Show desktop" : "Hide desktop";
			else if (b.action == SWITCH_SPACE)
				text = "Left-click for next workspace · Right-click for previous";
			if (!text || !*text)
				continue;
			struct Surface *tip = surface(&o->tip, NULL, NULL);
			g_autoptr(PangoContext) context = pango_font_map_create_context(pango_cairo_font_map_get_default());
			g_autoptr(PangoLayout) layout = pango_layout_new(context);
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
	struct Rect rect;
	int workspace;
};

static void close_view(struct Seat *seat) {
	seat->view.mode = VIEW_NONE;
	seat->view.drag = NULL;
	seat->view.pressed = false;
}

static void visit_map(struct Seat *seat) {
	struct Navigation *v = &seat->view;
	struct Rect b = seat->focused->output->windowed;
	canvas_pan(seat->focused, v->x - b.x - b.width/2, v->y - b.y - b.height/2);
	close_view(seat);
}

void binding_view(struct Seat *seat, union Arg arg) {
	struct Output *o = seat->focused ? active_on_output(seat->focused) : NULL;
	if (!o || wm.locked || seat->op_window || (arg.i == VIEW_CANVAS && !canvas_grid))
		return;
	struct Navigation *v = &seat->view;
	if (v->mode == arg.i) {
		if (v->mode == VIEW_CANVAS)
			visit_map(seat);
		else
			close_view(seat);
		return;
	}
	struct Seat *other;
	wl_list_for_each(other, &wm.seats, link)
		if (other != seat && other->focused == seat->focused)
			close_view(other);
	finish_switch(seat, false);
	o->menu_open = false;
	*v = (struct Navigation){.mode = arg.i, .surface = v->surface, .columns = 1, .page_size = 1};
	if (v->mode == VIEW_CANVAS)
		canvas_fit(seat);
}

static GArray *overview_items(const char *query) {
	GArray *items = g_array_new(false, false, sizeof(struct Card));
	g_autofree char *filter = g_utf8_casefold(query, -1);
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
	return items;
}

static void draw_overview(struct Seat *seat, cairo_t *cr, struct Surface *s) {
	struct Navigation *v = &seat->view;
	g_autoptr(GArray) items = overview_items(v->query);
	int n = items->len;
	int cols = v->columns = CLAMP(s->width/268, 1, 5);
	int rows = MAX(1, (s->height-130)/154);
	int page = v->page_size = cols*rows;
	v->selection = CLAMP(v->selection, 0, MAX(0, n-1));
	int first = v->selection/page*page;
	char heading[128];
	snprintf(heading, sizeof heading, "%s    ·    %d window%s", canvas_grid ? "Canvas" : "All workspaces", n, n == 1 ? "" : "s");
	label(cr, heading, 36, 36, s->width/2-36, 0xe7efff, false);
	box(cr, s->width/2, 16, s->width/2-36, 40, 12, 0x222f46);
	label(cr, *v->query ? v->query : "Type to find a window", s->width/2+16, 36, s->width/2-64,
	      *v->query ? 0xf0f6ff : 0xb5c4db, false);
	int cw = (s->width-60)/cols, ch = MIN(190, (s->height-130)/MIN(rows, MAX(1, (n+cols-1)/cols)));
	int offset = MAX(0, cols-n)*cw/2;
	for (int i = first; i < MIN(n, first+page); i++) {
		struct Card card = g_array_index(items, struct Card, i);
		struct Window *w = card.window;
		int x = offset + 36 + (i-first)%cols*cw, y = 78 + (i-first)/cols*ch;
		int width = cw-12, height = ch-12;
		card.rect = (struct Rect){x, y, width, height};
		g_array_append_val(s->cards, card);
		bool selected = i == v->selection;
		box(cr, x, y, width, height, 15, selected ? seat_rgb(seat) : 0x354763);
		box(cr, x+2, y+2, width-4, height-4, 13, selected ? 0x243f65 : 0x1b273d);
		char tag[64];
		if (canvas_grid)
			snprintf(tag, sizeof tag, "%s%s", w->space->output && w->space->output->connector ?
			         w->space->output->connector : "Canvas", w->minimized ? "   ·   Minimized" : "");
		else
			snprintf(tag, sizeof tag, "Workspace %d%s", card.workspace, w->minimized ? "   ·   Minimized" : "");
		label(cr, tag, x+16, y+21, width-32, 0xb6cff6, false);
		app_icon(cr, x+width/2-24, y+height/2-22, w->app_id, NULL, 48);
		label(cr, title(w), x+12, y+height-22, width-24, 0xf1f6ff, true);
	}
	if (!n)
		label(cr, *v->query ? "No matching windows" : "No open windows", 0, s->height/2, s->width, 0xcad9ed, true);
	snprintf(heading, sizeof heading, "Arrows to select     ·     Enter to focus     ·     Esc to close         %d / %d",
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
			if (ww > 64 && h > 76)
				app_icon(cr, x+ww/2-22, y+h/2-32, w->app_id, NULL, 44);
			if (ww > 48 && h > 24)
				label(cr, title(w), x+6, y+h/2+(h > 76 ? 26 : 0), ww-12, 0xe9f2ff, true);
		}
	}
	char header[160];
	snprintf(header, sizeof header, "Canvas    ·    %d floating    ·    %g%%    ·    %d px grid",
	         count, (double)(int)(v->scale*10000)/100, canvas_grid);
	box(cr, 16, 12, 360, 38, 12, 0x263855);
	label(cr, header, 32, 31, 332, 0xe4efff, false);
	if (!count)
		label(cr, "Open a window to start using the canvas", 0, height/2, width, 0xd7e9ff, true);
	box(cr, width/2-350, height-52, 700, 38, 12, 0x263855);
	label(cr, "Scroll to zoom   ·   Drag to move or pan   ·   G to arrange   ·   0 to fit   ·   Enter to visit   ·   Esc to close",
	      0, height-33, width, 0xe4efff, true);
}

static void render_view(struct Seat *seat) {
	struct Navigation *v = &seat->view;
	struct Output *o = active_on_output(seat->focused);
	if (!v->mode || !o || wm.locked || (v->mode == VIEW_CANVAS && !canvas_grid)) {
		close_view(seat);
		drop(&v->surface);
		return;
	}
	struct Rect b = o->windowed;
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
	if (v->mode == VIEW_OVERVIEW)
		draw_overview(seat, cr, s);
	else
		draw_canvas(seat, cr, s);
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

static void view_press(struct Seat *seat, uint32_t code, uint32_t state) {
	struct Navigation *v = &seat->view;
	if (!v->mode || wm.locked)
		return;
	if (code == BTN_RIGHT) {
		close_view(seat);
		return;
	}
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		struct Window *w = code == BTN_LEFT ? card_at(seat) : NULL;
		if (v->mode == VIEW_OVERVIEW) {
			if (w) {
				close_view(seat);
				focus_from_overview(seat, w);
			}
			return;
		}
		v->pressed = true;
		v->moved = false;
		v->drag = w;
		v->start_x = seat->x;
		v->start_y = seat->y;
		v->origin_x = w ? w->layout.x : 0;
		v->origin_y = w ? w->layout.y : 0;
	} else if (v->pressed) {
		v->pressed = false;
		struct Window *w = v->drag;
		v->drag = NULL;
		if (v->moved && w) {
			canvas_place(w, NULL);
		} else if (!v->moved && w) {
			close_view(seat);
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
	if (!v->drag) {
		int x = canvas_snap(CLAMP(dx/v->scale, -1e8, 1e8));
		int y = canvas_snap(CLAMP(dy/v->scale, -1e8, 1e8));
		canvas_pan(seat->focused, v->origin_x-x, v->origin_y-y);
		v->origin_x = x;
		v->origin_y = y;
	} else if (canvas_window(v->drag) && v->drag->space == seat->focused) {
		v->drag->zoom_dx = v->drag->zoom_dy = 0;
		v->drag->layout.x = canvas_snap(CLAMP(v->origin_x + dx/v->scale, -1e8, 1e8));
		v->drag->layout.y = canvas_snap(CLAMP(v->origin_y + dy/v->scale, -1e8, 1e8));
	}
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static void view_key(struct Seat *seat, xkb_keysym_t sym, uint32_t code) {
	struct Navigation *v = &seat->view;
	bool enter = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
	if (sym == XKB_KEY_Escape) {
		close_view(seat);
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
	} else if (enter) {
		g_autoptr(GArray) items = overview_items(v->query);
		if (v->selection < items->len) {
			close_view(seat);
			focus_from_overview(seat, g_array_index(items, struct Card, v->selection).window);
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
	}
}

// River pointer bindings cover buttons only. While Meta is down, collect
// wheel events on a small transparent surface surrounding this seat's pointer.
enum { SCROLL_RADIUS = 96 };
static void render_scroll_target(struct Seat *seat) {
	struct Output *o = pointer_output(seat);
	if (!canvas_grid || !seat->canvas_meta || wm.locked || seat->view.mode ||
	    seat->op_window || !o || o->menu_open || (o->active->focused && o->active->focused->fullscreen)) {
		drop(&seat->scroll_surface);
		return;
	}
	struct Surface *s = surface(&seat->scroll_surface, NULL, o);
	s->output = o;
	river_node_v1_set_position(s->node, seat->pointer_x-SCROLL_RADIUS, seat->pointer_y-SCROLL_RADIUS);
	river_node_v1_place_top(s->node);
	int percent = seat == o->zoom_seat && o->zoom_time && (s->zoom_percent ||
	              g_get_monotonic_time()-o->zoom_time < 250000) ? round(100*o->canvas_scale) : 0;
	if (!s->width || s->zoom_percent != percent) {
		cairo_t *cr = begin(s, 2*SCROLL_RADIUS, 2*SCROLL_RADIUS, 0);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		s->zoom_percent = percent;
		if (percent) {
			char text[16];
			snprintf(text, sizeof text, "%d%%", percent);
			int x = seat->pointer_x+90 < o->real.x+o->real.width ? SCROLL_RADIUS+18 : 8;
			int y = seat->pointer_y+60 < o->real.y+o->real.height ? SCROLL_RADIUS+20 : 44;
			cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
			box(cr, x, y, 68, 32, 9, 0x3e6089);
			box(cr, x+1, y+1, 66, 30, 8, 0x182338);
			label(cr, text, x, y+16, 68, 0xeef4ff, true);
		}
		commit(s, cr);
	}
}

// Layer-shell resizes asynchronously. Carry the last wallpaper frame
// through the output commit below all clients, with an empty input region.
static void render_canvas_cover(struct Output *o) {
	if (o->warp_after)
		schedule_frame();
	int64_t now = g_get_monotonic_time();
	if (!viewporter || !o->connector || wm.locked || !canvas_grid ||
	    (now >= o->cover_until && now-o->zoom_time > 1000000)) {
		drop(&o->cover);
		return;
	}
	g_autofree char *path = canvas_frame_path(o);
	struct stat st;
	if (stat(path, &st) < 0) {
		drop(&o->cover);
		return;
	}
	int64_t stamp = st.st_mtim.tv_sec*1000000000LL + st.st_mtim.tv_nsec;
	if (stamp != o->cover_stamp)
		o->cover_until = now+220000;
	if (now >= o->cover_until) {
		drop(&o->cover);
		return;
	}
	schedule_frame();
	if (o->cover && stamp == o->cover_stamp && o->cover->dest_width == o->real.width &&
	    o->cover->dest_height == o->real.height)
		return;
	int fd = open(path, O_RDWR|O_CLOEXEC|O_NOFOLLOW);
	if (fd < 0)
		return;
	o->cover_stamp = stamp;
	uint32_t size[2];
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || read(fd, size, sizeof size) != sizeof size ||
	    !size[0] || !size[1] || size[0] > 16384 || size[1] > 16384 ||
	    st.st_size != sizeof size + 4ULL*size[0]*size[1]) {
		close(fd);
		return;
	}
	struct Surface *s = surface(&o->cover, NULL, NULL);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, st.st_size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, sizeof size, size[0], size[1],
	                                                    4*size[0], WL_SHM_FORMAT_XRGB8888);
	wl_buffer_add_listener(buffer, &listener, NULL);
	wl_shm_pool_destroy(pool);
	close(fd);
	destination(s, o->real.width, o->real.height);
	river_node_v1_set_position(s->node, o->real.x, o->real.y);
	river_node_v1_place_bottom(s->node);
	river_shell_surface_v1_sync_next_commit(s->shell);
	wl_surface_attach(s->wl, buffer, 0, 0);
	wl_surface_damage(s->wl, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(s->wl);
}

void desktop_render(void) {
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		render_canvas_cover(o);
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
		render_scroll_target(seat);
		render_switcher(seat);
		render_view(seat);
		o = pointer_output(seat);
		enum Snap snap = !canvas_grid && o && seat->dragged && !seat->op_edges
				     ? snap_at(o->real, seat->pointer_x, seat->pointer_y)
				     : FREE;
		if (snap == FREE) {
			drop(&seat->preview);
			continue;
		}
		struct Surface *s = surface(&seat->preview, NULL, NULL);
		struct Rect r = snap_rect(o->windowed, snap, false);
		river_node_v1_set_position(s->node, r.x, r.y - TITLE);
		river_node_v1_place_top(s->node);
		if (s->preview_snap != snap) {
			s->preview_snap = snap;
			s->fade_start = -1;
		}
		if (!s->fade_start && s->width == r.width && s->height == r.height + TITLE)
			continue;
		cairo_t *cr = begin(s, r.width, r.height + TITLE, seat_rgb(seat));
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
			w->reveal_start = -1;
		} else if (visible && !w->minimized) {
			w->desktop_hidden = true;
			minimize_window(w);
		}
	}
}

static void click(struct Seat *seat, struct Output *o, struct Button b, bool right) {
	struct Window *w = b.window;
	wm.last_seat = seat;
	if (o && seat->focused != o->active) {
		seat->focused = o->active;
		seat->focused_window = NULL;
	}
	if (o && (b.action == CATEGORY || b.action == SEARCH || b.action == CLEAR_SEARCH ||
	          b.action == PAGE || b.action == APPS)) {
		struct Output *other;
		wl_list_for_each(other, &wm.outputs, link)
			if (other != o && other->menu_seat == seat && !other->menu_window)
				other->menu_open = false;
		o->menu_seat = seat;
		o->confirm_exit = false;
	} else if (o && b.action != LOGOUT) {
		o->menu_open = o->confirm_exit = false;
		o->menu_window = NULL;
	}
	switch (b.action) {
	case FULL:
		seat_focus_window(seat, w);
		binding_toggle_fullscreen(seat, (union Arg){0});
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
		set_snap(w, b.action == SNAP ? b.value : w->snap == MAXIMIZE ? FREE : MAXIMIZE);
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
		o->confirm_exit = false;
		if (o->menu_open)
			load_apps();
		break;
	case TASK:
		if (right) {
			o->menu_window = w;
			o->menu_open = true;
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
		o->confirm_exit = false;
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
		binding_spawn(seat, (union Arg){.v = (char *[]){"mpx-settings", right ? "--panel" : NULL, NULL}});
		break;
	case LOCK:
		binding_spawn(seat, (union Arg){.v = (char *[]){"mpx-lock", NULL}});
		break;
	case POWER:
		binding_spawn(seat, (union Arg){.v = (char *[]){"mpx-settings", "--power", NULL}});
		break;
	case LOGOUT:
		if (o->confirm_exit)
			binding_exit(seat, (union Arg){0});
		o->confirm_exit = true;
		break;
	case LAUNCH: {
		GDesktopAppInfo *app = G_DESKTOP_APP_INFO(((struct App *)apps->pdata[b.value])->info);
		if (app)
			binding_spawn(
			    seat, (union Arg){.v = (char *[]){
						  "mpx-launch",
						  (char *)g_desktop_app_info_get_filename(app), NULL}});
		break;
	}
	default:
		break;
	}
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
	for (int i = 0; i < s->count; i++) {
		struct Rect r = s->buttons[i].rect;
		if (seat->x >= r.x && seat->x < r.x + r.width &&
		    seat->y >= r.y && seat->y < r.y + r.height)
			return i;
	}
	return -1;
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
	return frame_edges(s->edge, s->csd, s->width-2*s->shadow, s->height,
	                   x-s->shadow, s->edge == 1 ? y-s->shadow : y);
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
		snprintf(theme, sizeof theme, "mpx-seat-%d", seat->index + 1);
		seat->cursor_theme = wl_cursor_theme_load(seat->index < 0 ? g_getenv("XCURSOR_THEME") : theme, 24, shm);
		if (!seat->cursor_theme)
			return;
	}
	int edges = s->window ? resize_edges(s, seat->x, seat->y) : 0;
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
	int old = hover_index(seat);
	struct Surface *s = seat->hover;
	seat->x = s && s->dest_width ? wl_fixed_to_double(x)*s->width/s->dest_width : wl_fixed_to_int(x);
	seat->y = s && s->dest_height ? wl_fixed_to_double(y)*s->height/s->dest_height : wl_fixed_to_int(y);
	if (seat->view.mode == VIEW_CANVAS && seat->hover == seat->view.surface && !wm.locked)
		view_motion(seat);
	if (seat->scroll_surface && seat->hover == seat->scroll_surface &&
	    (abs(seat->x-SCROLL_RADIUS) > 32 || abs(seat->y-SCROLL_RADIUS) > 32))
		river_window_manager_v1_manage_dirty(window_manager_v1);
	update_cursor(seat);
	if (old != hover_index(seat))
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
	if (seat->scroll_surface && seat->hover == seat->scroll_surface)
		river_window_manager_v1_manage_dirty(window_manager_v1);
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
	if ((n == 5 && !g_strcmp0(argv[0], "mpx-tray")) || (n == 1 && !g_strcmp0(argv[0], "mpx-volume"))) {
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
	}
	binding_spawn(seat, (union Arg){.v = argv});
}

static void pressed(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t code,
		    uint32_t state) {
	struct Seat *seat = data;
	struct Surface *s = seat->hover;
	if (s && s->cards) {
		if (seat->view.surface == s && (code == BTN_LEFT || code == BTN_RIGHT || code == BTN_MIDDLE)) {
			view_press(seat, code, state);
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		return;
	}
	if (!s || state != WL_POINTER_BUTTON_STATE_PRESSED || (code != BTN_LEFT && code != BTN_RIGHT))
		return;
	if (s->panel)
		close_view(seat);
	int x = seat->x, y = seat->y;
	river_window_manager_v1_manage_dirty(window_manager_v1);
	for (int i = 0; i < s->count; i++) {
		struct Button b = s->buttons[i];
		struct Rect r = b.rect;
		if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) {
			if (s->panel && ((b.action == APPS && code == BTN_LEFT) || b.action == TASK)) {
				s->output->menu_panel = s->index;
				s->output->menu_x = x;
			}
			if (b.action == STATUS)
				status_click(seat, s->items[i], code == BTN_RIGHT ? "right" : "click");
			else if (code == BTN_LEFT || b.action == TASK || b.action == SETTINGS || b.action == SWITCH_SPACE)
				click(seat, s->output, b, code == BTN_RIGHT);
			return;
		}
	}
	struct Window *w = s->window;
	if (!w)
		return;
	if (code == BTN_RIGHT) {
		struct Output *o = active_on_output(w->space);
		if (o) {
			o->menu_window = w;
			o->menu_open = true;
		}
		return;
	}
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
}

static void axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t v) {
	struct Seat *seat = data;
	struct Surface *s = seat->hover;
	if (!s || !s->output || !v)
		return;
	if (s == seat->scroll_surface) {
		if (seat->canvas_meta && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
			if (g_get_monotonic_time()-seat->zoom_reset < 180000)
				return;
			seat->pending_zoom = (seat->pending_zoom ?: 1.) * canvas_scroll_factor(wl_fixed_to_double(v));
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		return;
	}
	if (s->cards) {
		struct Navigation *nav = &seat->view;
		if (s != nav->surface || nav->pressed || wm.locked)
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
	else if (!o->menu_window)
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
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		g_autoptr(GArray) results = matches(o);
		if (o->selection < results->len)
			click(seat, o, (struct Button){.action=LAUNCH,
				.value=g_array_index(results, int, o->selection)}, false);
	} else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
		g_autoptr(GArray) results = matches(o);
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
	drop(&seat->scroll_surface);
	drop(&seat->view.surface);
	drop(&seat->switcher);
	g_list_free(seat->recent);
	free(seat->name);
	if (wm.last_seat == seat)
		wm.last_seat = NULL;
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		if (o->menu_seat == seat) {
			o->menu_seat = NULL;
			if (!o->menu_window)
				o->menu_open = false;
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
