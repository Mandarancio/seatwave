// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include <gio/gdesktopappinfo.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <sys/mman.h>
#include <unistd.h>
#include "jrwm.h"
#include "catalog.h"
#include <xkbcommon/xkbcommon.h>

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_registry *globals;
static GPtrArray *apps;

enum Action {
	FULL,
	MINIMIZE,
	ZOOM,
	CLOSE,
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
	LOGOUT,
	CANCEL,
	SNAP,
	WORKSPACE,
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
	struct river_decoration_v1 *decoration;
	struct river_shell_surface_v1 *shell;
	struct river_node_v1 *node;
	struct Output *output;
	struct Window *window;
	int width, height, count, edge;
	uint32_t seats;
	char *caption;
	bool maximized, csd;
	int shadow;
	struct Button buttons[128];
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
	wl_surface_destroy(s->wl);
	free(s->caption);
	free(s);
	*slot = NULL;
}

void desktop_remove_window(struct Window *w) {
	for (int i = 0; i < 4; i++)
		drop(&w->frame[i]);
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		if (o->menu_window == w) {
			o->menu_window = NULL;
			o->menu_open = false;
		}
		// Invalidate only controls referencing this window before the next render.
		struct Surface *surfaces[] = {o->unzoom, o->panel, o->menu};
		for (size_t i = 0; i < G_N_ELEMENTS(surfaces); i++) {
			struct Surface *s = surfaces[i];
			for (int j = 0; s && j < s->count; j++)
				if (s->buttons[j].window == w)
					s->buttons[j] = (struct Button){0};
		}
	}
}

void desktop_remove_output(struct Output *o) {
	drop(&o->unzoom);
	drop(&o->panel);
	drop(&o->menu);
}

void desktop_global(struct wl_registry *registry, uint32_t id, const char *name, uint32_t version) {
	globals = registry;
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
	wl_surface_damage(s->wl, 0, 0, s->width, s->height);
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
		if (o->menu_open && !o->menu_window && o->menu_seat == seat && o->panel &&
		    !(o->active->focused && o->active->focused->fullscreen))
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
		if (!app && !strchr(id, '/') && !g_str_has_prefix(id, "applications-")) {
			g_autofree char *file = g_strconcat(id, ".desktop", NULL);
			desktop = g_desktop_app_info_new(file);
			app = G_APP_INFO(desktop);
		}
		GIcon *icon = app ? g_app_info_get_icon(app) : NULL;
		g_autoptr(GtkIconInfo) info = icon ? gtk_icon_theme_lookup_by_gicon(
		    theme, icon, size, GTK_ICON_LOOKUP_FORCE_SIZE) : NULL;
		pixels = info ? gtk_icon_info_load_icon(info, NULL) :
		    gtk_icon_theme_load_icon(theme, id, size, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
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
	if (s->output && s == s->output->panel) {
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
	if (action == TASK && s->output->bar.compact) {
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

	river_node_v1_set_position(s->node, b.x + (o->bar.reverse ? b.width-width : 0),
	                           o->bar.top ? b.y : b.y + b.height - height);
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
	int limit = width-194;
	if (width >= 520)
		label(cr, "Desktops", 20, bottom+16, 75, 0xaebed8, false);
	int start = width >= 520 ? 96 : 10;
	int slot = MIN(36, (limit-start)/9);
	int i = 0;
	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link) {
		if (++i > 9 || slot < 15)
			break;
		char n[] = {'0'+i, 0};
		button(s, cr, start+(i-1)*slot, bottom, slot, n, WORKSPACE, NULL, i,
		       space == o->active ? 0x3169bb : 0x232f46);
	}
	button(s, cr, width-188, bottom, 66, "Lock", LOCK, NULL, 0, 0x283850);
	button(s, cr, width-120, bottom, 108, o->confirm_exit ? "End session?" : "Log out",
	       LOGOUT, NULL, 0, o->confirm_exit ? 0x913d50 : 0x493040);
	commit(s, cr);
}

static void render_menu(struct Output *o) {
	struct Surface *s = surface(&o->menu, NULL, o);
	struct Rect b = o->windowed;
	struct Window *w = o->menu_window;
	if (!w) {
		render_launcher(o, s, b);
		return;
	}
	int width = MIN(480, b.width), height = 248;
	river_node_v1_set_position(s->node, b.x + (o->bar.reverse ? b.width-width : 0),
	                           o->bar.top ? b.y : b.y + b.height - height);
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, width, height, 0x141b2a);
	label(cr, title(w), 14, 20, width - 66, 0xe5f0ff, false);
	button(s, cr, width - 44, 4, 40, "×", CANCEL, NULL, 0, 0x304157);
	const char *labels[] = {"Restore",  "Left",	 "Right",      "Maximize",   "Bottom",
				"Top left", "Top right", "Lower left", "Lower right"};
	for (int i = 0; i < 9; i++)
		button(s, cr, 6 + i % 3 * ((width - 12) / 3), 42 + i / 3 * 34, (width - 12) / 3,
		       labels[i], SNAP, w, i, 0x304157);
	button(s, cr, 6, 146, width / 3 - 4, "Minimize", MINIMIZE, w, 0, 0x304157);
	button(s, cr, width / 3 + 2, 146, width / 3 - 4, "Full screen", FULL, w, 0, 0x304157);
	button(s, cr, 2 * width / 3 - 2, 146, width / 3 - 4, "Close", CLOSE, w, 0, 0x913d50);
	label(cr, "Move to desktop", 12, 195, 160, 0xbacee4, false);
	for (int i = 1; i <= 9; i++) {
		char n[] = {'0' + i, 0};
		button(s, cr, 6 + (i - 1) * ((width - 12) / 9), 210, (width - 12) / 9, n, SEND,
		       w, i, 0x304157);
	}
	commit(s, cr);
}

static void render_panel(struct Output *o) {
	struct Rect b = o->windowed;
	struct Taskbar bar = o->bar;
	if (b.width < 1 || !bar.height) {
		drop(&o->panel);
		if (b.width > 0 && o->menu_open && o->menu_window)
			render_menu(o);
		else
			drop(&o->menu);
		return;
	}
	struct Surface *s = surface(&o->panel, NULL, o);
	river_node_v1_set_position(s->node, b.x, bar.top ? b.y-bar.height : b.y+b.height);
	river_node_v1_place_top(s->node);
	cairo_t *cr = begin(s, b.width, bar.height, 0x0f1522);
	int y = (bar.height - 32) / 2;
	int left = 6, right = b.width - 6;
	if (bar.apps) {
		button(s, cr, bar.reverse ? right-84 : left, y, 84, "▦  Apps", APPS, NULL, 0, 0x3169bb);
		if (bar.reverse)
			right -= 88;
		else
			left += 88;
	}
	if (bar.desktop) {
		int desktop = 0;
		struct Space *space;
		wl_list_for_each(space, &wm.spaces, link) {
			desktop++;
			if (o->active == space)
				break;
		}
		char number[24];
		snprintf(number, sizeof number, "▣  %d", desktop);
		button(s, cr, bar.reverse ? left : right-58, y, 58, number, DESKTOP, NULL, 0, 0x20293c);
		if (bar.reverse)
			left += 62;
		else
			right -= 62;
	}
	if (bar.tasks) {
		int n = 0;
		struct Window *w;
		wl_list_for_each(w, &wm.windows, link)
			if (w->space == o->active)
				n++;
		int cell = bar.compact ? 64 : 136;
		int slots = CLAMP((right-left) / cell, 1, 100);
		if (n > slots) {
			button(s, cr, left, y, 34, "‹", PREV, NULL, 0, 0x20293c);
			button(s, cr, right-34, y, 34, "›", NEXT, NULL, 0, 0x20293c);
			left += 34;
			right -= 34;
			slots = CLAMP((right-left) / cell, 1, 100);
		}
		int width = MIN(bar.compact ? 64 : 216, (right-left) / MAX(1, MIN(slots, n)));
		o->page = CLAMP(o->page, 0, MAX(0, n - 1) / slots);
		int i = -slots * o->page;
		wl_list_for_each_reverse(w, &wm.windows, link) {
			if (w->space != o->active)
				continue;
			if (i >= 0 && i < slots && width > 20)
				button(s, cr, left + i * width, y, width, title(w), TASK, w, 0,
				       w->minimized ? 0x141b2a : w == o->active->focused ? 0x284570 : 0x20293c);
			i++;
		}
	}
	commit(s, cr);
	if (o->menu_open)
		render_menu(o);
	else
		drop(&o->menu);
}

void desktop_render(void) {
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		if (o->active->focused && o->active->focused->fullscreen) {
			o->menu_open = false;
			drop(&o->menu);
			drop(&o->panel);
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
		render_panel(o);
	}
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		o = pointer_output(seat);
		enum Snap snap = o && seat->dragged && !seat->op_edges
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
		if (s->width == r.width && s->height == r.height + TITLE)
			continue;
		cairo_t *cr = begin(s, r.width, r.height + TITLE, seat_rgb(seat));
		cairo_set_operator(cr, CAIRO_OPERATOR_DEST_IN);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.27);
		cairo_paint(cr);
		commit(s, cr);
	}
}

static void show_desktop(struct Output *o) {
	struct Window *w;
	bool restore = true;
	wl_list_for_each(w, &wm.windows, link)
		if (w->space == o->active && !w->minimized)
			restore = false;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != o->active)
			continue;
		if (restore && w->desktop_hidden) {
			w->minimized = w->desktop_hidden = false;
		} else if (!restore && !w->minimized) {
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
		show_desktop(o);
		break;
	case PREV:
		o->page--;
		break;
	case NEXT:
		o->page++;
		break;
	case PAGE:
		o->app_page += b.value;
		o->confirm_exit = false;
		break;
	case WORKSPACE:
		binding_activate_space(seat, (union Arg){.i = b.value});
		break;
	case SEND:
		seat_focus_window(seat, w);
		binding_move_to_space(seat, (union Arg){.i = b.value});
		break;
	case LOCK:
		binding_spawn(seat, (union Arg){.v = (char *[]){"mpx-lock", NULL}});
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

static void refresh_hover(struct Surface *s) {
	if (s && s->count) {
		g_clear_pointer(&s->caption, free);
		river_window_manager_v1_manage_dirty(window_manager_v1);
	}
}

static void motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
	struct Seat *seat = data;
	int old = hover_index(seat);
	seat->x = wl_fixed_to_int(x);
	seat->y = wl_fixed_to_int(y);
	if (old != hover_index(seat))
		refresh_hover(seat->hover);
}

static void enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *wl,
		  wl_fixed_t x, wl_fixed_t y) {
	struct Seat *seat = data;
	seat->hover = wl ? wl_surface_get_user_data(wl) : NULL;
	motion(data, p, 0, x, y);
	refresh_hover(seat->hover);
}

static void leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *wl) {
	struct Seat *seat = data;
	refresh_hover(seat->hover);
	seat->hover = NULL;
}

static void pressed(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t code,
		    uint32_t state) {
	struct Seat *seat = data;
	struct Surface *s = seat->hover;
	if (!s || state != WL_POINTER_BUTTON_STATE_PRESSED || (code != BTN_LEFT && code != BTN_RIGHT))
		return;
	int x = seat->x, y = seat->y;
	river_window_manager_v1_manage_dirty(window_manager_v1);
	for (int i = 0; i < s->count; i++) {
		struct Button b = s->buttons[i];
		struct Rect r = b.rect;
		if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) {
			if (code == BTN_LEFT || b.action == TASK)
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
	int edge = s->edge;
	int margin = s->shadow + FRAME;
	if (edge == 1 && !w->csd && y >= margin && x >= margin && x < s->width - margin) {
		if (seat->last_title == w && time - seat->last_click < 350) {
			seat->last_title = NULL;
			click(seat, NULL, (struct Button){.action = ZOOM, .window = w}, false);
			return;
		}
		seat->last_title = w;
		seat->last_click = time;
		edge = 0;
	} else if (edge == 1 || edge == 2) {
		if (x < s->shadow + 16)
			edge |= 4;
		if (x >= s->width - s->shadow - 16)
			edge |= 8;
	} else if (y >= s->height - 16)
		edge |= 2;
	else if (w->csd && y < 16)
		edge |= 1;
	start_pointer_op(seat, w, edge);
}

static void axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t v) {
	struct Seat *seat = data;
	struct Surface *s = seat->hover;
	if (!s || !s->output || !v)
		return;
	struct Output *o = s->output;
	if (s == o->panel)
		o->page += v > 0 ? 1 : -1;
	else if (!o->menu_window)
		o->app_page += v > 0 ? 1 : -1;
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = enter, .leave = leave, .motion = motion, .button = pressed, .axis = axis};

bool desktop_focus_menu(struct Seat *seat) {
	struct Output *o = seat_menu(seat);
	if (!o)
		return false;
	// The panel already exists when opening the menu in a manage sequence.
	river_seat_v1_focus_shell_surface(seat->obj, o->panel->shell);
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
}

static void key(void *data, struct wl_keyboard *keys, uint32_t serial, uint32_t time,
		uint32_t code, uint32_t state) {
	struct Seat *seat = data;
	struct Output *o = seat_menu(seat);
	if (!o || !seat->key_state || state != WL_KEYBOARD_KEY_STATE_PRESSED)
		return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(seat->key_state, code+8);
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
	drop(&seat->preview);
	if (seat->pointer)
		wl_pointer_release(seat->pointer);
	if (seat->input)
		wl_seat_destroy(seat->input);
}
