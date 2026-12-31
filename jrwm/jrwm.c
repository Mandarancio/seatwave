// jrwm.c -- Main server file for JrWM

// This file is meant to have as little "interesting" logic as possible;
// instead, it should only be responsible for handling the protocol layer,
// managing memory for the core data structures, and dispatching to functions in
// other, less boilerplate-burdened files whenever it can.

// JrWM is free software: you can redistribute it and/or modify it under the
// terms of the GNU General Public License as published by the Free Software
// Foundation, either version 3 of the License, or (at your option) any later
// version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
// FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with
// this program. If not, see <https://www.gnu.org/licenses/>.
//
// Copyright 2026 Isaac Freund, 2026 Jack Conger.  All rights reserved.

#include <string.h>
#include <glib.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <poll.h>
#include <errno.h>

#include "jrwm.h"

struct WindowManager wm;
static struct wl_registry *output_registry;

struct river_window_manager_v1 *window_manager_v1;
struct river_xkb_bindings_v1 *xkb_bindings_v1;
struct river_layer_shell_v1 *layer_shell_v1;


// Utility functions for this file

// Place this Output in wm.outputs based on its x/y/width/height position
// Note that river guarantees non-overlapping Outputs
static void reorder_output(struct Output *output) {
	wl_list_remove(&output->link);
	struct Output *o;
	struct wl_list *location = &wm.outputs;
	wl_list_for_each(o, &wm.outputs, link) {
		if (o->real.x > output->real.x + output->real.width)
			break;
		if (o->real.y > output->real.y + output->real.height)
			break;
		location = &o->link;
	}
	wl_list_insert(location, &output->link);
}

// Utility functions for the rest of the binary (should be in a separate file?)

// An "idle" space has no windows and is not active on any Outputs
extern bool idle_space(struct Space *space) {
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link)
		if (w->space == space)
			return false;

	return (space->output == NULL || space->output->active != space);
}

extern bool busy_space(struct Space *space) {
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link)
		if (w->space == space)
			return true;
	return false;
}

extern bool any_space(struct Space *space) {
	return true;
}

extern struct Output *active_on_output(struct Space *space) {
	if (space->output != NULL && space->output->active == space)
		return space->output;
	return NULL;
}

extern struct Space *create_space(void) {
	struct Space *space = calloc(1, sizeof(struct Space));
	space->layout = default_layout;
	space->tiled_splitratio = tiled_splitratio;
	space->bottom_split = 0.5f;
	space->tiled_max_depth = tiled_main_size;
	return space;
}

// Listeners and event handlers for the core types

static void output_handle_removed(void *data, struct river_output_v1 *obj) {
	struct Output *output = data;

	checkpoint_outputs();
	struct Output *peer;
	wl_list_for_each(peer, &wm.outputs, link)
		if (peer->follow == output)
			peer->follow = NULL;
	if (output->pilot)
		camera_release(output->pilot);
	desktop_remove_output(output);
	if (output->display)
		wl_output_release(output->display);
	free(output->connector);
	replace_output(output);
	river_layer_shell_output_v1_destroy(output->ls);
	river_output_v1_destroy(output->obj);
	wl_list_remove(&output->link);
	free(output);
}

static void output_handle_position(void *data, struct river_output_v1 *obj, int32_t x, int32_t y) {
	struct Output *output = data;
	output->real.x = x;
	output->real.y = y;
	reorder_output(output);
}

static void output_handle_dimensions(void *data, struct river_output_v1 *obj, int32_t width, int32_t height) {
	struct Output *output = data;
	output->real.width = width;
	output->real.height = height;
	reorder_output(output);
}

static void output_handle_wl_output(void *data, struct river_output_v1 *obj, uint32_t name) {
	panel_output(data, output_registry, name);
}

const struct river_output_v1_listener river_output_listener = {
	.removed = output_handle_removed,
	.wl_output = output_handle_wl_output,
	.position = output_handle_position,
	.dimensions = output_handle_dimensions,
};

static void ls_output_handle_non_exclusive_area(void *data, struct river_layer_shell_output_v1 *river_ls_output_v1, int32_t x, int32_t y, int32_t width, int32_t height) {
	struct Output *output = data;
	output->available = (struct Rect){x, y, width, height};
}

const struct river_layer_shell_output_v1_listener ls_output_listener = {
	.non_exclusive_area = ls_output_handle_non_exclusive_area
};

static void window_handle_closed(void *data, struct river_window_v1 *obj) {
	struct Window *window = data;

	struct Window *other;
	wl_list_for_each(other, &wm.windows, link)
		if (other->canvas_anchor == window)
			other->canvas_anchor = NULL;
	if (canvas_grid && window->canvas_restore.width && !tab_neighbor(window, 1))
		canvas_maximize(window, false);
	unpair(window);
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		if (seat_window(seat) == window && window->app_id && !wm.locked) {
			g_free(seat->closed_app);
			seat->closed_app = g_strdup(window->app_id);
		}
	}
	mosaic_closed(window);
	desktop_remove_window(window);
	replace_window(window);
	river_node_v1_destroy(window->node);
	free(window->title);
	free(window->app_id);
	river_window_v1_destroy(window->obj);
	wl_list_remove(&window->link);
	free(window);
}

static void window_handle_fullscreen_requested(void *data, struct river_window_v1 *obj, struct river_output_v1 *river_output) {
	struct Window *window = data;
	window->enter_fullscreen = true;
}

static void window_handle_exit_fullscreen_requested(void *data, struct river_window_v1 *obj) {
	struct Window *window = data;
	window->exit_fullscreen = true;
}

static void window_handle_parent(void *data, struct river_window_v1 *obj, struct river_window_v1 *parent) {
	set_dialog_parent(data, parent ? river_window_v1_get_user_data(parent) : NULL);
}

static void window_handle_dimensions_hint(void *data, struct river_window_v1 *obj, int32_t min_width, int32_t min_height, int32_t max_width, int32_t max_height) {
	// Treat windows with a fixed size or windows with a very small dimension
	// as dialog/popup windows. This is necessary because not all dialogs have
	// a parent window set (see window_handle_parent).
	//
	// This logic was originally taken from the river-based kwm window manager.
	// See <https://github.com/kewuaa/kwm/blob/v0.3.0/src/kwm/window.zig#L1087-L1095>.
	struct Window *window = data;
	window->min_width = min_width;
	window->min_height = min_height;
	window->max_width = max_width;
	window->max_height = max_height;
	bool is_small = max_width > 0 && max_height > 0 &&
		max_width < 600 && max_height < 400;
	if (fixed_size(window))
		window->snap = FREE;
	if (fixed_size(window) || is_small)
		window->floating = true;
	if (window->floating && !window->layout.width)
		window->float_requested = true;
}

static void window_handle_dimensions(void *data, struct river_window_v1 *obj, int32_t width, int32_t height) {
	struct Window *window = data;
	if (window->fullscreen)
		return;
	struct Output *o = active_on_output(window->space);
	window->client_width = width;
	window->client_height = height;
	// Terminals may change their logical cell size on a scale transition.
	// Keep the top left stable and move neighbors with the changed edges.
	if (window->scale_change_until && canvas_window(window) &&
	    (width != window->layout.width || height != window->layout.height) &&
	    g_get_monotonic_time() < window->scale_change_until && !canvas_held(window)) {
		struct Rect restore = window->canvas_restore;
		canvas_resize(window, (struct Rect){window->layout.x, window->layout.y, width, height});
		window->canvas_restore = restore;
		return;
	}
	if (width < window->layout.width)
		window->layout.x += (window->layout.width - width)/2;
	if (height < window->layout.height)
		window->layout.y += (window->layout.height - height)/2;
	window->layout.width = width;
	window->layout.height = height;
	// The first dimensions event gives us the footprint needed for placement.
	if (window->float_requested && window->snap == FREE && !window->fullscreen) {
		window->preferred = window->layout;
		float_window(window);
		if (o && !canvas_grid && !mosaic && !scroll_mode && !window->dialog)
			place_floating(window, o->windowed);
		if (scroll_mode || mosaic || width != window->layout.width || height != window->layout.height)
			river_window_manager_v1_manage_dirty(window_manager_v1);
		window->float_requested = false;
		if (window->has_origin && pointer_follows_focus) {
			struct Seat *seat;
			wl_list_for_each(seat, &wm.seats, link)
				if (seat_window(seat) == window)
					seat->warp = true;
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		activity_pending(window);
		if (canvas_grid && !window->center_pending) {
			canvas_place(window, window->canvas_anchor);
			window->canvas_anchor = NULL;
			struct Seat *seat;
			wl_list_for_each(seat, &wm.seats, link)
				if (seat_window(seat) == window) {
					canvas_reveal(window);
					seat->warp = true;
				}
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
	}
}

static void window_handle_maximize_requested(void *data, struct river_window_v1 *obj) {
	struct Window *window = data;
	// A client starting maximized would bypass canvas placement.
	if (!canvas_grid || window->layout.width > 0)
		set_snap(window, MAXIMIZE);
}

static void window_handle_unmaximize_requested(void *data, struct river_window_v1 *obj) {
	struct Window *window = data;
	if (is_maximized(window))
		set_snap(window, FREE);
}

static void window_handle_app_id(void *data, struct river_window_v1 *obj, const char *app_id) {
	struct Window *w = data;
	free(w->app_id);
	w->app_id = app_id ? strdup(app_id) : NULL;
}
static void window_handle_decoration_hint(void *data, struct river_window_v1 *obj, uint32_t hint) {
	struct Window *w = data;
	w->csd = hint == RIVER_WINDOW_V1_DECORATION_HINT_ONLY_SUPPORTS_CSD ||
		 hint == RIVER_WINDOW_V1_DECORATION_HINT_PREFERS_CSD;
}
static void window_handle_identifier(void *data, struct river_window_v1 *obj, const char *identifier) {
	struct Window *w = data;
	g_strlcpy(w->identifier, identifier, sizeof w->identifier);
}
static void window_handle_minimize_requested(void *data, struct river_window_v1 *obj) { minimize_window(data); }
// Interactive pointer move/resize (Option A): map the river_seat_v1
// object to our struct Seat, then defer the op to the manage sequence.
static struct Seat *seat_for_river_seat(struct river_seat_v1 *river_seat) {
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->obj == river_seat)
			return seat;
	return NULL;
}

static void window_handle_pointer_move_requested(void *data, struct river_window_v1 *obj, struct river_seat_v1 *river_seat) {
	struct Window *window = data;
	struct Seat *seat = seat_for_river_seat(river_seat);
	if (seat != NULL)
		start_pointer_op(seat, window, 0);
}
static void window_handle_pointer_resize_requested(void *data, struct river_window_v1 *obj, struct river_seat_v1 *river_seat, uint32_t edges) {
	struct Window *window = data;
	struct Seat *seat = seat_for_river_seat(river_seat);
	if (seat != NULL)
		start_pointer_op(seat, window, edges);
}
static void window_handle_presentation_hint(void *data, struct river_window_v1 *obj, uint32_t hint) {}
static void window_handle_show_window_menu_requested(void *data, struct river_window_v1 *obj, int32_t x, int32_t y) {
	struct Window *w = data;
	window_menu(w, wm.last_seat, w->layout.x+x, w->layout.y+y);
}
static void window_handle_title(void *data, struct river_window_v1 *obj, const char *title) {
	struct Window *w = data;
	free(w->title);
	w->title = title ? strdup(title) : NULL;
}
static void window_handle_unreliable_pid(void *data, struct river_window_v1 *obj, int32_t unreliable_pid) {}

const struct river_window_v1_listener river_window_listener = {
	.closed = window_handle_closed,
	.dimensions_hint = window_handle_dimensions_hint,
	.dimensions = window_handle_dimensions,
	.app_id = window_handle_app_id,
	.title = window_handle_title,
	.parent = window_handle_parent,
	.decoration_hint = window_handle_decoration_hint,
	.pointer_move_requested = window_handle_pointer_move_requested,
	.pointer_resize_requested = window_handle_pointer_resize_requested,
	.show_window_menu_requested = window_handle_show_window_menu_requested,
	.maximize_requested = window_handle_maximize_requested,
	.unmaximize_requested = window_handle_unmaximize_requested,
	.fullscreen_requested = window_handle_fullscreen_requested,
	.exit_fullscreen_requested = window_handle_exit_fullscreen_requested,
	.minimize_requested = window_handle_minimize_requested,
	.unreliable_pid = window_handle_unreliable_pid,
	.presentation_hint = window_handle_presentation_hint,
	.identifier = window_handle_identifier,
};

static void seat_handle_removed(void *data, struct river_seat_v1 *obj) {
	struct Seat *seat = data;

	camera_release(seat);
	history_clear(seat);
	desktop_remove_seat(seat);
	remove_xkb_bindings(seat);
	destroy_pointer_bindings(seat);
	river_layer_shell_seat_v1_destroy(seat->ls);
	river_seat_v1_destroy(seat->obj);
	wl_list_remove(&seat->link);
	free(seat);
}

static void seat_handle_window_interaction(void *data, struct river_seat_v1 *obj, struct river_window_v1 *river_window) {
	struct Seat *seat = data;
	struct Window *window = river_window_v1_get_user_data(river_window);
	// A decoration press also generates a River window_interaction.
	if (!window->minimized && !window->tab_hidden && active_on_output(window->space)) {
		seat->reclaim_focus = true;
		seat_focus_window(seat, window);
		seat->warp = false;
	}
	struct Output *o = active_on_output(window->space);
	if (o && !seat->hover && (o->menu_window || o->menu_seat == seat)) {
		o->menu_open = false;
		o->menu_window = NULL;
		o->power_menu = false;
	}
}

static void seat_handle_pointer_enter(void *data, struct river_seat_v1 *obj, struct river_window_v1 *river_window) {
	struct Seat *seat = data;
	seat->entered = river_window_v1_get_user_data(river_window);
}

static void seat_handle_pointer_position(void *data, struct river_seat_v1 *obj, int32_t x, int32_t y) {
	struct Seat *seat = data;
	seat->pointer_x = x;
	seat->pointer_y = y;
	if (!focus_follows_pointer)
		return;
	seat->moved = true;

	struct Output *o, *output = NULL;
	wl_list_for_each(o, &wm.outputs, link) {
		if (o->real.x <= x && o->real.x + o->real.width > x &&
				o->real.y <= y && o->real.y + o->real.height > y) {
			output = o;
			break;
		}
	}
	if (output != NULL) {
		seat->focused = output->active;
		seat->focused_window = output->active->focused;
	}
}

static void seat_handle_op_delta(void *data, struct river_seat_v1 *obj, int32_t dx, int32_t dy) {
	update_pointer_op(data, dx, dy);
}
static void seat_handle_op_release(void *data, struct river_seat_v1 *obj) {
	finish_pointer_op(data);
}
static void seat_handle_pointer_leave(void *data, struct river_seat_v1 *obj) {
	struct Seat *seat = data;
	seat->entered = NULL;
}
static void seat_handle_shell_surface_interaction(void *data, struct river_seat_v1 *obj, struct river_shell_surface_v1 *river_shell_surface) {}
static void seat_handle_wl_seat(void *data, struct river_seat_v1 *obj, uint32_t id) { desktop_seat(data, id); }

const struct river_seat_v1_listener river_seat_listener = {
	.removed = seat_handle_removed,
	.wl_seat = seat_handle_wl_seat,
	.pointer_enter = seat_handle_pointer_enter,
	.pointer_leave = seat_handle_pointer_leave,
	.window_interaction = seat_handle_window_interaction,
	.shell_surface_interaction = seat_handle_shell_surface_interaction,
	.op_delta = seat_handle_op_delta,
	.op_release = seat_handle_op_release,
	.pointer_position = seat_handle_pointer_position,
};

// --- Mod+drag pointer bindings (river_pointer_binding_v1) ---
//
// A pointer binding press starts an interactive move/resize on the window
// under the pointer. The binding is triggered by holding the modifier while
// pressing the button; while the binding is active the compositor suppresses
// normal pointer delivery to the window, so the WM fully controls the
// interaction via the river_seat_v1 op API (op_start_pointer/op_delta/op_end).

// Compute the resize edges for a window given the pointer position. Returns
// a RIVER_WINDOW_V1_EDGES_* bitmask; 0 if the pointer is not near a border.
static uint32_t resize_edges_for(struct Seat *seat, struct Window *window) {
	struct Rect r = window->layout;
	int32_t x = seat->pointer_x, y = seat->pointer_y;
	uint32_t edges = 0;
	// Border tolerance in pixels for grabbing an edge/corner.
	const int32_t tol = 6;
	if (x <= r.x + tol) edges |= RIVER_WINDOW_V1_EDGES_LEFT;
	if (x >= r.x + r.width - tol) edges |= RIVER_WINDOW_V1_EDGES_RIGHT;
	if (y <= r.y + tol) edges |= RIVER_WINDOW_V1_EDGES_TOP;
	if (y >= r.y + r.height - tol) edges |= RIVER_WINDOW_V1_EDGES_BOTTOM;
	return edges;
}

static void pointer_binding_handle_pressed(void *data, struct river_pointer_binding_v1 *obj) {
	struct Seat *seat = data;
	if (seat->view.mode || wm.locked)
		return;
	if (obj == seat->detach_binding) {
		struct Window *tab = seat->detach_target;
		if (!tab || seat->op_window)
			return;
		// Grab the visible client until motion distinguishes a drag from a click.
		struct Window *front = tab;
		while (front && front->tab_hidden) {
			front = tab_neighbor(front, 1);
			if (front == tab)
				return;
		}
		start_pointer_op(seat, front, 0);
		if (seat->op_window) {
			seat->op_workspace = true;
			if (seat->detach_tab_target)
				seat->op_detach = tab;
		}
		return;
	}
	// The window under the pointer is the target. seat->entered is tracked on
	// pointer_enter (focus_follows_pointer); fall back to the focused window.
	struct Window *window = seat->entered;
	if (window == NULL)
		window = seat_window(seat);
	if (window == NULL)
		return;
	uint32_t edges = 0;
	if (obj == seat->resize_binding) {
		// Resize only when the pointer grabs a border/corner; otherwise
		// (edges == 0) river would treat it as a move, which is not what
		// a right-button resize should do.
		edges = resize_edges_for(seat, window);
		if (edges == 0)
			return;
	}
	start_pointer_op(seat, window, edges);
}
static void pointer_binding_handle_released(void *data, struct river_pointer_binding_v1 *obj) {
	// The op_end request is issued from the manage sequence (manage_seat_focus)
	// once op_release has been seen; nothing to do here.
}

static const struct river_pointer_binding_v1_listener pointer_binding_listener = {
	.pressed = pointer_binding_handle_pressed,
	.released = pointer_binding_handle_released,
};

// Create the move/resize pointer bindings for a seat. enable is a
// manage-sequence request, so it is deferred: set pb_enable_pending and let
// manage_pointer_bindings issue it during the next manage sequence.
extern void init_pointer_bindings(struct Seat *seat) {
	// super (mod4) + left button = move; super + right button = resize.
	seat->move_binding = river_seat_v1_get_pointer_binding(
			seat->obj, BTN_LEFT, RIVER_SEAT_V1_MODIFIERS_MOD4);
	seat->resize_binding = river_seat_v1_get_pointer_binding(
			seat->obj, BTN_RIGHT, RIVER_SEAT_V1_MODIFIERS_MOD4);
	seat->detach_binding = river_seat_v1_get_pointer_binding(
			seat->obj, BTN_LEFT, RIVER_SEAT_V1_MODIFIERS_CTRL);
	river_pointer_binding_v1_add_listener(seat->detach_binding, &pointer_binding_listener, seat);
	river_pointer_binding_v1_add_listener(seat->move_binding, &pointer_binding_listener, seat);
	river_pointer_binding_v1_add_listener(seat->resize_binding, &pointer_binding_listener, seat);
	seat->pb_enable_pending = true;
}

// Keep Ctrl+click available to applications outside this seat's title bar.
extern void manage_pointer_bindings(struct Seat *seat) {
	// River sends wl_pointer.leave before the binding press. Remember the
	// tab under the pointer when the binding was enabled for this seat.
	seat->detach_target = wm.locked || seat->view.mode ? NULL : hovered_tab(seat);
	seat->detach_tab_target = seat->detach_target != NULL;
	if (!seat->detach_target && !wm.locked && !seat->view.mode &&
	    !canvas_grid && !scroll_mode && !mosaic && static_spaces > 1)
		seat->detach_target = hovered_title(seat);
	bool enable = seat->detach_target != NULL;
	if (enable != seat->detach_enabled) {
		if (enable)
			river_pointer_binding_v1_enable(seat->detach_binding);
		else
			river_pointer_binding_v1_disable(seat->detach_binding);
		seat->detach_enabled = enable;
	}
	if (!seat->pb_enable_pending)
		return;
	river_pointer_binding_v1_enable(seat->move_binding);
	river_pointer_binding_v1_enable(seat->resize_binding);
	seat->pb_enable_pending = false;
}

extern void destroy_pointer_bindings(struct Seat *seat) {
	if (seat->detach_binding) {
		river_pointer_binding_v1_destroy(seat->detach_binding);
		seat->detach_binding = NULL;
		seat->detach_enabled = false;
	}
	if (seat->move_binding != NULL) {
		river_pointer_binding_v1_destroy(seat->move_binding);
		seat->move_binding = NULL;
	}
	if (seat->resize_binding != NULL) {
		river_pointer_binding_v1_destroy(seat->resize_binding);
		seat->resize_binding = NULL;
	}
}

static void ls_seat_handle_focus_exclusive(void *data, struct river_layer_shell_seat_v1 *ls_seat) {
	struct Seat *seat = data;
	seat->ls_focused = true;
}
static void ls_seat_handle_focus_non_exclusive(void *data, struct river_layer_shell_seat_v1 *ls_seat) {
	struct Seat *seat = data;
	seat->ls_focused = true;
}
static void ls_seat_handle_focus_none(void *data, struct river_layer_shell_seat_v1 *ls_seat) {
	struct Seat *seat = data;
	seat->ls_focused = false;
}

struct river_layer_shell_seat_v1_listener ls_seat_listener = {
	.focus_exclusive = ls_seat_handle_focus_exclusive,
	.focus_non_exclusive = ls_seat_handle_focus_non_exclusive,
	.focus_none = ls_seat_handle_focus_none,
};


// WM event handlers and core type creation routines.

static void wm_handle_output(void *data, struct river_window_manager_v1 *obj, struct river_output_v1 *river_output) {
	struct Output *output = calloc(1, sizeof(struct Output));
	output->obj = river_output;
	output->ls = river_layer_shell_v1_get_output(layer_shell_v1, output->obj);

	place_output(output);
	river_output_v1_add_listener(output->obj, &river_output_listener, output);
	river_layer_shell_output_v1_add_listener(output->ls, &ls_output_listener, output);
	wl_list_insert(&wm.outputs, &output->link);
}

static void wm_handle_seat(void *data, struct river_window_manager_v1 *obj, struct river_seat_v1 *river_seat) {
	struct Seat *seat = calloc(1, sizeof(struct Seat));
	seat->obj = river_seat;
	seat->ls = river_layer_shell_v1_get_seat(layer_shell_v1, seat->obj);

	wl_list_init(&seat->xkb_bindings);
	init_xkb_bindings(seat);
	init_pointer_bindings(seat);

	seat->index = -1;
	place_seat(seat);
	river_seat_v1_add_listener(seat->obj, &river_seat_listener, seat);
	river_layer_shell_seat_v1_add_listener(seat->ls, &ls_seat_listener, seat);
	wl_list_insert(&wm.seats, &seat->link);
}

static void wm_handle_window(void *data, struct river_window_manager_v1 *obj, struct river_window_v1 *river_window) {
	struct Window *window = calloc(1, sizeof(struct Window));
	window->obj = river_window;
	window->node = river_window_v1_get_node(window->obj);
	window->set_capabilities = true;
	window->reveal_start = -1;

	place_window(window);
	river_window_v1_add_listener(window->obj, &river_window_listener, window);

	// Canvas placement also waits for the initial client dimensions.
	if (canvas_grid || mosaic || scroll_mode || default_floating) {
		window->floating = true;
		window->float_requested = true;
	}

	wl_list_insert(&wm.windows, &window->link);
}

// Even without workspace switching, each display needs its own active space.
void reconcile_workspaces(void) {
	int count = wl_list_length(&wm.spaces);
	int target = MAX(static_spaces, wl_list_length(&wm.outputs));
	while (count < target) {
		struct Space *space = create_space();
		wl_list_insert(wm.spaces.prev, &space->link);
		count++;
	}
	while (count > target) {
		struct Space *old = wl_container_of(wm.spaces.prev, old, link);
		struct Output *output = active_on_output(old);
		struct Space *dest = old->output ? old->output->active : NULL;
		if (output) {
			// There are more spaces than outputs, so an inactive one exists.
			wl_list_for_each(dest, &wm.spaces, link)
				if (!active_on_output(dest))
					break;
			dest->output = output;
			output->active = dest;
		} else if (!dest) {
			dest = wl_container_of(wm.spaces.next, dest, link);
		}
		struct Window *w;
		wl_list_for_each(w, &wm.windows, link)
			if (w->space == old)
				w->space = dest;
		if (!dest->focused || (output && old->focused))
			dest->focused = old->focused;
		struct Seat *seat;
		wl_list_for_each(seat, &wm.seats, link)
			if (seat->focused == old)
				seat->focused = dest;
		wl_list_remove(&old->link);
		free(old);
		count--;
	}
}

static void wm_handle_manage_start(void *data, struct river_window_manager_v1 *obj) {
	static int previous_count, previous_grid;
	// River may report pointer_position after the window event in this
	// same batch. Read it before focus warping or initial sizing.
	struct Seat *owner;
	wl_list_for_each(owner, &wm.seats, link) {
		struct Window *w = owner->focused_window;
		if (!w || !w->origin_pending)
			continue;
		w->origin_pending = false;
		struct Space *before = w->space;
		placement_origin(w, owner);
		if (before != w->space) {
			if (before->focused == w)
				before->focused = NULL;
			owner->focused = w->space;
			w->space->focused = w;
		}
	}
	scroll_leave();
	mosaic_leave();
	canvas_sync(previous_grid);
	if (!canvas_grid && !mosaic)
		reconcile_workspaces();
	struct Output *output;
	wl_list_for_each(output, &wm.outputs, link)
		canvas_viewport(output);
	wl_list_for_each(output, &wm.outputs, link)
		panel_layout(output);

	struct Seat *op;
	wl_list_for_each(op, &wm.seats, link)
		manage_pointer_op(op);
	wl_list_for_each(op, &wm.seats, link) {
		if (op->pending_zoom)
			canvas_pinch_map(op, op->pending_zoom);
		op->pending_zoom = 0;
	}

	struct Window *window;
	wl_list_for_each(window, &wm.windows, link) {
		if (scroll_mode && window->group)
			leave_group(window);
		if ((window->group || window->stack_id) && mosaic)
			unpair(window);
		activity_pending(window);
		manage_window_deferred(window);
	}

	arrange_tabs();
	mosaic_manage();
	if (previous_count != static_spaces || previous_grid != canvas_grid) {
		struct Seat *seat;
		wl_list_for_each(seat, &wm.seats, link) {
			remove_xkb_bindings(seat);
			init_xkb_bindings(seat);
		}
		previous_count = static_spaces;
		previous_grid = canvas_grid;
	}
	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link)
		manage_space(space);

	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		manage_xkb_bindings(seat);
		manage_pointer_bindings(seat);
		manage_seat_focus(seat);
	}
	river_window_manager_v1_manage_finish(window_manager_v1);
}

static void wm_handle_render_start(void *data, struct river_window_manager_v1 *window_manager_v1) {
	int64_t now = animation_frame();
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (canvas_edge_pan(seat, now))
			schedule_frame();
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		step_slide(o);
	}
	struct Window *window;
	// All dimensions events for this frame have now arrived.
	wl_list_for_each(window, &wm.windows, link) {
		if (window->center_pending) {
			center_dialog(window);
			if (!window->center_pending)
				river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		river_window_v1_hide(window->obj);
	}

	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link)
		render_space(space);

	canvas_publish();
	desktop_render();
	preview_end();
	river_window_manager_v1_render_finish(window_manager_v1);
}

static void wm_handle_finished(void *data, struct river_window_manager_v1 *obj) {
	river_window_manager_v1_destroy(window_manager_v1);
	exit(0);
}

static void wm_handle_unavailable(void *data, struct river_window_manager_v1 *obj) {
	fprintf(stderr, "window management unavailable (is a WM already running?)\n");
	// river_window_manager_v1_destroy(obj); ?
	exit(1);
}

static void wm_handle_session_locked(void *data, struct river_window_manager_v1 *obj) {
	wm.locked = true;
	preview_end();
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		camera_release(seat);
		lock_xkb_bindings(seat);
	}
}

static void wm_handle_session_unlocked(void *data, struct river_window_manager_v1 *obj) {
	wm.locked = false;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		unlock_xkb_bindings(seat);
}

static const struct river_window_manager_v1_listener wm_listener = {
	.unavailable = wm_handle_unavailable,
	.finished = wm_handle_finished,
	.manage_start = wm_handle_manage_start,
	.render_start = wm_handle_render_start,
	.session_locked = wm_handle_session_locked,
	.session_unlocked = wm_handle_session_unlocked,
	.window = wm_handle_window,
	.output = wm_handle_output,
	.seat = wm_handle_seat,
};

static void wm_init(void) {
	unsetenv("WAYLAND_DEBUG");
	struct sigaction sa;

	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_NOCLDSTOP | SA_NOCLDWAIT;
	sa.sa_handler = SIG_IGN;
	sigaction(SIGCHLD, &sa, NULL);

	// Trick from dwm: clean up any inherited zombie children
	while (waitpid(-1, NULL, WNOHANG) > 0);

	wl_list_init(&wm.outputs);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.spaces);

	reconcile_workspaces();
}


// Global gunk

static void handle_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
	desktop_global(registry, name, interface, version);
	preview_global(registry, name, interface);
	if (strcmp(interface, river_window_manager_v1_interface.name) == 0 && version >= 4) {
		window_manager_v1 = wl_registry_bind(registry, name, &river_window_manager_v1_interface, 4);
	} else if (strcmp(interface, river_xkb_bindings_v1_interface.name) == 0) {
		xkb_bindings_v1 = wl_registry_bind(registry, name, &river_xkb_bindings_v1_interface, 1);
	} else if (strcmp(interface, river_layer_shell_v1_interface.name) == 0) {
		layer_shell_v1 = wl_registry_bind(registry, name, &river_layer_shell_v1_interface, 1);
	}
}

static void handle_global_remove(void *data, struct wl_registry *registry, uint32_t name) {}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove,
};

int main(int argc, char **argv) {
	if (argc == 2 && !strcmp(argv[1], "--default-config")) {
		print_defaults();
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "--check-config"))
		return read_keyconfig(argv[2], false) ? 0 : 1;
	if (argc != 1) {
		fprintf(stderr, "Usage: jrwm [--default-config | --check-config FILE]\n");
		return 1;
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (display == NULL) {
		fprintf(stderr, "failed to connect to Wayland server\n");
		return 1;
	}

	struct wl_registry *registry = wl_display_get_registry(display);
	output_registry = registry;
	wl_registry_add_listener(registry, &registry_listener, NULL);
	if (wl_display_roundtrip(display) < 0) {
		fprintf(stderr, "roundtrip failed\n");
		return 1;
	}

	if (!desktop_ready() || window_manager_v1 == NULL || xkb_bindings_v1 == NULL || layer_shell_v1 == NULL) {
		fprintf(stderr, "required protocol not supported by the server\n");
		return 1;
	}

	wm_init();
	river_window_manager_v1_add_listener(window_manager_v1, &wm_listener, NULL);

	struct pollfd fds[] = {
		{.fd = wl_display_get_fd(display)},
		{.fd = panel_watch(), .events = POLLIN},
		{.fd = watch_keyconfig(), .events = POLLIN},
		{.fd = init_gestures(), .events = POLLIN},
	};
	panel_read();
	while (true) {
		if (wl_display_dispatch_pending(display) < 0)
			return 1;
		fds[0].events = POLLIN;
		if (wl_display_flush(display) < 0) {
			if (errno != EAGAIN)
				return 1;
			fds[0].events |= POLLOUT;
		}
		if (poll(fds, sizeof fds / sizeof *fds, preview_timeout(animation_timeout())) < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}
		animation_tick();
		preview_tick();
		if (fds[3].revents & POLLIN)
			dispatch_gestures();
		if (fds[2].revents & POLLIN)
			reload_keyconfig(fds[2].fd);
		if (fds[1].revents & POLLIN) {
			char events[4096];
			while (read(fds[1].fd, events, sizeof events) > 0) {}
			panel_read();
			river_window_manager_v1_manage_dirty(window_manager_v1);
		}
		if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) && wl_display_dispatch(display) < 0)
			return 1;
	}
}
