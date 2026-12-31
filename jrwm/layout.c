// layout.c -- Core window layout+rendering logic for JrWM

// This file is responsible for the layout and rendering of windows, making it
// responsible for much of the core "look and feel" of the WM.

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

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <glib.h>
#include "jrwm.h"

// Private functions for window management and rendering

static bool valid_rect(struct Rect r) {
	return r.width >= 0 && r.height >= 0;
}

// In-place shrink the boundaries of a Rect to accommodate the given border radius
static void subtract_border(struct Rect *rect, int32_t border) {
	rect->x = rect->x + border;
	rect->y = rect->y + border;
	rect->width  = (rect->width  - border * 2 < 0) ? 0 : rect->width  - border * 2;
	rect->height = (rect->height - border * 2 < 0) ? 0 : rect->height - border * 2;
}

static void unfullscreen_window(struct Window *window) {
	river_window_v1_exit_fullscreen(window->obj);
	river_window_v1_inform_not_fullscreen(window->obj);
	window->fake_fullscreen = false;
	window->fullscreen = false;
}


// Handle creation/deletion of the core objects that all point to each other.
//  - These run before the relevant wl_list in wm is updated
//  - None of these run during a manage or render sequence

// Find a Space for this Output to activate
extern void place_output(struct Output *output) {
	struct Space *space;

	// If we have a focused, inactive Space, use that
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		space = seat->focused;
		if (space->output == NULL || space->output->active != space) {
			output->active = seat->focused;
			seat->focused->output = output;
			return;
		}
	}

	// Otherwise, just pick the first inactive Space
	wl_list_for_each(space, &wm.spaces, link) {
		if (space->output == NULL || space->output->active != space) {
			output->active = space;
			space->output = output;
			return;
		}
	}

	// More displays than configured workspaces. Keep existing numbers stable.
	space = create_space();
	output->active = space;
	space->output = output;
	wl_list_insert(wm.spaces.prev, &space->link);
}

// Replace this Output with any other where necessary
extern void replace_output(struct Output *output) {
	struct Output *replacement = NULL, *r;
	struct Space *space;
	struct Seat *seat;

	// Pick a random other Output, if there are any.
	wl_list_for_each(r, &wm.outputs, link)
		if (r != output)
			replacement = r;

	// Assign that Output (or NULL, if no other Outputs exist) to any Spaces
	wl_list_for_each(space, &wm.spaces, link) {
		if (space->output != output)
			continue;
		space->output = replacement;

		// Make the Space active on the new Output if it is focused
		if (space == output->active)
			wl_list_for_each(seat, &wm.seats, link)
				if (space == seat->focused && space->output != NULL)
					space->output->active = space;
	}
}

void placement_origin(struct Window *window, struct Seat *seat) {
	if (seat && seat->pointer && !canvas_grid && !mosaic && !scroll_mode) {
		struct Rect src = window->source;
		int x = src.width ? src.x+src.width/2 : seat->pointer_x;
		int y = src.height ? src.y+src.height/2 : seat->pointer_y;
		struct Output *o;
		wl_list_for_each(o, &wm.outputs, link) {
			struct Rect r = o->real;
			if (o->active && x >= r.x && x < r.x+r.width && y >= r.y && y < r.y+r.height) {
				window->space = o->active;
				window->has_origin = true;
				window->origin_x = x;
				window->origin_y = y;
				break;
			}
		}
	}
}

// Find a Space for this Window to be in
extern void place_window(struct Window *window) {
	struct Seat *seat = wm.last_seat;
	int64_t now = g_get_monotonic_time();
	// Preserve the launching seat if someone else focused a window while
	// the application was starting. River does not supply a launch token.
	if (!canvas_grid && !scroll_mode && !mosaic) {
		struct Seat *s, *pending = NULL;
		wl_list_for_each(s, &wm.seats, link)
			if (!s->offline && s->launch_time && now-s->launch_time < 2000000 &&
			    (!pending || s->launch_time < pending->launch_time))
				pending = s;
		if (pending)
			seat = pending;
	}
	if (!seat) {
		// Prefer a connected pair over an offline configured seat.
		struct Seat *candidate;
		wl_list_for_each_reverse(candidate, &wm.seats, link) {
			if (candidate->keyboard || candidate->pointer)
				seat = candidate;
			if (candidate->keyboard && candidate->pointer)
				break;
		}
	}
	window->space = seat ? seat->focused : wl_container_of(wm.spaces.next, window->space, link);
	if (canvas_grid && seat)
		window->canvas_anchor = seat_window(seat);
	if (scroll_mode)
		scroll_insert(window, window->space->focused);
	if (seat && seat->launch_time && now-seat->launch_time < 2000000) {
		window->source = seat->launch_source;
		seat->launch_time = 0;
	}
	placement_origin(window, seat);
	window->origin_pending = window->has_origin && !window->source.width;
	window->space->focused = window;
	window->raise = true;
	if (seat)
		seat_focus_window(seat, window);
}

void float_window(struct Window *window) {
	struct Output *output = active_on_output(window->space);
	if (!output)
		return;
	struct Rect b = snap_rect(output->windowed, MAXIMIZE, window->csd && !window->stack_id);
	struct Rect *r = &window->layout;
	r->width = MIN(r->width, b.width);
	r->height = MIN(r->height, b.height);
	r->x = b.x + (b.width - r->width)/2;
	r->y = b.y + (b.height - r->height)/2;
}

void set_dialog_parent(struct Window *w, struct Window *parent) {
	uint64_t id = window_id(parent);
	if (w->parent_id == id)
		return;
	w->parent_id = id;
	w->dialog = parent != NULL;
	w->center_pending = w->dialog;
	if (!parent)
		return;
	w->floating = true;
	if (!w->layout.width)
		w->float_requested = true;

	// The initial placement runs before River identifies the parent. Undo
	// provisional cursor placement and prefer the seat using the parent.
	w->origin_pending = w->has_origin = false;
	w->canvas_anchor = NULL;
	struct Seat *s, *owner = NULL, *initial = NULL;
	wl_list_for_each(s, &wm.seats, link) {
		if (seat_window(s) == w)
			initial = s;
		if (seat_window(s) == parent)
			owner = s;
	}
	struct Window *previous = initial ? g_list_nth_data(initial->recent, 1) : NULL;
	if (previous == parent)
		owner = initial;
	if (w->space != parent->space || (owner && initial != owner)) {
		replace_window(w);
		if (previous && owner && owner != initial && previous->space == initial->focused &&
		    !previous->minimized && !previous->tab_hidden) {
			initial->focused_window = previous;
			initial->warp = false;
		}
		w->space = parent->space;
		if ((owner || initial) && active_on_output(w->space))
			seat_focus_window(owner ?: initial, w);
	}
}

void center_dialog(struct Window *w) {
	if (!w->center_pending || w->float_requested || !w->layout.width || !w->layout.height)
		return;
	struct Window *parent = find_window(w->parent_id);
	struct Output *o = active_on_output(w->space);
	if (!parent || parent->space != w->space) {
		w->center_pending = false;
		return;
	}
	if (!o || !parent->layout.width || !parent->layout.height || parent->center_pending)
		return;
	struct Rect a = parent->layout, *r = &w->layout;
	int top = parent->csd && !parent->stack_id ? 0 : titlebar_height;
	int title = w->csd ? 0 : titlebar_height;
	r->x = a.x + (a.width-r->width)/2;
	r->y = a.y + (a.height-r->height+title-top)/2;
	if (!canvas_grid) {
		struct Rect b = snap_rect(o->windowed, MAXIMIZE, w->csd);
		r->x = CLAMP(r->x, b.x, b.x+MAX(0, b.width-r->width));
		r->y = CLAMP(r->y, b.y, b.y+MAX(0, b.height-r->height));
	}
	w->center_pending = false;
	struct Seat *s;
	wl_list_for_each(s, &wm.seats, link) {
		if (seat_window(s) != w)
			continue;
		if (canvas_grid && !wm.locked && camera_allowed(s, o))
			canvas_reveal(w);
		s->warp = true;
	}
}

void replace_window(struct Window *window) {
	struct Space *space = window->space;
	struct Window *w, *replacement = NULL;
	wl_list_for_each(w, &wm.windows, link) {
		if (w != window && w->space == space && !w->minimized && !w->tab_hidden) {
			replacement = w;
			break;
		}
	}
	if (window->parent_id) {
		struct Window *parent = find_window(window->parent_id);
		if (parent && parent->space == space && !parent->minimized && !parent->tab_hidden)
			replacement = parent;
	}
	if (space->focused == window)
		space->focused = replacement;
	if (space->layout_state == window)
		space->layout_state = NULL;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		if (seat->entered == window)
			seat->entered = NULL;
		if (seat->last_title == window)
			seat->last_title = NULL;
		if (seat->op_window == window || seat->op_detach == window) {
			seat->op_detach = NULL;
			seat->op_window = NULL;
			seat->op_pending = false;
			seat->op_release = seat->op_started;
		}
		if (seat->focused_window == window) {
			seat->focused_window = replacement;
			seat->warp = replacement != NULL;
		}
	}
}

void minimize_window(struct Window *w) {
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (p == w || !same_group(w, p) || p->minimized || w->desktop_hidden)
			continue;
		p->minimize_start = p->tab_hidden ? 0 : -1;
		p->minimized = true;
		replace_window(p);
	}
	w->minimize_start = w->desktop_hidden || w->tab_hidden ? 0 : -1;
	w->minimized = true;
	w->exit_fullscreen = w->fullscreen;
	replace_window(w);
}

static void restore_float(struct Window *w) {
	w->snap = FREE;
	w->floating = true;
	w->return_to_tile = false;
	if (w->restore.width > 0 && w->restore.height > 0)
		w->layout = w->restore;
	else
		float_window(w);
	w->float_requested = w->layout.width <= 0;
}

static bool in_tiles(struct Window *w, struct Space *space) {
	return w->space == space && !w->floating && !w->minimized && !w->tab_hidden;
}

static void join_tiles(struct Window *w, enum Snap side) {
	if (w->floating && w->snap == FREE)
		w->restore = w->layout;
	w->floating = w->float_requested = w->return_to_tile = false;
	w->tile_weight = 1;
	w->snap = w->tile_slot = side;
	if (side != FREE) {
		// Move the entire strip in list order so switching tabs keeps the same tile.
		struct wl_list strip;
		wl_list_init(&strip);
		struct Window *p, *tmp;
		wl_list_for_each_safe(p, tmp, &wm.windows, link) {
			if (p == w || same_stack(w, p)) {
				wl_list_remove(&p->link);
				wl_list_insert(strip.prev, &p->link);
			}
		}
		bool first = side == LEFT_HALF || side == TOP_LEFT || side == TOP_RIGHT;
		wl_list_insert_list(first ? &wm.windows : wm.windows.prev, &strip);
		w->space->layout = tiled_layout;
		if (side == LEFT_HALF || side == RIGHT_HALF)
			w->space->tiled_max_depth = 1;
		int others = 0;
		struct Window *other;
		wl_list_for_each(other, &wm.windows, link) {
			if (other != w && in_tiles(other, w->space))
				others++;
		}
		if (others < 2)
			w->space->tiled_splitratio = tiled_splitratio;
		if (side == BOTTOM_HALF || !others)
			w->space->bottom_split = 0.5f;
	}
}

void toggle_tile(struct Window *w) {
	if (scroll_mode) {
		scroll_toggle(w);
		return;
	}
	if (fixed_size(w) || canvas_grid)
		return;
	leave_group(w);
	if (mosaic) {
		set_snap(w, FREE);
		w->detached = !w->detached;
		return;
	}
	w->exit_fullscreen = w->fullscreen || w->fake_fullscreen;
	if (w->floating)
		join_tiles(w, FREE);
	else
		restore_float(w);
}

bool is_maximized(struct Window *w) {
	return w->snap == MAXIMIZE || (canvas_grid && w->canvas_restore.width > 0);
}

void set_snap(struct Window *w, enum Snap snap) {
	if (snap != FREE && fixed_size(w))
		return;
	if ((canvas_grid || scroll_mode) && snap != FREE && snap != MAXIMIZE)
		return;
	if (!canvas_grid)
		leave_group(w);
	w->exit_fullscreen = w->fullscreen || w->fake_fullscreen;
	if (canvas_grid && canvas_window(w)) {
		canvas_maximize(w, snap == MAXIMIZE);
		return;
	}
	if (snap != FREE && snap != MAXIMIZE) {
		if (mosaic) {
			struct Window *other;
			wl_list_for_each(other, &wm.windows, link)
				if (other->space == w->space && other->snap != MAXIMIZE)
					other->snap = FREE;
			w->floating = true;
			w->detached = false;
			w->snap = snap;
			return;
		}
		join_tiles(w, snap);
		return;
	}
	if (snap == FREE) {
		if (w->return_to_tile) {
			w->floating = w->return_to_tile = false;
			w->snap = w->tile_slot;
		} else if (!w->floating || w->snap != FREE) {
			restore_float(w);
		}
		return;
	}
	if (w->floating && w->snap == FREE)
		w->restore = w->layout;
	w->return_to_tile = snap == MAXIMIZE && (!w->floating || w->return_to_tile);
	w->floating = true;
	w->float_requested = false;
	w->snap = snap;
}

// Find a Space for this Seat to focus on
extern void place_seat(struct Seat *seat) {
	seat->focused = wl_container_of(wm.spaces.next, seat->focused, link);
}


// Space layout functions

// Monocle layout gives a single tiled window the whole bounds
extern void monocle_layout(struct Space *space, struct Rect bounds) {
	struct Window *window, *top = NULL;
	wl_list_for_each(window, &wm.windows, link) {
		if (!in_tiles(window, space))
			continue;
		if (!top || window == space->layout_state || window == space->focused)
			top = window;
		if (window == space->focused)
			break;
	}
	space->layout_state = top;
	wl_list_for_each(window, &wm.windows, link) {
		if (!in_tiles(window, space))
			continue;
		if (window != top) {
			// HACK: Intentionally invalidate Rect to prevent rendering
			window->layout.width = window->layout.height = -1;
			continue;
		}
		if (!window->maximized) {
			river_window_v1_inform_maximized(window->obj);
			window->maximized = true;
		}
		window->layout = snap_rect(bounds, MAXIMIZE, window->csd && !window->stack_id);
	}
}

enum TileGroup { MAIN, STACK, BOTTOM, GROUPS };

// A single snap keeps its preview dimensions until a second tile joins.
static void size_single_tile(struct Window *w, struct Rect bounds) {
	struct Space *space = w->space;
	struct Rect preview = snap_bounds(bounds, w->snap);
	int x = (int)(bounds.width * space->tiled_splitratio);
	int y = (int)(bounds.height * space->bottom_split);
	if (preview.width != bounds.width) {
		w->tile.x = preview.x == bounds.x ? bounds.x : bounds.x + x;
		w->tile.width = preview.x == bounds.x ? x : bounds.width - x;
	}
	if (preview.height != bounds.height) {
		w->tile.y = preview.y == bounds.y ? bounds.y : bounds.y + y;
		w->tile.height = preview.y == bounds.y ? y : bounds.height - y;
	}
}

static int tile_order(enum Snap slot) {
	if (slot == TOP_LEFT || slot == TOP_RIGHT)
		return -1;
	if (slot == BOTTOM_LEFT || slot == BOTTOM_RIGHT)
		return 1;
	return 0;
}

// Corners pin rows to a column. Ordinary tiles use the remaining main
// slots, then stack. Bottom snaps share a band below both columns.
void tiled_layout(struct Space *space, struct Rect bounds) {
	subtract_border(&bounds, tiled_output_padding);
	int count = 0, corners = 0, ordinary = 0, left = 0, right = 0;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (!in_tiles(w, space))
			continue;
		count++;
		switch (w->tile_slot) {
		case LEFT_HALF: left++; break;
		case RIGHT_HALF: right++; break;
		case TOP_LEFT: case BOTTOM_LEFT: corners++; break;
		case TOP_RIGHT: case BOTTOM_RIGHT: corners++; right++; break;
		case FREE: ordinary++; break;
		default: break;
		}
	}
	// Adding a corner splits the existing column, leaving its neighbor
	// intact. Reserve a partner for the right column if it would be empty.
	int depth = space->tiled_max_depth;
	if (corners)
		depth = MIN(depth - left, ordinary - (right == 0));
	int rows[GROUPS] = {0};
	double weights[GROUPS] = {0};
	wl_list_for_each(w, &wm.windows, link) {
		if (!in_tiles(w, space))
			continue;
		enum Snap slot = w->tile_slot;
		if (slot == BOTTOM_HALF)
			w->tile_group = BOTTOM;
		else if (slot == TOP_LEFT || slot == BOTTOM_LEFT || (corners && slot == LEFT_HALF))
			w->tile_group = MAIN;
		else if (slot == TOP_RIGHT || slot == BOTTOM_RIGHT || (corners && slot == RIGHT_HALF))
			w->tile_group = STACK;
		else
			w->tile_group = depth-- > 0 ? MAIN : STACK;
		if (w->tile_weight <= 0)
			w->tile_weight = 1;
		rows[w->tile_group]++;
		weights[w->tile_group] += w->tile_weight;
	}

	struct Rect column[GROUPS] = {bounds, bounds, bounds};
	if (rows[BOTTOM] && (rows[MAIN] || rows[STACK])) {
		int height = MAX(1, bounds.height - tiled_margin);
		int split = (int)(height * space->bottom_split + 0.5f);
		column[MAIN].height = column[STACK].height = split;
		column[BOTTOM].y += split + tiled_margin;
		column[BOTTOM].height = height - split;
	}
	if (rows[MAIN] && rows[STACK]) {
		int width = MAX(1, bounds.width - tiled_margin);
		column[MAIN].width = (int)(width * space->tiled_splitratio + 0.5f);
		column[STACK].x += column[MAIN].width + tiled_margin;
		column[STACK].width = width - column[MAIN].width;
	}
	// Preserve the corner order even when a new ordinary tile is inserted first.
	for (int order = corners ? -1 : 0; order <= (corners ? 1 : 0); order++) {
		wl_list_for_each(w, &wm.windows, link) {
			if (!in_tiles(w, space) || tile_order(w->tile_slot) != order)
				continue;
			if (w->maximized) {
				river_window_v1_inform_unmaximized(w->obj);
				w->maximized = false;
			}
			int side = w->tile_group;
			struct Rect *c = &column[side];
			int pixels = MAX(1, c->height - (rows[side]-1)*tiled_margin);
			int height = rows[side] == 1 ? pixels : (int)(pixels*w->tile_weight/weights[side] + 0.5);
			w->tile = (struct Rect){c->x, c->y, c->width, MAX(1, height)};
			c->y += height + tiled_margin;
			c->height -= height + tiled_margin;
			weights[side] -= w->tile_weight;
			rows[side]--;

			if (count > 1)
				w->snap = FREE;
			else if (w->snap != FREE)
				size_single_tile(w, bounds);
			w->layout = snap_rect(w->tile, MAXIMIZE, w->csd && !w->stack_id);
		}
	}
}

static void resize_tiles(struct Seat *s, struct Window *w) {
	struct Output *o = active_on_output(w->space);
	if (!o || w->space->layout != tiled_layout)
		return;
	struct Rect bounds = o->windowed;
	subtract_border(&bounds, tiled_output_padding);
	struct Rect start = s->op_tile;
	bool left = s->op_edges & RIVER_WINDOW_V1_EDGES_LEFT;
	bool right = s->op_edges & RIVER_WINDOW_V1_EDGES_RIGHT;
	if ((left && start.x > bounds.x) ||
	    (right && start.x + start.width < bounds.x + bounds.width)) {
		int gap = w->snap == FREE ? tiled_margin : 0;
		int width = bounds.width - gap;
		int split = start.x - bounds.x + (left ? -gap : start.width) + s->op_dx;
		int min = 144 + 2*FRAME;
		if (width >= 2*min)
			w->space->tiled_splitratio = (float)MAX(min, MIN(width-min, split)) / width;
	}
	bool top = s->op_edges & RIVER_WINDOW_V1_EDGES_TOP;
	if (!top && !(s->op_edges & RIVER_WINDOW_V1_EDGES_BOTTOM))
		return;
	int min = 60 + titlebar_height + 2*FRAME;
	if (w->snap != FREE) {
		int split = start.y - bounds.y + (top ? 0 : start.height);
		if (split > 0 && split < bounds.height && bounds.height >= 2*min)
			w->space->bottom_split = (float)MAX(min, MIN(bounds.height-min, split+s->op_dy)) / bounds.height;
		return;
	}
	struct Window *other;
	wl_list_for_each(other, &wm.windows, link) {
		if (other == w || !in_tiles(other, w->space))
			continue;
		struct Window *a = top ? other : w, *b = top ? w : other;
		if (a->tile.y + a->tile.height + tiled_margin != b->tile.y)
			continue;
		if (a->tile_group != BOTTOM && b->tile_group == BOTTOM) {
			int height = bounds.height - tiled_margin;
			int split = start.y + (top ? -tiled_margin : start.height) + s->op_dy - bounds.y;
			if (height >= 2*min)
				w->space->bottom_split = (float)MAX(min, MIN(height-min, split)) / height;
			return;
		}
		if (a->tile_group != b->tile_group)
			continue;
		int height = a->tile.height + b->tile.height;
		if (height < 2*min)
			return;
		int split = start.y + (top ? -tiled_margin : start.height) + s->op_dy - a->tile.y;
		double weight = a->tile_weight + b->tile_weight;
		a->tile_weight = weight * MAX(min, MIN(height-min, split)) / height;
		b->tile_weight = weight - a->tile_weight;
		return;
	}
}

// Manage sequence/render sequence functions

// Perform actions for a Window that have been called for by some event, but
// must be done during the manage sequence
extern void manage_window_deferred(struct Window *window) {
	if (window->set_capabilities) {
		river_window_v1_set_capabilities(window->obj,
				RIVER_WINDOW_V1_CAPABILITIES_MINIMIZE |
				RIVER_WINDOW_V1_CAPABILITIES_MAXIMIZE |
				RIVER_WINDOW_V1_CAPABILITIES_FULLSCREEN);
		window->set_capabilities = false;
	}
	if (window->close) {
		river_window_v1_close(window->obj);
		window->close = false;
	}
	if (window->enter_fake_fullscreen) {
		river_window_v1_inform_fullscreen(window->obj);
		window->fake_fullscreen = true;
		window->enter_fake_fullscreen = false;
	}
	if (window->enter_fullscreen) {
		struct Space *space = window->space;
		// Fullscreen hides a tab strip temporarily. Keep its membership
		// and normal layout slot intact while River presents the client.
		if (!window->tab_hidden && space->output && space->output->active == space) {
			if (!window->stack_id && !canvas_grid)
				unpair(window);
			river_window_v1_inform_fullscreen(window->obj);
			river_window_v1_fullscreen(window->obj,
					space->output->obj);
			window->fullscreen = true;
		}
		window->enter_fullscreen = false;
	}
	if (window->exit_fullscreen) {
		unfullscreen_window(window);
		window->exit_fullscreen = false;
	}
}

// Per-Space focus is technically just internal bookkeeping; this function
// propagates the "real", per-Seat, focus state to the compositor during each
// manage sequence.
// Called at the end of the sequence so that other functions can modify focus
// The window a seat's keyboard is focused on. Every seat keeps its own
// focus, so two seats can type in different windows of the same Space.
struct Window *seat_window(struct Seat *seat) {
	if (!seat->offline && seat->focused_window != NULL && !seat->focused_window->tab_hidden && seat->focused_window->space == seat->focused)
		return seat->focused_window;
	return NULL;
}

void seat_focus_window(struct Seat *seat, struct Window *window) {
	if (seat->offline || window == NULL)
		return;
	if (window->tab_hidden) {
		struct Seat *other;
		wl_list_for_each(other, &wm.seats, link)
			if (same_group(window, other->op_window))
				return;
	}
	wm.last_seat = seat;
	seat->reveal_focus = canvas_grid != 0;
	if (seat->focused_window != window || canvas_offscreen(window))
		seat->warp = true;
	record_focus(seat, window);
	select_tab(window);
	if (window->minimized) {
		window->source = window->task_button;
		window->reveal_start = -1;
	}
	restore_group(window);
	window->minimized = window->desktop_hidden = false;
	window->raise = true;
	seat->focused = window->space;
	seat->focused_window = window;
	window->space->focused = window;
}

extern void manage_seat_focus(struct Seat *seat) {
	if (seat->offline) {
		seat->focused_window = NULL;
		seat->warp = seat->reveal_focus = false;
		river_seat_v1_clear_focus(seat->obj);
		return;
	}
	if (!seat->cursor_set && seat->index >= 0) {
		char theme[32];
		snprintf(theme, sizeof theme, "seatwave-seat-%d", seat->index + 1);
		river_seat_v1_set_xcursor_theme(seat->obj, theme, 24);
		seat->cursor_set = true;
	}

	// Change focus, if necessary
	if (seat->moved && seat->entered != NULL && !seat->op_started && !seat->switch_target && !seat->view.mode) {
		seat_focus_window(seat, seat->entered);
		seat->warp = false;
	}
	struct Window *focus = seat_window(seat);

	if ((seat->warp || seat->reveal_focus) && focus && !focus->center_pending && !seat->op_window && !wm.locked &&
	    camera_allowed(seat,active_on_output(focus->space)))
		canvas_reveal(focus);
	seat->reveal_focus = false;
	// Never send typing to a window that has been panned completely away.
	if (focus && !seat->warp && !seat->op_window && canvas_offscreen(focus)) {
		seat->focused_window = NULL;
		focus = NULL;
	}

	// Propagate focus information to River
	if (seat->focused->output != NULL)
		river_layer_shell_output_v1_set_default(seat->focused->output->ls);
	// A focus request here would cancel River's on-demand layer focus
	// before a panel text entry could receive its first key.
	if (desktop_focus_menu(seat)) {
		seat->warp = false;
	} else if (!seat->ls_focused || seat->reclaim_focus) {
		if (focus != NULL && active_on_output(focus->space) && !seat->op_started)
			river_seat_v1_focus_window(seat->obj, focus->obj);
		else if (seat->op_window == NULL)
			river_seat_v1_clear_focus(seat->obj);
	}
	seat->reclaim_focus = false;

	// Un-fullscreen if there's a layer shell focused
	if (focus != NULL && focus->fullscreen && seat->ls_focused) {
		unfullscreen_window(focus);
	}

	// Warp the pointer to the focused window
	if (pointer_follows_focus && seat->warp && !wm.locked && !seat->ls_focused &&
	    !seat->op_window && focus && !focus->center_pending && !(focus->float_requested && (canvas_grid || focus->has_origin)) && active_on_output(focus->space)) {
		struct Rect r = focus->layout;
		// New floating windows are centred after their first dimensions event.
		if (focus->fullscreen || !r.width || !r.height)
			r = focus->fullscreen ? focus->space->output->real : focus->space->output->windowed;
		river_seat_v1_pointer_warp(seat->obj, r.x + r.width/2, r.y + r.height/2);
	}
	seat->warp = false;
	seat->moved = false;
}

struct Output *pointer_output(struct Seat *seat) {
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link) {
		struct Rect r = o->real;
		if (seat->pointer_x >= r.x && seat->pointer_x < r.x + r.width &&
		    seat->pointer_y >= r.y && seat->pointer_y < r.y + r.height)
			return o;
	}
	return NULL;
}

void start_pointer_op(struct Seat *s, struct Window *w, uint32_t edges) {
	if (!w || w->tab_hidden || w->fullscreen || !valid_rect(w->layout) || s->op_started || s->op_pending)
		return;
	if (edges) {
		edges = allowed_edges(w, edges);
		if (!edges)
			return;
	}
	struct Seat *other;
	wl_list_for_each(other, &wm.seats, link)
		if (other->op_window == w || same_group(w, other->op_window) ||
		    (other->view.mode == VIEW_CANVAS && (other->view.drag == w || same_group(w, other->view.drag))))
			return;
	seat_focus_window(s, w);
	s->warp = false;
	w->reveal_start = 0;
	if (w->space->output)
		reset_slide(w->space->output);
	w->activity_until = 0;
	w->space->shift_start = 0;
	s->op_title = false;
	s->op_workspace = false;
	s->op_detach = NULL;
	s->op_window = w;
	s->op_dx = s->op_dy = 0;
	s->edge_time = 0;
	s->op_start_x = w->layout.x;
	s->op_start_y = w->layout.y;
	s->op_start_w = w->layout.width;
	s->op_start_h = w->layout.height;
	s->op_tile = w->tile;
	s->aligned = false;
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link)
		if (same_group(w, p) && !p->tab_hidden) {
			p->group_start = p->layout;
			// Hidden clients may still have the geometry of a previous layout.
			for (struct Window *tab = tab_neighbor(p, 1); tab && tab != p;
			     tab = tab_neighbor(tab, 1))
				tab->group_start = p->layout;
		}
	s->op_edges = edges;
	s->op_pending = true;
	s->dragged = false;
}

void update_pointer_op(struct Seat *s, int32_t dx, int32_t dy) {
	s->op_dx = dx;
	s->op_dy = dy;
}

void finish_pointer_op(struct Seat *s) {
	s->op_release = true;
}

// Only a deliberate Ctrl-drag on the source display overrides edge snapping.
int edge_workspace(struct Seat *s, struct Output *o) {
	struct Window *w = s->op_window;
	if (!s->op_workspace || !s->dragged || !w || !o || o->active != w->space ||
	    canvas_grid || mosaic || scroll_mode || static_spaces <= 1 ||
	    (w->group && !w->pair_paused))
		return 0;
	int x = s->pointer_x - o->real.x;
	if (x >= 20 && x < o->real.width-20)
		return 0;
	int n = 0;
	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link) {
		if (++n > static_spaces)
			break;
		if (space == w->space)
			return x < 20 ? (n == 1 ? static_spaces : n-1) : n%static_spaces+1;
	}
	return 0;
}

// Process the final cumulative motion before ending the grab and proposing sizes.
void manage_pointer_op(struct Seat *s) {
	struct Window *w = s->op_window;
	bool joined = false;
	if (s->op_pending) {
		river_seat_v1_op_start_pointer(s->obj);
		s->op_pending = false;
		s->op_started = true;
	}
	int dx = s->op_dx, dy = s->op_dy;
	// Require a deliberate pull in any direction before splitting a stack.
	// Keep the full cumulative delta so the tab stays under the pointer.
	bool past_threshold = s->op_detach ? hypot(dx, dy) >= 20 : abs(dx) >= 3 || abs(dy) >= 3;
	if (w && (s->dragged || past_threshold)) {
		if (!s->dragged) {
			history_begin(s);
			if (s->op_detach && same_stack(w, s->op_detach)) {
				detach_tab(s->op_detach, w);
				w = s->op_window = s->op_detach;
				seat_focus_window(s, w);
				s->warp = false;
			}
			s->op_detach = NULL;
		}
		if (s->op_edges && !w->floating) {
			resize_tiles(s, w);
			s->dragged = true;
			s->last_title = NULL;
			goto finish;
		}
		bool snapped = !w->floating || w->snap != FREE;
		w->floating = true;
		w->return_to_tile = false;
		w->snap = FREE;
		w->float_requested = false;
		if (!s->dragged && !s->op_edges && snapped && w->restore.width > 0) {
			s->op_start_w = w->restore.width;
			s->op_start_h = w->restore.height;
			s->op_start_x = s->pointer_x - dx - s->op_start_w / 2;
			s->op_start_y = s->pointer_y - dy + (w->csd && !w->stack_id ? -titlebar_height / 2 : titlebar_height / 2);
		}
		s->dragged = true;
		s->last_title = NULL;
		struct Rect r = {s->op_start_x, s->op_start_y, s->op_start_w, s->op_start_h};
		if (s->op_edges) {
			struct Rect resized = constrain_size(w, resize_rect(r, s->op_edges, dx, dy), s->op_edges);
			if (canvas_window(w))
				canvas_resize(w, resized);
			else if (in_strip(w))
				scroll_resize(s, resized);
			else {
				w->layout = resized;
				move_pair(s, w);
			}
		} else {
			r.x += dx;
			r.y += dy;
			if (canvas_grid && w->group && !w->pair_paused) {
				canvas_move(w, r.x, r.y);
				goto finish;
			}
			w->layout = r;
			if (w->group && !w->pair_paused) {
				move_pair(s, w);
				goto finish;
			}
			s->aligned = magnet(w, true) != NULL;
			struct Output *o = pointer_output(s);
			if (s->op_release && o) {
				int dest = edge_workspace(s, o);
				if (dest) {
					// End ownership before using the same multi-seat guards as overview drops.
					s->op_window = NULL;
					w->layout = (struct Rect){s->op_start_x, s->op_start_y, s->op_start_w, s->op_start_h};
					w->layout.x = CLAMP(w->layout.x, o->windowed.x,
					                    o->windowed.x + MAX(0, o->windowed.width-w->layout.width));
					w->layout.y = MAX(w->layout.y, o->windowed.y+titlebar_height+FRAME);
					overview_move(s, w, dest);
					goto finish;
				}
				if (w->space != o->active) {
					unpair(w);
					replace_window(w);
					w->space = o->active;
					if (scroll_mode)
						scroll_insert(w, o->active->focused);
					seat_focus_window(s, w);
					s->warp = false;
				}
				if (scroll_mode)
					goto finish;
				if (s->op_title) {
					struct Window *target = tab_target(w, s);
					if (target) {
						stack_window(w, target);
						joined = same_stack(w, target);
						goto finish;
					}
				}
				if (canvas_grid)
					goto finish;
				w->layout.y = MAX(w->layout.y, o->windowed.y + (w->csd && !w->stack_id ? 0 : titlebar_height) + FRAME);
				enum Snap target = fixed_size(w) ? FREE : snap_at(o->real, s->pointer_x, s->pointer_y);
				if (target != FREE) {
					w->layout = (struct Rect){s->op_start_x, s->op_start_y,
						s->op_start_w, s->op_start_h};
					if (w->layout.x < o->windowed.x || w->layout.y < o->windowed.y ||
					    w->layout.x >= o->windowed.x + o->windowed.width ||
					    w->layout.y >= o->windowed.y + o->windowed.height)
						float_window(w);
					set_snap(w, target);
				}
			}
		}
	}
finish:
	if (s->op_release) {
		if (s->op_detach && same_stack(w, s->op_detach)) {
			s->op_window = NULL;
			seat_focus_window(s, s->op_detach);
			s->warp = false;
		}
		s->op_detach = NULL;
		if (in_strip(w) && s->dragged && !s->op_edges) {
			struct Window *target = s->op_title ? tab_target(w, s) : NULL;
			if (target)
				stack_window(w, target);
			else
				scroll_drop(w, s->pointer_x, s->pointer_y, true);
		}
		if (mosaic && w && s->dragged) {
			if (s->op_edges)
				w->preferred = w->layout;
			else if (w->snap == FREE)
				mosaic_drop(w, s->pointer_x, s->pointer_y);
		}
		bool settle = false;
		if (w && s->dragged && canvas_window(w)) {
			settle = !s->op_edges && !joined && !wm.locked &&
			         camera_allowed(s, active_on_output(w->space));
			if (!s->aligned && !s->op_edges && !joined)
				canvas_drop(w);
			s->reveal_focus = false;
		}
		history_end(s);
		if (s->op_started)
			river_seat_v1_op_end(s->obj);
		s->op_window = NULL;
		s->op_started = s->op_release = s->dragged = false;
		// Release the grab first so the window travels with the viewport.
		if (settle)
			canvas_settle(w);
	}
}

// Perform the main, per-Space, manage sequence logic
extern void manage_space(struct Space *space) {
	struct Output *output = active_on_output(space);
	if (output == NULL)
		return;

	if (scroll_mode)
		scroll_layout(space, output->windowed);
	else if (!mosaic && !canvas_grid && space->layout != NULL)
		space->layout(space, output->windowed);

	struct Window *window;
	wl_list_for_each(window, &wm.windows, link) {
		if (window->space != space || window->minimized || window->tab_hidden)
			continue;
		if (window->fullscreen && window->space->focused != window)
			unfullscreen_window(window);
		if (window->fullscreen)
			continue;
		if (window->floating) {
			if (window->snap != FREE && (!mosaic || window->snap == MAXIMIZE))
				window->layout = snap_rect(output->windowed, window->snap, window->csd && !window->stack_id);
			bool max = is_maximized(window);
			if (max != window->maximized) {
				if (max) river_window_v1_inform_maximized(window->obj);
				else river_window_v1_inform_unmaximized(window->obj);
				window->maximized = max;
			}
		}
		if (!valid_rect(window->layout))
			continue;
		// Keep a title handle reachable after workspace moves or output changes.
		if (!canvas_window(window) && !in_strip(window) && window->floating && window->snap == FREE && !window->float_requested) {
			struct Seat *seat;
			bool moving = false;
			wl_list_for_each(seat, &wm.seats, link)
				if (seat->op_window == window) moving = true;
			if (!moving) {
				struct Rect b = snap_rect(output->windowed, MAXIMIZE, window->csd && !window->stack_id);
				struct Rect *r = &window->layout;
				r->width = MIN(b.width, r->width);
				r->height = MIN(b.height, r->height);
				r->x = MAX(b.x, MIN(r->x, b.x + b.width - r->width));
				r->y = MAX(b.y, MIN(r->y, b.y + b.height - r->height));
			}
		}
		if (window->csd)
			river_window_v1_use_csd(window->obj);
		else
			river_window_v1_use_ssd(window->obj);
		river_window_v1_set_tiled(window->obj,
				(window->floating && window->snap == FREE) ? 0 : 15);
		// Leave the first natural size up to the client. A dialog can change
		// its own size when switching pages, even if its edges are fixed.
		if (window->floating && window->snap == FREE && !window->float_requested)
			window->layout = constrain_size(window, window->layout, 0);
		river_window_v1_propose_dimensions(window->obj,
				window->layout.width,
				window->layout.height);
	}
}

// Perform the main, per-Space, render sequence logic
extern void render_space(struct Space *space) {
	struct Output *output = active_on_output(space);
	bool peer = !output;
	if (peer) {
		struct Output *o;
		wl_list_for_each(o, &wm.outputs, link) {
			if (space->uid && o->slide_peer == space->uid) {
				output = o;
				break;
			}
		}
		if (!output)
			return;
	}
	step_view(space);
	int dx = output->swipe_x + (peer ? output->peer_x : 0);
	int dy = output->swipe_y + (peer ? output->peer_y : 0);
	struct Rect b = output->windowed;
	// Clip each moving page to its own slice of the output. Offscreen
	// strip windows cannot sneak onto the neighbouring page.
	struct Rect clip = b;
	if (output->slide_peer) {
		clip.x += MAX(0, dx);
		clip.y += MAX(0, dy);
		clip.width -= abs(dx);
		clip.height -= abs(dy);
		if (clip.width <= 0 || clip.height <= 0)
			return;
	}
	if (peer && space->output && space->output != output) {
		dx += b.x-space->output->windowed.x;
		dy += b.y-space->output->windowed.y;
	}
	struct Window *window;
	wl_list_for_each(window, &wm.windows, link) {
		if (window->space != space || window->minimized || window->tab_hidden || !valid_rect(window->layout) ||
		    (peer && window->fullscreen))
			continue;
		int x = window->layout.x, y = window->layout.y;
		animate_position(window, &x, &y);
		if (!window->fullscreen) {
			x += dx;
			y += dy;
		}
		if ((canvas_window(window) && !canvas_held(window)) || in_strip(window)) {
			x += space->shift_x;
			y += space->shift_y;
		}
		if (!window->fullscreen && (canvas_window(window) || in_strip(window) || output->slide_peer) &&
		    (x+window->layout.width+FRAME <= clip.x || x-FRAME >= clip.x+clip.width ||
		     y+window->layout.height+FRAME <= clip.y || y-titlebar_height-FRAME >= clip.y+clip.height))
			continue;
		if (window->raise && window->space->focused == window) {
			river_node_v1_place_top(window->node);
			// Bring the linked frames forward without changing another seat's
			// keyboard focus or selecting a different tab in a peer stack.
			if (window->group && !window->pair_paused) {
				struct Window *p;
				wl_list_for_each(p, &wm.windows, link) {
					if (p != window && p->space == space && !p->minimized &&
					    !p->tab_hidden && same_group(window, p))
						river_node_v1_place_below(p->node, window->node);
				}
			}
		}
		window->raise = false;
		render_frame(window);
		river_window_v1_show(window->obj);
		// Move the entire node, including decorations, without changing
		// layout geometry or sending intermediate sizes to clients.
		bool moving = x != window->layout.x || y != window->layout.y;
		if (!window->fullscreen && (canvas_window(window) || in_strip(window) || output->slide_peer || moving)) {
			river_window_v1_set_clip_box(window->obj, clip.x-x, clip.y-y, clip.width, clip.height);
			window->transition_clipped = true;
		} else if (window->transition_clipped) {
			river_window_v1_set_clip_box(window->obj, 0, 0, 0, 0);
			window->transition_clipped = false;
		}
		river_node_v1_set_position(window->node, x, y);
	}
}
