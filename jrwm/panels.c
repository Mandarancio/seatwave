// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include <json-c/json.h>
#include <sys/inotify.h>
#include <unistd.h>
#include "jrwm.h"

static json_object *preferences;

int panel_watch(void) {
	g_autofree char *dir = g_build_filename(g_get_user_config_dir(), "river", NULL);
	g_mkdir_with_parents(dir, 0700);
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd >= 0 && inotify_add_watch(fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

void panel_read(void) {
	g_autofree char *path = g_build_filename(g_get_user_config_dir(), "river", "desktop.json", NULL);
	json_object *next = json_object_from_file(path);
	if (!next && g_file_test(path, G_FILE_TEST_EXISTS))
		return;
	json_object_put(preferences);
	preferences = next;
}

static bool flag(json_object *obj, const char *name, bool fallback) {
	json_object *value = json_object_object_get(obj, name);
	return value ? json_object_get_boolean(value) : fallback;
}

void panel_layout(struct Output *o) {
	json_object *profiles = json_object_object_get(preferences, "panel_profiles");
	json_object *profile = json_object_object_get(profiles, o->connector ? o->connector : "*");
	if (!profile)
		profile = json_object_object_get(profiles, "*");
	json_object *bar = json_object_object_get(profile, "taskbar");
	int height = json_object_get_int(json_object_object_get(bar, "height"));
	const char *position = json_object_get_string(json_object_object_get(bar, "position"));
	if (height != 36 && height != 52)
		height = PANEL;
	o->bar = (struct Taskbar){
		.height = flag(bar, "enabled", true) ? height : 0,
		.top = !g_strcmp0(position, "top"),
		.apps = flag(bar, "apps", true),
		.tasks = flag(bar, "tasks", true),
		.desktop = flag(bar, "desktop", true),
		.compact = flag(bar, "compact", false),
		.reverse = flag(bar, "reverse", false),
	};
	if ((!o->bar.height || !o->bar.apps) && !o->menu_window)
		o->menu_open = false;
	o->windowed = o->available;
	o->windowed.height = MAX(1, o->available.height - o->bar.height);
	if (o->bar.top)
		o->windowed.y += o->bar.height;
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
