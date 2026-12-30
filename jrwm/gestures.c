// SPDX-License-Identifier: GPL-3.0-or-later
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <libinput.h>
#include <libudev.h>
#include <math.h>
#include <sys/stat.h>
#include <systemd/sd-login.h>
#include <unistd.h>
#include "jrwm.h"

static struct libinput *input;
static struct udev *udev;
static char **assignments;

// Only open touchpads. Leave the compositor in control of input delivery.
static int open_pad(const char *path, int flags, void *data) {
	struct stat st;
	if (stat(path, &st) < 0)
		return -errno;
	struct udev_device *dev = udev_device_new_from_devnum(udev, 'c', st.st_rdev);
	if (!dev)
		return -ENODEV;
	bool pad = !g_strcmp0(udev_device_get_property_value(dev, "ID_INPUT_TOUCHPAD"), "1")
	           && !udev_device_get_property_value(dev, "ID_INPUT_KEYBOARD");
	udev_device_unref(dev);
	if (!pad)
		return -ENODEV;
	int fd = open(path, flags | O_CLOEXEC);
	if (fd < 0) {
		int error = errno;
		g_warning("Touchpad gestures unavailable on %s: %s", path, g_strerror(error));
		return -error;
	}
	return fd;
}

static void close_pad(int fd, void *data) {
	close(fd);
}

static char *assigned_seat(const char *name) {
	for (char **line = assignments; line && *line; line++) {
		char *device = strchr(*line, '=');
		if (device && **line != '#' && !strcmp(device+1, name)) {
			return g_strndup(*line, device - *line);
		}
	}
	return g_strdup("default");
}

struct Pad {
	char *seat;
	struct Gesture gesture;
};

static int fingers(GKeyFile *file, const char *key) {
	if (!g_key_file_has_key(file, "Touchpad", key, NULL))
		return 3;
	int n = g_key_file_get_integer(file, "Touchpad", key, NULL);
	return n == 3 || n == 4 ? n : 0;
}

static enum GestureAction action(GKeyFile *file, const char *key, enum GestureAction fallback) {
	static const char *names[] = {"off", "next", "previous", "show", "hide", "overview", "canvas"};
	g_autofree char *value = g_key_file_get_string(file, "Touchpad", key, NULL);
	for (int i = 0; i < G_N_ELEMENTS(names); i++)
		if (!g_strcmp0(value, names[i]))
			return i;
	return fallback;
}

static void configure(struct Gesture *g) {
	g_autofree char *path = g_build_filename(g_get_user_config_dir(), "river", "touchpad.conf", NULL);
	g_autoptr(GKeyFile) prefs = g_key_file_new();
	g_key_file_load_from_file(prefs, path, G_KEY_FILE_NONE, NULL);
	g->swipe = fingers(prefs, "swipe");
	g->pinch = fingers(prefs, "pinch");
	bool reverse = g_key_file_get_boolean(prefs, "Touchpad", "reverse-swipe", NULL);
	g->left = action(prefs, "swipe-left", reverse ? GESTURE_PREV : GESTURE_NEXT);
	g->right = action(prefs, "swipe-right", reverse ? GESTURE_NEXT : GESTURE_PREV);
	g->up = action(prefs, "swipe-up", GESTURE_RESTORE);
	g->down = action(prefs, "swipe-down", GESTURE_SHOW);
	reverse = g_key_file_get_boolean(prefs, "Touchpad", "reverse-pinch", NULL);
	g->inward = action(prefs, "pinch-in", reverse ? GESTURE_RESTORE : GESTURE_SHOW);
	g->outward = action(prefs, "pinch-out", reverse ? GESTURE_SHOW : GESTURE_RESTORE);
}

enum GestureAction gesture_action(struct Gesture g) {
	if (g.fingers < 3)
		return GESTURE_NONE;
	if (g.is_pinch && g.fingers == g.pinch && (g.scale <= 0.75 || g.scale >= 1.3))
		return g.scale < 1 ? g.inward : g.outward;
	if (!g.is_pinch && g.fingers == g.swipe) {
		if (fabs(g.dx) >= 70 && fabs(g.dx) > 1.5*fabs(g.dy))
			return g.dx < 0 ? g.left : g.right;
		if (fabs(g.dy) >= 70 && fabs(g.dy) > 1.5*fabs(g.dx))
			return g.dy < 0 ? g.up : g.down;
	}
	return GESTURE_NONE;
}

bool apply_gesture(struct Seat *seat, enum GestureAction action) {
	if (action == GESTURE_CANVAS && !canvas_grid)
		return false;
	if (static_spaces == 1 && (action == GESTURE_NEXT || action == GESTURE_PREV))
		return false;
	if (!seat || wm.locked || seat->op_window || action == GESTURE_NONE)
		return false;
	struct Output *o = pointer_output(seat);
	if (!o && seat->focused)
		o = active_on_output(seat->focused);
	if (!o)
		return false;
	if (seat->focused != o->active) {
		seat->focused = o->active;
		seat->focused_window = o->active->focused;
	}
	wm.last_seat = seat;
	if (action == GESTURE_NEXT || action == GESTURE_PREV)
		cycle_workspace(seat, action == GESTURE_NEXT ? 1 : -1);
	else if (action == GESTURE_OVERVIEW || action == GESTURE_CANVAS)
		binding_view(seat, (union Arg){.i = action == GESTURE_OVERVIEW ? VIEW_OVERVIEW : VIEW_CANVAS});
	else
		set_desktop_visible(o, action == GESTURE_SHOW);
	return true;
}

// libinput reports cumulative scale from pinch begin. Multiple updates
// can arrive before River supplies a fresh pointer position at manage time.
double pinch_zoom(struct Gesture *g, double scale) {
	double previous = g->scale;
	g->scale = scale;
	if (!canvas_grid || !g->is_pinch || g->fingers != 2 || previous <= 0 ||
	    scale <= 0 || !isfinite(scale) || !isfinite(previous) || previous == scale)
		return 0;
	return scale / previous;
}

void swipe_motion(struct Seat *seat, struct Gesture g, bool end, bool cancel) {
	if (g.is_pinch || g.swipe != g.fingers || g.fingers < 3 || !seat || wm.locked)
		return;
	struct Output *o = pointer_output(seat);
	if (!o && seat->focused)
		o = active_on_output(seat->focused);
	// A mouse can cross displays while the touchpad is still moving.
	struct Output *p;
	wl_list_for_each(p, &wm.outputs, link) {
		if (p->swipe_seat != seat || (p == o && !end))
			continue;
		p->swipe_seat = NULL;
		p->swipe_origin_x = p->swipe_x;
		p->swipe_origin_y = p->swipe_y;
		p->settle_start = -1;
	}
	if (!o || seat->op_window || seat->view.mode || cancel ||
	    (o->swipe_seat && o->swipe_seat != seat))
		return;
	if (canvas_grid) {
		// Round cumulative travel so small motions survive across events.
		if (!end && camera_allowed(seat, o))
			canvas_swipe(o->active, round(g.previous_dx) - round(g.dx),
			             round(g.previous_dy) - round(g.dy));
		return;
	}
	bool horizontal = fabs(g.dx) > fabs(g.dy);
	enum GestureAction action = horizontal ? (g.dx < 0 ? g.left : g.right) : (g.dy < 0 ? g.up : g.down);
	if (!end) {
		bool strip = scroll_mode && horizontal;
		bool workspace = action == GESTURE_NEXT || action == GESTURE_PREV;
		if (!effect("swipe") || (!scroll_mode && !workspace) ||
		    (static_spaces == 1 && !strip)) {
			if (o->swipe_seat == seat)
				reset_slide(o);
			return;
		}
		reset_slide(o);
		if (strip) {
			o->swipe_x = CLAMP(g.dx, -100, 100);
		} else {
			double delta = horizontal ? g.dx : g.dy;
			int direction = scroll_mode ? (delta < 0 ? 1 : -1) : (action == GESTURE_NEXT ? 1 : -1);
			struct Space *target = workspace_neighbor(o->active, direction);
			if (!target)
				return;
			o->slide_active = space_id(o->active);
			o->slide_peer = space_id(target);
			double progress = CLAMP(delta/300., -1., 1.);
			int sign = delta < 0 ? 1 : -1;
			o->peer_x = horizontal ? sign*o->windowed.width : 0;
			o->peer_y = horizontal ? 0 : sign*o->windowed.height;
			o->swipe_x = horizontal ? progress*o->windowed.width : 0;
			o->swipe_y = horizontal ? 0 : progress*o->windowed.height;
		}
		o->swipe_seat = seat;
	} else if (!scroll_mode) {
		apply_gesture(seat, gesture_action(g));
	} else {
		g.left = g.up = GESTURE_NEXT;
		g.right = g.down = GESTURE_PREV;
		action = gesture_action(g);
		if (action != GESTURE_NONE) {
			if (horizontal) {
				if (seat->focused != o->active) {
					seat->focused = o->active;
					seat->focused_window = o->active->focused;
				}
				binding_focus_tile(seat, (union Arg){.i = g.dx < 0 ?
				                   RIVER_WINDOW_V1_EDGES_RIGHT : RIVER_WINDOW_V1_EDGES_LEFT});
			} else {
				apply_gesture(seat, action);
			}
		}
	}
}

static void dispatch_swipe(struct Pad *pad, bool end, bool cancel) {
	const char *session = g_getenv("XDG_SESSION_ID");
	if (session && sd_session_is_active(session) <= 0)
		return;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (!g_strcmp0(seat->name, pad->seat)) {
			swipe_motion(seat, pad->gesture, end, cancel);
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
}

static void process(struct libinput_event *event) {
	struct libinput_device *device = libinput_event_get_device(event);
	struct Pad *pad = libinput_device_get_user_data(device);
	enum libinput_event_type type = libinput_event_get_type(event);
	if (type == LIBINPUT_EVENT_DEVICE_ADDED) {
		pad = g_new0(struct Pad, 1);
		pad->seat = assigned_seat(libinput_device_get_name(device));
		libinput_device_set_user_data(device, pad);
		return;
	}
	if (!pad)
		return;
	if (type == LIBINPUT_EVENT_DEVICE_REMOVED) {
		dispatch_swipe(pad, true, true);
		g_free(pad->seat);
		g_free(pad);
		return;
	}
	if (type < LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN || type > LIBINPUT_EVENT_GESTURE_PINCH_END)
		return;
	struct libinput_event_gesture *ev = libinput_event_get_gesture_event(event);
	struct Gesture *g = &pad->gesture;
	if (wm.locked) {
		g->fingers = 0;
		return;
	}
	switch (type) {
	case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
	case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
		*g = (struct Gesture){.fingers = libinput_event_gesture_get_finger_count(ev),
		                      .is_pinch = type == LIBINPUT_EVENT_GESTURE_PINCH_BEGIN, .scale = 1};
		if (g->fingers >= 3)
			configure(g);
		break;
	case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
		g->previous_dx = g->dx;
		g->previous_dy = g->dy;
		g->dx += libinput_event_gesture_get_dx(ev);
		g->dy += libinput_event_gesture_get_dy(ev);
		if (g->fingers >= 3 && g->fingers == g->swipe)
			dispatch_swipe(pad, false, false);
		break;
	case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE: {
		double factor = pinch_zoom(g, libinput_event_gesture_get_scale(ev));
		if (!factor)
			break;
		const char *session = g_getenv("XDG_SESSION_ID");
		if (session && sd_session_is_active(session) <= 0)
			break;
		struct Seat *seat;
		wl_list_for_each(seat, &wm.seats, link) {
			if (seat->view.mode != VIEW_CANVAS || g_strcmp0(seat->name, pad->seat))
				continue;
			seat->pending_zoom = (seat->pending_zoom ?: 1.) * factor;
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		break;
	}
	case LIBINPUT_EVENT_GESTURE_SWIPE_END:
		dispatch_swipe(pad, true, libinput_event_gesture_get_cancelled(ev));
		g->fingers = 0;
		break;
	case LIBINPUT_EVENT_GESTURE_PINCH_END: {
		enum GestureAction action = gesture_action(*g);
		g->fingers = 0;
		if (action == GESTURE_NONE || libinput_event_gesture_get_cancelled(ev))
			break;
		const char *session = g_getenv("XDG_SESSION_ID");
		if (session && sd_session_is_active(session) <= 0)
			break;
		struct Seat *seat;
		wl_list_for_each(seat, &wm.seats, link) {
			if (!g_strcmp0(seat->name, pad->seat) && apply_gesture(seat, action))
				river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		break;
	}
	default: break;
	}
}

void dispatch_gestures(void) {
	libinput_dispatch(input);
	struct libinput_event *event;
	while ((event = libinput_get_event(input))) {
		process(event);
		libinput_event_destroy(event);
	}
}

int init_gestures(void) {
	const char *backends = g_getenv("WLR_BACKENDS");
	if (backends && !strstr(backends, "libinput"))
		return -1;
	static const struct libinput_interface interface = {.open_restricted = open_pad, .close_restricted = close_pad};
	udev = udev_new();
	if (!udev)
		return -1;
	input = libinput_udev_create_context(&interface, NULL, udev);
	if (!input)
		return -1;
	const char *seat = g_getenv("XDG_SEAT");
	if (libinput_udev_assign_seat(input, seat ? seat : "seat0") < 0)
		return -1;
	g_autofree char *path = g_build_filename(g_get_user_config_dir(), "river", "seats.conf", NULL);
	g_autofree char *text = NULL;
	if (g_file_get_contents(path, &text, NULL, NULL))
		assignments = g_strsplit(text, "\n", -1);
	dispatch_gestures();
	return libinput_get_fd(input);
}
