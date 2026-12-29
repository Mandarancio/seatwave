// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include <math.h>
#include <json-c/json.h>
#include <sys/inotify.h>
#include <unistd.h>
#include "jrwm.h"

static json_object *preferences;

// The desktop publishes one atomic snapshot per Wayland session. Keep a
// usable launcher while it starts, including when running JrWM standalone.
static char *panel_directory(void) {
	const char *display = g_getenv("WAYLAND_DISPLAY");
	g_autofree char *name = g_path_get_basename(display ? display : "default");
	return g_build_filename(g_get_user_runtime_dir(), "mpx-panels", name, NULL);
}

int panel_watch(void) {
	g_autofree char *dir = panel_directory();
	g_mkdir_with_parents(dir, 0700);
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd >= 0 && inotify_add_watch(fd, dir, IN_MOVED_TO) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

void panel_read(void) {
	g_autofree char *dir = panel_directory();
	g_autofree char *path = g_build_filename(dir, "panels.json", NULL);
	json_object *next = json_object_from_file(path);
	if (!next && preferences)
		return;
	json_object_put(preferences);
	preferences = next ? next : json_tokener_parse(
	    "{\"panel_profiles\":{\"*\":{\"bars\":[{"
	    "\"left\":[\"apps\",\"workspace\",\"pins\",\"tasks\"],\"center\":[],"
	    "\"right\":[\"tray\",\"network\",\"bluetooth\",\"brightness\",\"pulseaudio\",\"battery\",\"custom/notifications\","
	    "\"quick\",\"custom/settings\",\"custom/lock\",\"desktop\",\"clock\"]}]}}}");
	const char *style = json_object_get_string(json_object_object_get(preferences, "decoration_style"));
	titlebar_height = !g_strcmp0(style, "adwaita") ? ADWAITA_TITLE : COMPACT_TITLE;
	json_object *motion = json_object_object_get(preferences, "animations");
	int speed = json_object_get_int(json_object_object_get(preferences, "animation_speed"));
	animation_configure(!motion || json_object_get_boolean(motion), speed);
	int count = json_object_get_int(json_object_object_get(preferences, "workspaces"));
	static_spaces = count >= 1 && count <= 9 ? count : 9;
	int grid = json_object_get_int(json_object_object_get(preferences, "canvas_grid"));
	canvas_grid = json_object_get_boolean(json_object_object_get(preferences, "canvas")) ?
	              (grid == 5 ? 5 : 10) : 0;
	mosaic = !canvas_grid && json_object_get_boolean(json_object_object_get(preferences, "mosaic"));
	scroll_mode = !canvas_grid && !mosaic && panel_flag(preferences, "scroll", false);
	json_object *distance = json_object_object_get(preferences, "magnet_distance");
	magnet_distance = distance ? CLAMP(json_object_get_int(distance), 0, 40) : 12;
	if (canvas_grid)
		static_spaces = 1;
	else if (mosaic)
		static_spaces = wl_list_length(&wm.spaces);
}

bool adwaita_controls(void) {
	return titlebar_height == ADWAITA_TITLE;
}

unsigned tab_accent(void) {
	json_object *value = json_object_object_get(preferences, "tab_accent");
	return value ? json_object_get_int(value) & 0xffffff : 0xffcd69;
}

bool effect(const char *name) {
	return panel_flag(preferences, "animations", true) &&
	       panel_flag(json_object_object_get(preferences, "effects"), name, true);
}

json_object *panel_status(void) {
	return json_object_object_get(preferences, "status");
}

bool panel_flag(json_object *obj, const char *name, bool fallback) {
	json_object *value = json_object_object_get(obj, name);
	return value ? json_object_get_boolean(value) : fallback;
}

// GTK owns the wallpaper. Its per-output drag totals survive coalesced
// filesystem events. Consume each movement only once, including on refresh.
static void background_pan(struct Output *o) {
	if (!canvas_grid || !o->connector || !o->active)
		return;
	json_object *drags = json_object_object_get(preferences, "canvas_drags");
	json_object *drag = json_object_object_get(drags, o->connector);
	if (!drag)
		return;
	int64_t id = json_object_get_int64(json_object_object_get(drag, "id"));
	if (id != o->pan_id) {
		o->pan_id = id;
		o->pan_x = o->pan_y = 0;
	}
	int x = canvas_snap(json_object_get_int(json_object_object_get(drag, "x")));
	int y = canvas_snap(json_object_get_int(json_object_object_get(drag, "y")));
	if (!wm.locked && (o->pan_x != x || o->pan_y != y))
		canvas_pan(o->active, o->pan_x-x, o->pan_y-y);
	o->pan_x = x;
	o->pan_y = y;
}

void panel_layout(struct Output *o) {
	background_pan(o);
	json_object *profiles = json_object_object_get(preferences, "panel_profiles");
	json_object *profile = json_object_object_get(profiles, o->connector ? o->connector : "*");
	if (!profile)
		profile = json_object_object_get(profiles, "*");
	json_object *bars = json_object_object_get(profile, "bars");
	int count = json_object_is_type(bars, json_type_array) ? json_object_array_length(bars) : 0;
	desktop_resize_panels(o, count);
	o->windowed = o->available;
	for (int i = 0; i < count; i++) {
		struct Panel *p = &o->panels[i];
		json_object *bar = json_object_array_get_idx(bars, i);
		json_object_put(p->config);
		p->config = json_object_get(bar);
		p->compact = panel_flag(bar, "compact", false);
		p->top = !g_strcmp0(json_object_get_string(json_object_object_get(bar, "position")), "top");
		int height = json_object_get_int(json_object_object_get(bar, "height"));
		if (height != 36 && height != 42 && height != 52)
			height = PANEL;
		p->draw_height = height;
		height = MAX(1, (int)round(height/(o->ui_scale ?: 1.)));
		p->height = panel_flag(bar, "enabled", true) && height < o->windowed.height ? height : 0;
		o->windowed.height -= p->height;
		p->y = o->windowed.y + (p->top ? 0 : o->windowed.height);
		if (p->top)
			o->windowed.y += p->height;
	}
	if (o->menu_panel >= 0 && (o->menu_panel >= count || !o->panels[o->menu_panel].height)) {
		o->menu_panel = 0;
		if (!o->menu_window)
			o->menu_open = false;
	}
}

static void name(void *data, struct wl_output *obj, const char *connector) {
	struct Output *o = data;
	g_free(o->connector);
	o->connector = g_strdup(connector);
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static void geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h,
                     int32_t subpixel, const char *make, const char *model, int32_t transform) {}
static void mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t rate) {}
static void done(void *d, struct wl_output *o) {}
static void scale(void *d, struct wl_output *o, int32_t factor) {}
static void description(void *d, struct wl_output *o, const char *s) {}

void panel_output(struct Output *o, struct wl_registry *registry, uint32_t id) {
	static const struct wl_output_listener events = {
		.geometry = geometry, .mode = mode, .done = done, .scale = scale,
		.name = name, .description = description
	};
	o->display = wl_registry_bind(registry, id, &wl_output_interface, 4);
	wl_output_add_listener(o->display, &events, o);
}

char *canvas_frame_path(struct Output *o) {
	g_autofree char *dir = panel_directory();
	g_autofree char *base = g_path_get_basename(o->connector);
	g_autofree char *file = g_strconcat(base, ".rgb", NULL);
	return g_build_filename(dir, file, NULL);
}

// Publish cumulative offsets, so skipped frames never lose a pan. Use a
// separate directory to avoid waking the panel configuration watcher.
void canvas_publish(void) {
	static char *last;
	if (!canvas_grid && last && !*last)
		return;
	json_object *state = json_object_new_object();
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		if (!canvas_grid || !o->connector)
			continue;
		json_object *view = json_object_new_object();
		json_object_object_add(view, "x", json_object_new_int64(o->canvas_x - (o->active ? o->active->shift_x : 0)));
		json_object_object_add(view, "y", json_object_new_int64(o->canvas_y - (o->active ? o->active->shift_y : 0)));
		json_object_object_add(view, "scale", json_object_new_double(o->canvas_scale ?: 1.));
		json_object_object_add(state, o->connector, view);
	}
	const char *data = json_object_to_json_string(state);
	if (g_strcmp0(data, last)) {
		g_autofree char *dir = panel_directory();
		g_autofree char *folder = g_build_filename(dir, "canvas", NULL);
		g_autofree char *path = g_build_filename(folder, "view.json", NULL);
		g_mkdir_with_parents(folder, 0700);
		if (g_file_set_contents_full(path, data, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL)) {
			g_free(last);
			last = g_strdup(canvas_grid ? data : "");
		}
	}
	json_object_put(state);
}
