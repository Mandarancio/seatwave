// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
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
	    "\"right\":[\"tray\",\"network\",\"pulseaudio\",\"battery\",\"custom/notifications\","
	    "\"custom/settings\",\"custom/lock\",\"desktop\",\"clock\"]}]}}}");
	json_object *motion = json_object_object_get(preferences, "animations");
	int speed = json_object_get_int(json_object_object_get(preferences, "animation_speed"));
	animation_configure(!motion || json_object_get_boolean(motion), speed);
	int count = json_object_get_int(json_object_object_get(preferences, "workspaces"));
	static_spaces = count >= 1 && count <= 9 ? count : 9;
	int grid = json_object_get_int(json_object_object_get(preferences, "canvas_grid"));
	canvas_grid = json_object_get_boolean(json_object_object_get(preferences, "canvas")) ?
	              (grid == 5 ? 5 : 10) : 0;
}

json_object *panel_status(void) {
	return json_object_object_get(preferences, "status");
}

bool panel_flag(json_object *obj, const char *name, bool fallback) {
	json_object *value = json_object_object_get(obj, name);
	return value ? json_object_get_boolean(value) : fallback;
}

void panel_layout(struct Output *o) {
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
