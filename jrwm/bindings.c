// bindings.c -- Key bindings in JrWM and the actions they trigger

// This file is responsible for key bindings and performing actions based on
// those key bindings, including configuring the programs which are spawned.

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

#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <xkbcommon/xkbcommon.h>

#include <glib.h>
#include "jrwm.h"


// Types

enum BindingManageAction {
	BINDING_MANAGE_NONE,
	BINDING_MANAGE_ENABLE,
	BINDING_MANAGE_DISABLE
};

struct XkbBinding {
	struct wl_list link; // Seat.xkb_bindings
	struct river_xkb_binding_v1 *obj;
	struct Seat *seat;

	void (*dispatch)(struct Seat *, union Arg);
	union Arg arg;
	enum BindingManageAction manage;  // What to do on next window_manage
};


// Utility functions for bindings

static void activate_space(struct Seat *seat, struct Space *space) {
	if (static_spaces == 1 || space == NULL)
		return;

	// If the Space isn't already active on any Output, yank it here
	if (active_on_output(space) == NULL)
		space->output = seat->focused->output;

	if (!space->output)
		return;
	if (space->output->active != space) {
		struct Space *tmp = space->output->active;
		struct Seat *other;
		wl_list_for_each(other, &wm.seats, link) {
			if (other->focused == tmp) {
				other->focused = space;
				other->focused_window = NULL;
			}
		}
		struct Output *o = space->output;
		int direction = 1;
		struct Space *candidate;
		wl_list_for_each(candidate, &wm.spaces, link) {
			if (candidate == tmp || candidate == space) {
				direction = candidate == tmp ? 1 : -1;
				break;
			}
		}
		// Swapping the two pages changes their reference point, never
		// their painted position. This also handles a rapid reversal.
		int x = scroll_mode ? 0 : direction*o->windowed.width;
		int y = scroll_mode ? direction*o->windowed.height : 0;
		if (o->slide_peer == space_id(space) && o->slide_active == space_id(tmp)) {
			x = o->peer_x;
			y = o->peer_y;
		} else {
			reset_slide(o);
		}
		o->slide_active = space_id(space);
		o->slide_peer = space_id(tmp);
		o->peer_x = -x;
		o->peer_y = -y;
		o->swipe_origin_x = o->swipe_x += x;
		o->swipe_origin_y = o->swipe_y += y;
		o->swipe_seat = NULL;
		o->settle_start = -1;
		space->output->active = space;
	}
	seat->focused = space;
	seat->focused_window = space->focused;
	seat->warp = true;
	if (space->focused)
		record_focus(seat, space->focused);
}

void focus_from_overview(struct Seat *seat, struct Window *w) {
	if (!w || wm.locked)
		return;
	if (!active_on_output(w->space))
		activate_space(seat, w->space);
	if (active_on_output(w->space)) {
		seat_focus_window(seat, w);
		seat->warp = true;
	}
}

static void move_to_space(struct Window *window, struct Space *space) {
	if (static_spaces == 1 || !window || !space || window->space == space)
		return;

	unpair(window);
	window->mosaic_home = NULL;
	replace_window(window);
	window->space = space;
	if (scroll_mode)
		scroll_insert(window, space->focused);
	space->focused = window;
}

static struct Window *next_window(struct Window *window, struct wl_list *list) {
	if (window == NULL)
		return NULL;
	if (list == NULL)
		list = &wm.windows;

	struct Window *w;
	wl_list_for_each(w, list, link)
		if (w->space == window->space && !w->minimized)
			return w;
	return NULL;
}

static struct Window *prev_window(struct Window *window, struct wl_list *list) {
	if (window == NULL)
		return NULL;
	if (list == NULL)
		list = &wm.windows;

	struct Window *w;
	wl_list_for_each_reverse(w, list, link)
		if (w->space == window->space && !w->minimized)
			return w;
	return NULL;
}

static struct Space *nth_space(int n) {
	if (n > static_spaces)
		return NULL;
	int i = 0;
	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link)
		if ((++i) == n)
			return space;
	return NULL;
}

bool overview_reorder(int from, int to) {
	// Mosaic owns the last slot and keeps it available for new windows.
	int last = static_spaces - (mosaic ? 1 : 0);
	if (canvas_grid || from == to || from > last || to > last)
		return false;
	struct Space *source = nth_space(from), *dest = nth_space(to);
	if (!source || !dest)
		return false;
	wl_list_remove(&source->link);
	wl_list_insert(from < to ? &dest->link : dest->link.prev, &source->link);
	return true;
}

bool overview_move(struct Seat *seat, struct Window *w, int number) {
	struct Space *dest = nth_space(number);
	if (canvas_grid || static_spaces <= 1 || !dest || !w || !w->space || w->space == dest)
		return false;
	struct Seat *other;
	wl_list_for_each(other, &wm.seats, link)
		if (other->op_window == w || (other != seat &&
		    (other->view.drag == w || other->focused_window == w)))
			return false;

	// Preserve the destination's keyboard focus and the window's local position.
	struct Window *focused = dest->focused;
	struct Output *from = w->space->output, *to = dest->output;
	if (from && to && w->floating && w->snap == FREE) {
		w->layout.x += to->windowed.x - from->windowed.x;
		w->layout.y += to->windowed.y - from->windowed.y;
	}
	w->exit_fullscreen = w->fullscreen || w->fake_fullscreen;
	move_to_space(w, dest);
	if (focused || w->minimized)
		dest->focused = focused;
	return true;
}

static struct Space *next_space(struct Space *space, bool (*filter)(struct Space *)) {
	struct Space *target;
	wl_list_for_each(target, &space->link, link) {
		if (&target->link == &wm.spaces)
			continue;
		if (filter(target))
			return target;
	}
	return NULL;
}

static struct Space *prev_space(struct Space *space, bool (*filter)(struct Space *)) {
	struct Space *target;
	wl_list_for_each_reverse(target, &space->link, link) {
		if (&target->link == &wm.spaces)
			continue;
		if (filter(target))
			return target;
	}
	return NULL;
}

static void change_split_ratio(struct Space *space, float change) {
	float target = space->tiled_splitratio + change;
	if (target < 0.1 || target > 0.9)
		return;
	space->tiled_splitratio = target;
}

static void change_main_depth(struct Space *space, int change) {
	// Allow the main stack depth to be set to zero, in which
	// case all windows in the space will be stacked horizontally.
	//
	// This matches the behavior of dwm.
	space->tiled_max_depth = MAX(space->tiled_max_depth + change, 0);
}


// Binding function definitions
// None of these functions run during a manage or render sequence

extern void binding_spawn(struct Seat *seat, union Arg arg) {
	struct sigaction sa;
	if (fork() == 0) {
		setsid();

		sigemptyset(&sa.sa_mask);
		sa.sa_flags = 0;
		sa.sa_handler = SIG_DFL;
		sigaction(SIGCHLD, &sa, NULL);

		execvp((const char *)arg.v[0], (char *const *)arg.v);
		exit(12);  // Just in case
	}
}

extern void binding_exit(struct Seat *seat, union Arg arg) {
	river_window_manager_v1_exit_session(window_manager_v1);
}

extern void binding_close(struct Seat *seat, union Arg arg) {
	if (seat_window(seat) != NULL)
		seat_window(seat)->close = true;
}

extern void binding_toggle_fake_fullscreen(struct Seat *seat, union Arg arg) {
	struct Window *window = seat_window(seat);
	if (window == NULL)
		return;
	if (window->fake_fullscreen)
		window->exit_fullscreen = true;
	else
		window->enter_fake_fullscreen = true;
}

extern void binding_toggle_fullscreen(struct Seat *seat, union Arg arg) {
	struct Window *window = seat_window(seat);
	if (window == NULL)
	return;
	if (window->fullscreen)
		window->exit_fullscreen = true;
	else
		window->enter_fullscreen = true;
}

extern void binding_toggle_monocle(struct Seat *seat, union Arg arg) {
	struct Space *space = seat->focused;
	if (space->layout != monocle_layout)
		space->layout = monocle_layout;
	else
		space->layout = default_layout;
}

extern void binding_snap(struct Seat *seat, union Arg arg) {
	struct Window *w = seat_window(seat);
	if (!w)
		return;
	enum Snap target = arg.i;
	if (target == MAXIMIZE && w->snap == MAXIMIZE)
		target = FREE;
	set_snap(w, target);
	seat->warp = true;
}

extern void binding_toggle_floating(struct Seat *seat, union Arg arg) {
	struct Window *w = seat_window(seat);
	if (w) {
		toggle_tile(w);
		seat->warp = true;
	}
}

extern void binding_change_split_ratio(struct Seat *seat, union Arg arg) {
	change_split_ratio(seat->focused, arg.f);
}

extern void binding_change_main_depth(struct Seat *seat, union Arg arg) {
	change_main_depth(seat->focused, arg.i);
}

static struct Rect focus_bounds(struct Window *w) {
	// A maximized canvas client still occupies its original place on the map.
	if (canvas_grid && w->snap == MAXIMIZE && w->restore.width > 0)
		return w->restore;
	if (!canvas_grid && !w->floating && w->space->layout == tiled_layout && w->tile.width > 0)
		return w->tile;
	return w->layout;
}

static void focus_nearest(struct Seat *seat, int edge) {
	struct Window *from = seat_window(seat), *other, *best = NULL;
	struct Output *o = active_on_output(seat->focused);
	if (!o)
		return;
	struct Rect a = from ? focus_bounds(from) : o->windowed;
	bool horizontal = edge == RIVER_WINDOW_V1_EDGES_LEFT || edge == RIVER_WINDOW_V1_EDGES_RIGHT;
	int64_t closest = G_MAXINT64;
	wl_list_for_each(other, &wm.windows, link) {
		if (other->tab_hidden || other == from || other->space != seat->focused || other->minimized ||
		    other->fullscreen || other->float_requested)
			continue;
		struct Rect b = focus_bounds(other);
		if (b.width <= 0 || b.height <= 0)
			continue;
		int64_t dx = b.x + b.width/2 - a.x - a.width/2;
		int64_t dy = b.y + b.height/2 - a.y - a.height/2;
		int64_t ahead = horizontal ? dx : dy, across = horizontal ? dy : dx;
		if (edge == RIVER_WINDOW_V1_EDGES_LEFT || edge == RIVER_WINDOW_V1_EDGES_TOP)
			ahead = -ahead;
		// Different client sizes can shift centres even within the same column.
		int span = horizontal ? a.width+b.width : a.height+b.height;
		if (ahead <= 0 || (canvas_grid && from && 2*ahead < span))
			continue;
		int64_t score = ahead*ahead + 4*across*across;
		if (score < closest) {
			closest = score;
			best = other;
		}
	}
	if (best)
		seat_focus_window(seat, best);
}

// Preserve shared-edge navigation within a tiled layout. Otherwise use
// window centres so partially overlapping windows can also receive focus.
void binding_focus_tile(struct Seat *seat, union Arg arg) {
	struct Window *from = seat_window(seat), *w, *best = NULL;
	if (!seat->focused || (from && from->fullscreen))
		return;
	if (scroll_mode && (arg.i == RIVER_WINDOW_V1_EDGES_TOP || arg.i == RIVER_WINDOW_V1_EDGES_BOTTOM)) {
		if (static_spaces > 1)
			cycle_workspace(seat, arg.i == RIVER_WINDOW_V1_EDGES_TOP ? -1 : 1);
		return;
	}
	if (canvas_grid || !from || from->floating || from->space->layout != tiled_layout) {
		focus_nearest(seat, arg.i);
		return;
	}
	struct Rect a = from->tile;
	bool horizontal = arg.i == RIVER_WINDOW_V1_EDGES_LEFT || arg.i == RIVER_WINDOW_V1_EDGES_RIGHT;
	int best_gap = 0, best_span = 0;
	wl_list_for_each(w, &wm.windows, link) {
		if (w == from || w->tab_hidden || w->space != from->space || w->floating || w->minimized || w->fullscreen)
			continue;
		struct Rect b = w->tile;
		int gap;
		switch (arg.i) {
		case RIVER_WINDOW_V1_EDGES_TOP:    gap = a.y - b.y - b.height; break;
		case RIVER_WINDOW_V1_EDGES_BOTTOM: gap = b.y - a.y - a.height; break;
		case RIVER_WINDOW_V1_EDGES_LEFT:   gap = a.x - b.x - b.width; break;
		default:                           gap = b.x - a.x - a.width; break;
		}
		int span = horizontal ? MIN(a.y+a.height, b.y+b.height) - MAX(a.y, b.y)
		                      : MIN(a.x+a.width, b.x+b.width) - MAX(a.x, b.x);
		if (gap < 0 || span <= 0)
			continue;
		if (!best || gap < best_gap || (gap == best_gap && span > best_span)) {
			best = w;
			best_gap = gap;
			best_span = span;
		}
	}
	if (best)
		seat_focus_window(seat, best);
	else
		focus_nearest(seat, arg.i);
}

extern void binding_focus_next(struct Seat *seat, union Arg arg) {
	struct Window *window = next_window(seat_window(seat), NULL);
	if (window == NULL)
		return;
	seat_focus_window(seat, window);
	seat->warp = true;
}

extern void binding_focus_prev(struct Seat *seat, union Arg arg) {
	struct Window *window = prev_window(seat_window(seat), NULL);
	if (window == NULL)
		return;
	seat_focus_window(seat, window);
	seat->warp = true;
}

extern void binding_move_next(struct Seat *seat, union Arg arg) {
	struct Window *window = seat_window(seat);
	struct Window *target = next_window(window, NULL);
	if (window == NULL || target == NULL)
		return;

	bool to_first = (target == next_window(window, &wm.windows));
	wl_list_remove(&window->link);
	if (to_first)
		wl_list_insert(&wm.windows, &window->link);
	else
		wl_list_insert(&target->link, &window->link);
	seat->warp = true;
}

extern void binding_move_prev(struct Seat *seat, union Arg arg) {
	struct Window *window = seat_window(seat);
	struct Window *target = prev_window(window, NULL);
	if (window == NULL || target == NULL)
		return;

	bool to_last = (target == prev_window(window, &wm.windows));
	wl_list_remove(&window->link);
	if (to_last)
		wl_list_insert(wm.windows.prev, &window->link);
	else
		wl_list_insert(target->link.prev, &window->link);
	seat->warp = true;
}

extern void binding_activate_space(struct Seat *seat, union Arg arg) {
	activate_space(seat, nth_space(arg.i));
}

// A panel cycles its own output. Skip workspaces visible on other displays.
static bool hidden_space(struct Space *space) {
	return !active_on_output(space);
}

struct Space *workspace_neighbor(struct Space *space, int direction) {
	return direction < 0 ? prev_space(space, hidden_space) : next_space(space, hidden_space);
}

void cycle_workspace(struct Seat *seat, int direction) {
	struct Space *target = workspace_neighbor(seat->focused, direction);
	struct Output *o = active_on_output(seat->focused);
	if (target && o && !o->slide_peer) {
		o->slide_active = space_id(o->active);
		o->slide_peer = space_id(target);
		o->peer_x = scroll_mode ? 0 : direction*o->windowed.width;
		o->peer_y = scroll_mode ? direction*o->windowed.height : 0;
	}
	activate_space(seat, target);
}

extern void binding_activate_next_busy_space(struct Seat *seat, union Arg arg) {
	activate_space(seat, next_space(seat->focused, busy_space));
}

extern void binding_activate_next_idle_space(struct Seat *seat, union Arg arg) {
	struct Space *space = next_space(seat->focused, idle_space);
	activate_space(seat, space);
}

extern void binding_activate_next_space(struct Seat *seat, union Arg arg) {
	activate_space(seat, next_space(seat->focused, any_space));
}

extern void binding_activate_prev_busy_space(struct Seat *seat, union Arg arg) {
	activate_space(seat, prev_space(seat->focused, busy_space));
}

extern void binding_activate_prev_idle_space(struct Seat *seat, union Arg arg) {
	struct Space *space = prev_space(seat->focused, idle_space);
	activate_space(seat, space);
}

extern void binding_activate_prev_space(struct Seat *seat, union Arg arg) {
	activate_space(seat, prev_space(seat->focused, any_space));
}

// Move the currently focused Window to the nth Space
extern void binding_move_to_space(struct Seat *seat, union Arg arg) {
	move_to_space(seat_window(seat), nth_space(arg.i));
}

extern void binding_move_to_next_space(struct Seat *seat, union Arg arg) {
	move_to_space(seat_window(seat), next_space(seat->focused, any_space));
}

extern void binding_move_to_prev_space(struct Seat *seat, union Arg arg) {
	move_to_space(seat_window(seat), prev_space(seat->focused, any_space));
}

extern void binding_move_to_next_idle_space(struct Seat *seat, union Arg arg) {
	struct Space *space = next_space(seat->focused, idle_space);
	move_to_space(seat_window(seat), space);
}


// "Core" functions defining and dispatching bindings

static void keyboard_zoom(struct Seat *seat, union Arg arg) {
	if (arg.i)
		canvas_zoom_live(seat, canvas_scroll_factor(-15.*arg.i));
	else
		canvas_reset_zoom(seat);
}

static void canvas_modifier(struct Seat *seat, union Arg arg) {
	seat->canvas_meta = true;
}

static void xkb_binding_handle_pressed(void *data, struct river_xkb_binding_v1 *obj) {
	struct XkbBinding *binding = data;
	if (wm.locked)
		return;
	wm.last_seat = binding->seat;
	if (binding->dispatch == binding_spawn)
		launch_origin(binding->seat);
	bool change = binding->dispatch == binding_toggle_floating || binding->dispatch == binding_snap ||
	              (binding->dispatch == binding_tabs && !binding->arg.i) ||
	              binding->dispatch == binding_pair || binding->dispatch == binding_move_to_space ||
	              binding->dispatch == binding_move_to_next_space || binding->dispatch == binding_move_to_prev_space ||
	              binding->dispatch == binding_move_to_next_idle_space || binding->dispatch == binding_move_next ||
	              binding->dispatch == binding_move_prev;
	if (change && binding->seat->op_window)
		return;
	if (change)
		history_begin(binding->seat);
	binding->dispatch(binding->seat, binding->arg);
	if (change)
		history_end(binding->seat);
}

static void xkb_binding_handle_released(void *data, struct river_xkb_binding_v1 *obj) {
	struct XkbBinding *binding = data;
	if (binding->dispatch == canvas_modifier)
		binding->seat->canvas_meta = false;
}

const struct river_xkb_binding_v1_listener river_xkb_binding_listener = {
	.pressed = xkb_binding_handle_pressed,
	.released = xkb_binding_handle_released,
};

static void xkb_binding_create(struct Seat *seat, uint32_t mods, xkb_keysym_t keysym, void (*dispatch)(struct Seat *seat, union Arg arg), union Arg arg) {
	struct XkbBinding *binding = calloc(1, sizeof(struct XkbBinding));
	binding->obj = river_xkb_bindings_v1_get_xkb_binding(xkb_bindings_v1, seat->obj, keysym, mods);
	binding->seat = seat;
	binding->dispatch = dispatch;
	binding->arg = arg;
	binding->manage = wm.locked ? BINDING_MANAGE_NONE : BINDING_MANAGE_ENABLE;

	river_xkb_binding_v1_add_listener(binding->obj, &river_xkb_binding_listener, binding);
	wl_list_insert(&seat->xkb_bindings, &binding->link);
}

extern void init_xkb_bindings(struct Seat *seat) {
	if (canvas_grid) {
		// Respect explicit shortcuts, including layouts with an unshifted plus.
		const int meta = RIVER_SEAT_V1_MODIFIERS_MOD4;
		const int shift = RIVER_SEAT_V1_MODIFIERS_SHIFT;
		const struct { int mod, key, step; } keys[] = {
			{meta, XKB_KEY_0, 0}, {meta, XKB_KEY_minus, -1}, {meta, XKB_KEY_plus, 1},
			{meta|shift, XKB_KEY_plus, 1}, {meta, XKB_KEY_equal, 1},
			{meta, XKB_KEY_KP_Add, 1}, {meta, XKB_KEY_KP_Subtract, -1},
		};
		for (size_t i = 0; i < G_N_ELEMENTS(keys); i++) {
			bool bound = false;
			for (struct Binddef *b = active_binds; b->dispatch; b++)
				if (b->key == keys[i].key && b->mod == keys[i].mod)
					bound = true;
			if (!bound)
				xkb_binding_create(seat, keys[i].mod, keys[i].key, keyboard_zoom,
				                   (union Arg){.i = keys[i].step});
		}
		xkb_binding_create(seat, 0, XKB_KEY_Super_L, canvas_modifier, (union Arg){0});
		xkb_binding_create(seat, 0, XKB_KEY_Super_R, canvas_modifier, (union Arg){0});
	}
	for (struct Binddef *b = active_binds; b->dispatch; b++) {
		if (canvas_grid && (b->dispatch == binding_toggle_floating ||
		    b->dispatch == binding_toggle_monocle || b->dispatch == binding_change_split_ratio ||
		    b->dispatch == binding_change_main_depth || b->dispatch == binding_move_next ||
		    b->dispatch == binding_move_prev || (b->dispatch == binding_snap && b->arg.i != MAXIMIZE)))
			continue;
		if (!canvas_grid && (b->dispatch == binding_pan ||
		    (b->dispatch == binding_view && b->arg.i == VIEW_CANVAS)))
			continue;
		if (static_spaces == 1 && b->action && g_str_has_suffix(b->action, "workspace"))
			continue;
		if ((b->dispatch == binding_activate_space || b->dispatch == binding_move_to_space) &&
		    (static_spaces == 1 || b->arg.i > static_spaces))
			continue;
		xkb_binding_create(seat, b->mod, b->key, b->dispatch, b->arg);
	}
}

extern void manage_xkb_bindings(struct Seat *seat) {
	struct XkbBinding *binding;
	wl_list_for_each(binding, &seat->xkb_bindings, link) {
		switch (binding->manage) {
		case BINDING_MANAGE_ENABLE:
			river_xkb_binding_v1_enable(binding->obj);
			break;
		case BINDING_MANAGE_DISABLE:
			river_xkb_binding_v1_disable(binding->obj);
			break;
		case BINDING_MANAGE_NONE:
			break;
		}
		binding->manage = BINDING_MANAGE_NONE;
	}
}

extern void remove_xkb_bindings(struct Seat *seat) {
	seat->canvas_meta = false;
	struct XkbBinding *binding, *tmp;
	wl_list_for_each_safe(binding, tmp, &seat->xkb_bindings, link) {
		river_xkb_binding_v1_destroy(binding->obj);
		wl_list_remove(&binding->link);
		free(binding);
	}
}

extern void lock_xkb_bindings(struct Seat *seat) {
	seat->canvas_meta = false;
	struct XkbBinding *binding;
	wl_list_for_each(binding, &seat->xkb_bindings, link)
		binding->manage = BINDING_MANAGE_DISABLE;
}

extern void unlock_xkb_bindings(struct Seat *seat) {
	struct XkbBinding *binding;
	wl_list_for_each(binding, &seat->xkb_bindings, link)
		binding->manage = BINDING_MANAGE_ENABLE;
}
