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

#include <stdio.h>
#include <stdlib.h>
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

	// Fallback: make a new space to use!  This may cause problems
	// with the "nth-space" bindings, but it's better than segfaults.
	space = create_space();
	output->active = space;
	space->output = output;
	wl_list_insert(&wm.spaces, &space->link);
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

// Find a Space for this Window to be in
extern void place_window(struct Window *window) {
	struct Seat *seat = wm.last_seat;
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
	window->space->focused = window;
	window->raise = true;
	if (seat)
		seat_focus_window(seat, window);
}

void float_window(struct Window *window) {
	struct Output *output = active_on_output(window->space);
	if (!output)
		return;
	struct Rect b = snap_rect(output->windowed, MAXIMIZE, window->csd);
	struct Rect *r = &window->layout;
	r->width = MIN(r->width, b.width);
	r->height = MIN(r->height, b.height);
	r->x = b.x + (b.width - r->width)/2;
	r->y = b.y + (b.height - r->height)/2;
}

void replace_window(struct Window *window) {
	struct Space *space = window->space;
	struct Window *w, *replacement = NULL;
	wl_list_for_each(w, &wm.windows, link) {
		if (w != window && w->space == space && !w->minimized) {
			replacement = w;
			break;
		}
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
		if (seat->op_window == window) {
			seat->op_window = NULL;
			seat->op_pending = false;
			seat->op_release = seat->op_started;
		}
		if (seat->focused_window == window)
			seat->focused_window = replacement;
	}
}

void minimize_window(struct Window *w) {
	w->minimized = true;
	w->exit_fullscreen = w->fullscreen;
	replace_window(w);
}

void set_snap(struct Window *w, enum Snap snap) {
	if (w->snap == snap)
		return;
	if (w->snap == FREE) {
		w->restore = w->layout;
		w->float_requested = false;
	}
	w->floating = true;
	w->snap = snap;
	if (snap == FREE) {
		w->layout = w->restore;
		w->float_requested = !w->layout.width;
	}
}

// Find a Space for this Seat to focus on
extern void place_seat(struct Seat *seat) {
	seat->focused = wl_container_of(wm.spaces.next, seat->focused, link);
}


// Space layout functions

// Monocle layout gives a single tiled window the whole bounds
extern void monocle_layout(struct Space *space, struct Rect bounds) {
	struct Window *window, *top = space->layout_state;
	if (space->focused != NULL && space->focused != top && !space->focused->floating) {
		top = space->focused;
		space->layout_state = space->focused;
	}
	wl_list_for_each(window, &wm.windows, link) {
		if (window->space != space || window->floating || window->minimized)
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
		window->layout = snap_rect(bounds, MAXIMIZE, window->csd);
	}
}

// Tiled layout performs tiling somewhat similar to that of dwm
extern void tiled_layout(struct Space *space, struct Rect bounds) {
	subtract_border(&bounds, tiled_output_padding);
	int count = 0, w = 0, rightwidth = bounds.width, stackheight = bounds.height;
	struct Window *window;
	wl_list_for_each(window, &wm.windows, link) {
		if (window->space == space && !window->floating && !window->minimized)
			count++;
	}
	int max_main_depth = space->tiled_max_depth;
	int cur_main_depth = MIN(count, max_main_depth);
	wl_list_for_each(window, &wm.windows, link) {
		if (window->space != space || window->floating || window->minimized)
			continue;
		if (window->maximized) {
			river_window_v1_inform_unmaximized(window->obj);
			window->maximized = false;
		}
		if (count == 1 || w < max_main_depth) {
			// Left side "main" windows
			window->layout = bounds;
			window->layout.height = stackheight / (cur_main_depth - w);
			if (count > max_main_depth)
				window->layout.width *= space->tiled_splitratio;
		} else {
			// Right side "stacked" windows
			window->layout.x = bounds.x + bounds.width - rightwidth;
			window->layout.width = rightwidth;
			window->layout.height = stackheight / (count - w);
		}

		window->layout.y = bounds.y + bounds.height - stackheight;
		stackheight -= window->layout.height + tiled_margin;

		if (w == max_main_depth - 1) { /* last window on "main" stack? */
			rightwidth -= window->layout.width + tiled_margin;
			stackheight = bounds.height;
		}

		window->layout = snap_rect(window->layout, MAXIMIZE, window->csd);
		w++;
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
		if (space->output != NULL &&
				space->output->active == space) {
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
	if (seat->focused_window != NULL && seat->focused_window->space == seat->focused)
		return seat->focused_window;
	return NULL;
}

void seat_focus_window(struct Seat *seat, struct Window *window) {
	if (window == NULL)
		return;
	wm.last_seat = seat;
	window->minimized = window->desktop_hidden = false;
	window->raise = true;
	seat->focused = window->space;
	seat->focused_window = window;
	window->space->focused = window;
}

extern void manage_seat_focus(struct Seat *seat) {
	if (!seat->cursor_set && seat->index >= 0) {
		char theme[32];
		snprintf(theme, sizeof theme, "mpx-seat-%d", seat->index + 1);
		river_seat_v1_set_xcursor_theme(seat->obj, theme, 24);
		seat->cursor_set = true;
	}

	// Change focus, if necessary
	if (seat->moved && seat->entered != NULL && !seat->op_started)
		seat_focus_window(seat, seat->entered);
	struct Window *focus = seat_window(seat);

	// Propagate focus information to River
	if (seat->focused->output != NULL)
		river_layer_shell_output_v1_set_default(seat->focused->output->ls);
	if (desktop_focus_menu(seat)) {
		seat->warp = false;
	} else if (focus != NULL && active_on_output(focus->space) && !seat->op_started)
		river_seat_v1_focus_window(seat->obj, focus->obj);
	else if (seat->op_window == NULL)
		river_seat_v1_clear_focus(seat->obj);

	// Un-fullscreen if there's a layer shell focused
	if (focus != NULL && focus->fullscreen && seat->ls_focused) {
		unfullscreen_window(focus);
	}

	// Warp the pointer to the focused window
	if (pointer_follows_focus && seat->warp && !seat->ls_focused &&
				seat->op_window == NULL) {
		struct Window *window = seat_window(seat);
		if (window != NULL) {
			int32_t x = window->layout.x + window->layout.width/2;
			int32_t y = window->layout.y + window->layout.height/2;
			river_seat_v1_pointer_warp(seat->obj, x, y);
		}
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
	if (!w || w->fullscreen || !valid_rect(w->layout) || s->op_started || s->op_pending)
		return;
	struct Seat *other;
	wl_list_for_each(other, &wm.seats, link)
		if (other->op_window == w)
			return;
	seat_focus_window(s, w);
	s->op_window = w;
	s->op_dx = s->op_dy = 0;
	s->op_start_x = w->layout.x;
	s->op_start_y = w->layout.y;
	s->op_start_w = w->layout.width;
	s->op_start_h = w->layout.height;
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

// Process the final cumulative motion before ending the grab and proposing sizes.
void manage_pointer_op(struct Seat *s) {
	struct Window *w = s->op_window;
	if (s->op_pending) {
		river_seat_v1_op_start_pointer(s->obj);
		s->op_pending = false;
		s->op_started = true;
	}
	int dx = s->op_dx, dy = s->op_dy;
	if (w && (s->dragged || abs(dx) >= 3 || abs(dy) >= 3)) {
		w->floating = true;
		bool snapped = w->snap != FREE;
		w->snap = FREE;
		w->float_requested = false;
		if (!s->dragged && !s->op_edges && snapped && w->restore.width > 0) {
			s->op_start_w = w->restore.width;
			s->op_start_h = w->restore.height;
			s->op_start_x = s->pointer_x - dx - s->op_start_w / 2;
			s->op_start_y = s->pointer_y - dy + (w->csd ? -TITLE / 2 : TITLE / 2);
		}
		s->dragged = true;
		s->last_title = NULL;
		struct Rect r = {s->op_start_x, s->op_start_y, s->op_start_w, s->op_start_h};
		if (s->op_edges) {
			w->layout = resize_rect(r, s->op_edges, dx, dy);
		} else {
			r.x += dx;
			r.y += dy;
			w->layout = r;
			struct Output *o = pointer_output(s);
			if (s->op_release && o) {
				if (w->space != o->active) {
					replace_window(w);
					w->space = o->active;
					seat_focus_window(s, w);
				}
				w->layout.y = MAX(r.y, o->windowed.y + (w->csd ? 0 : TITLE) + FRAME);
				enum Snap target = snap_at(o->real, s->pointer_x, s->pointer_y);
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
	if (s->op_release) {
		if (s->op_started)
			river_seat_v1_op_end(s->obj);
		s->op_window = NULL;
		s->op_started = s->op_release = s->dragged = false;
	}
}

// Perform the main, per-Space, manage sequence logic
extern void manage_space(struct Space *space) {
	struct Output *output = active_on_output(space);
	if (output == NULL)
		return;

	if (space->layout != NULL)
		space->layout(space, output->windowed);

	struct Window *window;
	wl_list_for_each(window, &wm.windows, link) {
		if (window->space != space || window->minimized)
			continue;
		if (window->fullscreen && window->space->focused != window)
			unfullscreen_window(window);
		if (window->fullscreen)
			continue;
		if (window->floating) {
			if (window->snap != FREE)
				window->layout = snap_rect(output->windowed, window->snap, window->csd);
			bool max = window->snap == MAXIMIZE;
			if (max != window->maximized) {
				if (max) river_window_v1_inform_maximized(window->obj);
				else river_window_v1_inform_unmaximized(window->obj);
				window->maximized = max;
			}
		}
		if (!valid_rect(window->layout))
			continue;
		// Keep a title handle reachable after workspace moves or output changes.
		if (window->floating && window->snap == FREE && !window->float_requested) {
			struct Seat *seat;
			bool moving = false;
			wl_list_for_each(seat, &wm.seats, link)
				if (seat->op_window == window) moving = true;
			if (!moving) {
				struct Rect b = snap_rect(output->windowed, MAXIMIZE, window->csd);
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
		river_window_v1_propose_dimensions(window->obj,
				window->layout.width,
				window->layout.height);
	}
}

// Perform the main, per-Space, render sequence logic
extern void render_space(struct Space *space) {
	struct Output *output = active_on_output(space);
	if (output == NULL)
		return;

	struct Window *window;
	wl_list_for_each(window, &wm.windows, link) {
		if (window->space != space || window->minimized || !valid_rect(window->layout))
			continue;
		if (window->raise && window->space->focused == window) {
			river_node_v1_place_top(window->node);
		}
		window->raise = false;
		render_frame(window);
		river_window_v1_show(window->obj);
		river_node_v1_set_position(window->node,
				window->layout.x, window->layout.y);
	}
}
