// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include <math.h>
#include "jrwm.h"

// The live canvas uses client dimensions. The map has its own visual scale.
int canvas_grid;

bool canvas_window(struct Window *w) {
	return canvas_grid && !w->tab_hidden && w->floating && w->snap == FREE && !w->fullscreen && !w->float_requested;
}

bool canvas_offscreen(struct Window *w) {
	if (!canvas_window(w) || !active_on_output(w->space))
		return false;
	struct Rect b = w->space->output->windowed, r = w->layout;
	return r.x + r.width + FRAME <= b.x || r.x - FRAME >= b.x + b.width ||
	       r.y + r.height + FRAME <= b.y || r.y - titlebar_height - FRAME >= b.y + b.height;
}

int canvas_snap(int n) {
	if (!canvas_grid)
		return n;
	int64_t v = CLAMP(n, -100000000, 100000000);
	return (v + (v < 0 ? -1 : 1) * (canvas_grid/2)) / canvas_grid * canvas_grid;
}

// Include server-side borders and the title bar when reserving space.
static struct Rect footprint(struct Window *w, struct Rect r) {
	int title = w->csd && !w->stack_id ? 0 : titlebar_height;
	return (struct Rect){r.x-FRAME, r.y-FRAME-title, r.width+2*FRAME, r.height+2*FRAME+title};
}

static int grid_up(int n) {
	return ((int64_t)n + (n > 0 ? canvas_grid-1 : 0)) / canvas_grid * canvas_grid;
}

static bool neighbour(struct Window *w, struct Window *other) {
	return other != w && other->space == w->space && canvas_window(other) &&
	       other->layout.width > 0 && other->layout.height > 0;
}

// Follow facing frame edges, never an overlap or just a touching corner.
// Include the extra rounding introduced by automatic grid placement.
static bool beside(struct Rect a, struct Rect b, int side) {
	int gap;
	if (side < 2) {
		if (MIN(a.y+a.height, b.y+b.height) <= MAX(a.y, b.y))
			return false;
		gap = side == 0 ? a.x-b.x-b.width : b.x-a.x-a.width;
	} else {
		if (MIN(a.x+a.width, b.x+b.width) <= MAX(a.x, b.x))
			return false;
		gap = side == 2 ? a.y-b.y-b.height : b.y-a.y-a.height;
	}
	return gap >= 0 && gap <= MAX(magnet_distance, MAX(10, tiled_margin)+canvas_grid);
}

struct Shift {
	struct Window *window;
	struct Rect frame;
	int dx, dy;
};

// Resolve both axes from the same geometry. Each frame can be reached by
// several paths through a cluster but must move at most once per axis.
void canvas_resize(struct Window *w, struct Rect next) {
	struct Rect a = footprint(w, w->layout), b = footprint(w, next);
	// Left, right, top and bottom edge travel in logical pixels.
	int delta[] = {b.x-a.x, b.x+b.width-a.x-a.width, b.y-a.y, b.y+b.height-a.y-a.height};
	if (!delta[0] && !delta[1] && !delta[2] && !delta[3])
		return;
	int n = 1;
	g_autofree struct Shift *items = g_new0(struct Shift, wl_list_length(&wm.windows)+1);
	items[0] = (struct Shift){.window=w, .frame=a};
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (!neighbour(w, p) || p->minimized || p->pair_paused ||
		    (canvas_held(p) && !same_group(w, p)))
			continue;
		items[n++] = (struct Shift){.window=p, .frame=footprint(p, p->layout)};
	}
	g_autofree int *queue = g_new(int, n);
	for (int side = 0; side < 4; side++) {
		if (!delta[side])
			continue;
		int count = 1;
		queue[0] = 0;
		for (int j = 0; j < count; j++) {
			struct Shift *from = &items[queue[j]];
			for (int i = 1; i < n; i++) {
				struct Shift *to = &items[i];
				int *shift = side < 2 ? &to->dx : &to->dy;
				// Move a neighboring group as a unit, unless the
				// resized window itself owns that group.
				bool linked = j && same_group(from->window, to->window) &&
				              !same_group(w, to->window);
				if (*shift || (!linked && !beside(from->frame, to->frame, side)))
					continue;
				*shift = delta[side];
				queue[count++] = i;
			}
		}
	}
	for (int i = 1; i < n; i++) {
		struct Shift *s = &items[i];
		p = s->window;
		if (!s->dx && !s->dy)
			continue;
		p->layout.x += s->dx;
		p->layout.y += s->dy;
	}
	w->canvas_restore = (struct Rect){0};
	w->layout = next;
}

// Keep the window floating. A relative restore position follows pans,
// group moves and resizes of adjacent windows without special handling.
void canvas_maximize(struct Window *w, bool expand) {
	struct Output *o = active_on_output(w->space);
	if (!canvas_window(w) || !o || expand == (w->canvas_restore.width > 0))
		return;
	if (expand) {
		struct Rect target = snap_rect(o->windowed, MAXIMIZE, w->csd && !w->stack_id);
		target = constrain_size(w, target, 0);
		struct Rect saved = w->layout;
		saved.x -= target.x;
		saved.y -= target.y;
		canvas_resize(w, target);
		w->canvas_restore = saved;
	} else {
		struct Rect target = w->canvas_restore;
		target.x += w->layout.x;
		target.y += w->layout.y;
		canvas_resize(w, constrain_size(w, target, 0));
		w->canvas_restore = (struct Rect){0};
	}
}

static bool available(struct Window *w, struct Rect r, int gap) {
	r = footprint(w, r);
	struct Window *other;
	wl_list_for_each(other, &wm.windows, link) {
		if (!neighbour(w, other))
			continue;
		struct Rect a = footprint(other, other->layout);
		if (r.x < a.x+a.width+gap && a.x < r.x+r.width+gap &&
		    r.y < a.y+a.height+gap && a.y < r.y+r.height+gap)
			return false;
	}
	return true;
}

static struct Rect enclosing(struct Rect a, struct Rect b) {
	int x = MIN(a.x, b.x), y = MIN(a.y, b.y);
	return (struct Rect){x, y, MAX(a.x+a.width, b.x+b.width)-x,
	                           MAX(a.y+a.height, b.y+b.height)-y};
}

// Grow the bounds of the local group only. A window parked far away on
// the same canvas must not pull new windows towards it.
static struct Rect cluster(struct Window *w, struct Rect bounds, int gap) {
	bool changed;
	do {
		changed = false;
		struct Window *p;
		wl_list_for_each(p, &wm.windows, link) {
			if (!neighbour(w, p))
				continue;
			struct Rect a = footprint(p, p->layout);
			struct Rect next = enclosing(bounds, a);
			if (next.width > bounds.width+a.width+gap || next.height > bounds.height+a.height+gap)
				continue;
			if (next.width > bounds.width || next.height > bounds.height) {
				bounds = next;
				changed = true;
			}
		}
	} while (changed);
	return bounds;
}

static double square(double n) {
	return n*n;
}

// Measure distances in window sizes so wide terminals don't always grow
// vertically. Extending an already long side costs more than filling a gap.
static double placement_cost(struct Rect r, struct Rect origin, struct Rect group, struct Output *o) {
	double width = (origin.width+r.width)/2., height = (origin.height+r.height)/2.;
	double dx = r.x-origin.x+(r.width-origin.width)/2.;
	double dy = r.y-origin.y+(r.height-origin.height)/2.;
	double focus = square(dx/width)+square(dy/height);
	struct Rect next = enclosing(group, r);
	double growth = square(next.width/width)-square(group.width/width)
	              + square(next.height/height)-square(group.height/height);
	double pan = 0;
	if (o) {
		struct Rect b = o->windowed;
		int px = MAX(0, MAX(b.x-r.x, r.x+r.width-b.x-b.width));
		int py = MAX(0, MAX(b.y-r.y, r.y+r.height-b.y-b.height));
		pan = square(px/width)+square(py/height);
	}
	return focus + 0.6*growth + 0.25*pan;
}

void canvas_place(struct Window *w, struct Window *anchor) {
	if (!canvas_window(w) || w->layout.width <= 0 || w->layout.height <= 0)
		return;
	int gap = MAX(10, tiled_margin);
	canvas_drop(w);
	struct Rect r = w->layout;
	struct Output *o = active_on_output(w->space);
	int gx = o ? o->canvas_x % canvas_grid : 0;
	int gy = o ? o->canvas_y % canvas_grid : 0;
	if (anchor && !neighbour(w, anchor))
		anchor = NULL;
	if (!anchor && available(w, r, gap))
		return;

	struct Rect origin = anchor ? footprint(anchor, anchor->layout) : footprint(w, r);
	struct Rect group = cluster(w, origin, gap+canvas_grid);
	int title = w->csd && !w->stack_id ? 0 : titlebar_height;
	double best = G_MAXDOUBLE;
	struct Window *other;
	wl_list_for_each(other, &wm.windows, link) {
		if (!neighbour(w, other))
			continue;
		struct Rect a = footprint(other, other->layout);
		// Along each edge, align either end or centre the new frame.
		// Round outwards on the perpendicular axis to preserve the gap.
		int x = a.x+FRAME+gx, y = a.y+FRAME+title+gy;
		int dx = a.width-r.width-2*FRAME, dy = a.height-r.height-2*FRAME-title;
		int right = grid_up(x+a.width+gap), left = -grid_up(r.width+2*FRAME+gap-x);
		int below = grid_up(y+a.height+gap), above = -grid_up(r.height+2*FRAME+title+gap-y);
		for (int i = 0; i < 3; i++) {
			int aligned_x = canvas_snap(x+dx*i/2), aligned_y = canvas_snap(y+dy*i/2);
			int xs[] = {right, aligned_x, left, aligned_x};
			int ys[] = {aligned_y, below, aligned_y, above};
			for (int side = 0; side < 4; side++) {
				r.x = xs[side]-gx;
				r.y = ys[side]-gy;
				double score = placement_cost(footprint(w, r), origin, group, o);
				if (score < best && available(w, r, gap)) {
					w->layout = r;
					best = score;
				}
			}
		}
	}
}

// Keep the ordinary spaces alive while their windows share one canvas per
// output. Restore the original assignments before allowing spaces to shrink.
void canvas_sync(int previous_grid) {
	struct Window *w;
	struct Seat *seat;
	if (!canvas_grid && !previous_grid)
		return;
	if (!canvas_grid)
		wl_list_for_each(seat, &wm.seats, link)
			camera_release(seat);
	wl_list_for_each(w, &wm.windows, link) {
		if (!canvas_grid) {
			w->canvas_anchor = NULL;
			w->canvas_restore = (struct Rect){0};
			if (!w->home)
				continue;
			if (w->space->focused == w && w->space != w->home)
				w->space->focused = NULL;
			w->space = w->home;
			w->home = NULL;
			w->floating = w->home_floating;
			w->snap = w->home_snap;
			w->return_to_tile = w->home_return;
			w->restore = w->home_restore;
			if (w->home_layout.width > 0)
				w->layout = w->home_layout;
			if (!w->space->focused && !w->minimized && !w->tab_hidden)
				w->space->focused = w;
			continue;
		}
		bool place = false;
		if (!previous_grid) {
			w->home = w->space;
			w->home_layout = w->layout;
			w->home_restore = w->restore;
			w->home_floating = w->floating;
			w->home_snap = w->snap;
			w->home_return = w->return_to_tile;
			if (w->snap == MAXIMIZE && w->floating) {
				if (w->restore.width > 0) {
					w->canvas_restore = w->restore;
					w->canvas_restore.x -= w->layout.x;
					w->canvas_restore.y -= w->layout.y;
				}
				w->snap = FREE;
			} else if (!w->floating) {
				if (w->restore.width > 0)
					w->layout = w->restore;
				w->snap = FREE;
			}
			w->floating = true;
			w->return_to_tile = false;
			if (w->layout.width <= 0) {
				w->layout = (struct Rect){0};
				w->float_requested = true;
			}
		}
		if (!active_on_output(w->space) && !wl_list_empty(&wm.outputs)) {
			struct Output *o = w->space->output;
			if (!o)
				o = wl_container_of(wm.outputs.next, o, link);
			if (w->space->focused == w)
				w->space->focused = NULL;
			w->space->layout_state = NULL;
			w->space = o->active;
			place = true;
		}
		// Keep magnetic gaps exact, even when they fall between grid lines.
		if (w->group && !w->pair_paused)
			continue;
		if (previous_grid != canvas_grid && canvas_window(w)) {
			canvas_drop(w);
		} else if (place) {
			canvas_place(w, NULL);
		}
	}
	if (!canvas_grid) {
		// Split off hidden tabs returning to another workspace before
		// checking their group's remaining members.
		struct Window *p;
		wl_list_for_each(w, &wm.windows, link) {
			if (!w->tab_hidden)
				continue;
			wl_list_for_each(p, &wm.windows, link)
				if (!p->tab_hidden && p->space != w->space && same_stack(w, p)) {
					unpair(w);
					if (!w->space->focused && !w->minimized)
						w->space->focused = w;
					break;
				}
		}
		wl_list_for_each(w, &wm.windows, link) {
			if (!w->group)
				continue;
			wl_list_for_each(p, &wm.windows, link)
				if (w->group == p->group && w->space != p->space) {
					leave_group(w);
					break;
				}
		}
	}
	// Wait for all former tiles to have their canvas dimensions. Keep the
	// focused client stationary while resolving collisions around it.
	if (canvas_grid && !previous_grid)
		wl_list_for_each(w, &wm.windows, link)
			if (w != w->space->focused && (!w->group || w->pair_paused))
				canvas_place(w, NULL);
	wl_list_for_each(seat, &wm.seats, link) {
		if (canvas_grid && !active_on_output(seat->focused) && seat->focused->output)
			seat->focused = seat->focused->output->active;
		if (seat->focused_window && seat->focused_window->space != seat->focused)
			seat->focused_window = seat->focused->focused;
		if (!previous_grid && seat_window(seat))
			seat->warp = true;
	}
}

void canvas_move(struct Window *w, int x, int y) {
	int dx = x-w->layout.x, dy = y-w->layout.y;
	if (w->group && !w->pair_paused) {
		struct Window *p;
		wl_list_for_each(p, &wm.windows, link) {
			if (p == w || !same_group(w, p) || p->space != w->space || p->tab_hidden)
				continue;
			p->layout.x += dx;
			p->layout.y += dy;
		}
	}
	w->layout.x = x;
	w->layout.y = y;
}

// Only grid the final position, so the pointer stays attached during a drag.
void canvas_drop(struct Window *w) {
	if (!canvas_window(w))
		return;
	struct Output *o = active_on_output(w->space);
	int x = o ? o->canvas_x % canvas_grid : 0;
	int y = o ? o->canvas_y % canvas_grid : 0;
	canvas_move(w, canvas_snap(w->layout.x+x)-x, canvas_snap(w->layout.y+y)-y);
}

bool canvas_held(struct Window *w) {
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->op_window == w || same_group(w, seat->op_window) ||
		    (seat->view.mode == VIEW_CANVAS && (seat->view.drag == w || same_group(w, seat->view.drag))))
			return true;
	return false;
}

static void translate(struct Space *space, int dx, int dy, bool smooth) {
	if (!canvas_grid || !space)
		return;
	struct Output *o = active_on_output(space);
	if (o) {
		if (smooth)
			shift_view(space, dx, dy);
		else
			space->shift_start = space->shift_x = space->shift_y = 0;
		o->canvas_x += dx;
		o->canvas_y += dy;
	}
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space == space && w->pair_paused) {
			w->pair_home.x -= dx;
			w->pair_home.y -= dy;
		}
		if (w->space != space || !canvas_window(w) || canvas_held(w))
			continue;
		w->layout.x = CLAMP(w->layout.x - dx, -100000000, 100000000);
		w->layout.y = CLAMP(w->layout.y - dy, -100000000, 100000000);
	}
}

static void pan(struct Space *space, int dx, int dy, bool smooth) {
	translate(space, dx, dy, smooth);
	struct Output *lead = active_on_output(space), *peer;
	if (!lead || !lead->pilot || !lead->pilot->receive_windows || wm.locked)
		return;
	wl_list_for_each(peer,&wm.outputs,link)
		if (peer->follow == lead && peer->active)
			translate(peer->active, dx, dy, smooth);
}

void canvas_pan(struct Space *space, int dx, int dy) {
	pan(space, canvas_snap(dx), canvas_snap(dy), false);
}

void canvas_swipe(struct Space *space, int dx, int dy) {
	// Take over from the last painted frame without snapping to the grid.
	if (space && (dx || dy))
		pan(space, dx-space->shift_x, dy-space->shift_y, false);
}

// Ramp up over the outer 48 pixels. Preserve fractional travel between
// frames so speed depends on elapsed time, not compositor refresh rate.
static double edge_speed(int position, int size) {
	int distance = MIN(position, size-1-position);
	double depth = CLAMP(1. - distance/48., 0., 1.);
	return (position < size/2 ? -1200. : 1200.) * depth * depth;
}

// Keep the grabbed window under the pointer while the rest of the canvas
// scrolls. Pointer deltas are cumulative, so never offset the grab origin.
bool canvas_edge_pan(struct Seat *s, int64_t now) {
	struct Navigation *v = &s->view;
	bool map = v->mode == VIEW_CANVAS && v->pressed && v->moved && v->drag;
	struct Window *w = map ? v->drag : s->op_window;
	if (!canvas_grid || wm.locked || !w || !canvas_window(w) ||
	    (!map && (!s->dragged || s->op_edges || s->op_release)))
		return false;
	struct Output *o = active_on_output(w->space);
	if (!camera_allowed(s,o) || (map ? s->focused != w->space : pointer_output(s) != o))
		return false;
	struct Rect b = o->windowed;
	double vx = edge_speed(map ? s->x : s->pointer_x-b.x, b.width);
	double vy = edge_speed(map ? s->y : s->pointer_y-b.y, b.height);
	if (!vx && !vy) {
		s->edge_time = 0;
		return false;
	}
	if (!s->edge_time) {
		s->edge_x = s->edge_y = 0;
		s->edge_time = now;
		return true;
	}
	double dt = CLAMP(now-s->edge_time, 0, 40000) / 1000000.;
	s->edge_time = now;
	double scale = map ? v->scale : 1.;
	s->edge_x += vx*dt/scale;
	s->edge_y += vy*dt/scale;
	int dx = round(s->edge_x), dy = round(s->edge_y);
	s->edge_x -= dx;
	s->edge_y -= dy;
	if (map) {
		dx = CLAMP(w->layout.x+dx, -100000000, 100000000)-w->layout.x;
		dy = CLAMP(w->layout.y+dy, -100000000, 100000000)-w->layout.y;
		v->x += dx;
		v->y += dy;
		v->origin_x += dx;
		v->origin_y += dy;
		canvas_move(w, w->layout.x+dx, w->layout.y+dy);
	} else if (dx || dy) {
		pan(w->space, dx, dy, false);
	}
	return true;
}

// Use work-area coordinates, independent of the window placement grid.
static int reveal_axis(int start, int spare, bool drop, int *spring) {
	if (spare <= 0)
		return start;
	if (!drop && start > 0 && start < spare)
		return 0;
	int inset = MIN(32, spare/2);
	int delta = start - CLAMP(start, inset, spare-inset);
	if (drop)
		*spring = CLAMP(delta, -inset, inset);
	return delta;
}

static void reveal(struct Window *w, bool drop) {
	struct Output *o = active_on_output(w->space);
	if (!o || !canvas_window(w))
		return;
	struct Rect b = o->windowed, r = footprint(w, w->layout);
	int sx = 0, sy = 0;
	int dx = reveal_axis(r.x-b.x, b.width-r.width, drop, &sx);
	int dy = reveal_axis(r.y-b.y, b.height-r.height, drop, &sy);
	if (dx || dy) {
		pan(w->space, dx, dy, true);
		w->space->spring_x = sx;
		w->space->spring_y = sy;
	}
}

void canvas_reveal(struct Window *w) {
	reveal(w, false);
}

void canvas_settle(struct Window *w) {
	reveal(w, true);
}

// Map navigation never requests a display scale or changes client sizes.
bool canvas_pinch_map(struct Seat *seat, double factor) {
	struct Navigation *v = &seat->view;
	if (!canvas_grid || wm.locked || seat->op_window || v->mode != VIEW_CANVAS ||
	    v->pressed || !isfinite(factor) || factor <= 0)
		return false;
	struct Output *o = pointer_output(seat);
	if (!camera_allowed(seat, o) || seat->focused != o->active)
		return false;
	struct Rect b = o->windowed;
	canvas_zoom(v, factor, seat->pointer_x-b.x-b.width/2, seat->pointer_y-b.y-b.height/2);
	return true;
}

// Output changes are expensive. Request absolute eighth steps relative to
// the user's scale and wait for River's actual logical size before panning.
void binding_canvas_zoom(struct Seat *seat, union Arg arg) {
	if (!canvas_grid || wm.locked || seat->op_window || !seat->focused)
		return;
	struct Output *o = active_on_output(seat->focused);
	if (!camera_allowed(seat, o) || !o->real.width)
		return;
	if (!o->zoom_base_width)
		o->zoom_base_width = o->real.width;
	o->zoom_step = arg.i ? CLAMP(o->zoom_step+arg.i, -2, 4) : 0;
}

void canvas_viewport(struct Output *o) {
	struct Rect old = o->viewport, now = o->real;
	o->viewport = now;
	o->ui_scale = 1.;
	if (!canvas_grid) {
		o->zoom_step = o->zoom_base_width = 0;
		o->canvas_x = o->canvas_y = 0;
		return;
	}
	if (!old.width || !now.width)
		return;
	int dx = old.x-now.x, dy = old.y-now.y;
	int cx = 0, cy = 0;
	if (o->zoom_base_width) {
		o->ui_scale = (double)o->zoom_base_width/now.width;
		// Subtract rounded centers so repeated steps and resets never drift.
		cx = old.width/2 - now.width/2;
		cy = old.height/2 - now.height/2;
		if (cx || cy) {
			int64_t until = g_get_monotonic_time()+500000;
			struct Window *w;
			wl_list_for_each(w, &wm.windows, link)
				if (w->space == o->active && canvas_window(w) && !canvas_held(w))
					w->scale_change_until = until;
		}
		if (!o->zoom_step && now.width == o->zoom_base_width)
			o->zoom_base_width = 0;
	}
	if (dx || dy || cx || cy) {
		translate(o->active, dx+cx, dy+cy, false);
		o->canvas_x -= dx;
		o->canvas_y -= dy;
	}
}

// Keep the point under the cursor stationary as the map scale changes.
void canvas_zoom(struct Navigation *v, double factor, int dx, int dy) {
	double scale = CLAMP(v->scale * factor, 0.000001, 2.);
	v->x = CLAMP(v->x + dx*(1/v->scale - 1/scale), -1e8, 1e8);
	v->y = CLAMP(v->y + dy*(1/v->scale - 1/scale), -1e8, 1e8);
	v->scale = scale;
}

void canvas_fit(struct Seat *seat) {
	struct Navigation *v = &seat->view;
	struct Rect b = seat->focused->output->windowed;
	int left = b.x, top = b.y, right = b.x+b.width, bottom = b.y+b.height;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != seat->focused || !canvas_window(w))
			continue;
		left = MIN(left, w->layout.x);
		top = MIN(top, w->layout.y);
		right = MAX(right, w->layout.x+w->layout.width);
		bottom = MAX(bottom, w->layout.y+w->layout.height);
	}
	v->x = (right+left)/2.;
	v->y = (top+bottom)/2.;
	v->scale = MIN(0.65, MIN(MAX(1, b.width-96)/(double)MAX(1, right-left),
	                         MAX(1, b.height-160)/(double)MAX(1, bottom-top)));
}

// Arrange a linked group in one cell using its entire decorated footprint.
void canvas_arrange(struct Seat *seat) {
	struct Cell {
		struct Window *lead;
		struct Rect bounds;
	};
	g_autofree struct Cell *cells = g_new0(struct Cell, wl_list_length(&wm.windows));
	struct Window *w;
	int n = 0, width = 0, height = 0;
	int spacing = MAX(48, tiled_margin + 2*FRAME + canvas_grid);
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != seat->focused || !canvas_window(w) || canvas_held(w))
			continue;
		int i = n;
		if (w->group && !w->pair_paused) {
			i = 0;
			while (i < n && !same_group(w, cells[i].lead))
				i++;
		}
		struct Rect r = footprint(w, w->layout);
		if (i == n)
			cells[n++] = (struct Cell){w, r};
		else
			cells[i].bounds = enclosing(cells[i].bounds, r);
		width = MAX(width, cells[i].bounds.width + spacing);
		height = MAX(height, cells[i].bounds.height + spacing);
	}
	if (!n)
		return;
	int cols = 1;
	while (cols * cols < n)
		cols++;
	struct Rect b = seat->focused->output->windowed;
	int rows = (n+cols-1)/cols;
	for (int i = 0; i < n; i++) {
		w = cells[i].lead;
		int x = b.x + (b.width - cols*width)/2 + i%cols*width + 24;
		int y = b.y + (b.height - rows*height)/2 + i/cols*height + 24;
		canvas_move(w, x+w->layout.x-cells[i].bounds.x, y+w->layout.y-cells[i].bounds.y);
		canvas_drop(w);
	}
	canvas_fit(seat);
}

void binding_pan(struct Seat *seat, union Arg arg) {
	if (!canvas_grid || wm.locked || !seat->focused || !camera_allowed(seat,active_on_output(seat->focused)))
		return;
	struct Rect b = seat->focused->output->windowed;
	int dx = arg.i == RIVER_WINDOW_V1_EDGES_RIGHT ? 1 : arg.i == RIVER_WINDOW_V1_EDGES_LEFT ? -1 : 0;
	int dy = arg.i == RIVER_WINDOW_V1_EDGES_BOTTOM ? 1 : arg.i == RIVER_WINDOW_V1_EDGES_TOP ? -1 : 0;
	if (seat->view.mode == VIEW_CANVAS) {
		seat->view.x = CLAMP(seat->view.x + dx*b.width/(4*seat->view.scale), -1e8, 1e8);
		seat->view.y = CLAMP(seat->view.y + dy*b.height/(4*seat->view.scale), -1e8, 1e8);
	} else if (!seat->view.mode) {
		canvas_pan(seat->focused, dx*b.width/2, dy*b.height/2);
	}
}

// A River output has a single scene. Pilots coordinate input on separate
// displays, without intercepting or remapping physical pointer coordinates.
bool camera_allowed(struct Seat *s, struct Output *o) {
	return o && (!o->pilot || o->pilot == s) && (!s->camera || s->camera == o);
}

void camera_release(struct Seat *s) {
	if (s->camera) {
		struct Output *o;
		wl_list_for_each (o, &wm.outputs, link)
			if (o->follow == s->camera)
				o->follow = NULL;
		s->camera->pilot = NULL;
		s->camera->follow = NULL;
		s->camera = NULL;
	}
	s->receive_windows = false;
}

bool camera_link(struct Seat *s, struct Output *lead) {
	if (wm.locked || !canvas_grid || !s->focused)
		return false;
	struct Output *o = active_on_output(s->focused);
	if (!camera_allowed(s, o) || o == lead ||
	    (lead && (!lead->pilot || lead->follow || !lead->pilot->receive_windows)))
		return false;
	struct Output *peer;
	wl_list_for_each (peer, &wm.outputs, link)
		if (peer->follow == o)
			peer->follow = NULL;
	o->pilot = s;
	s->camera = o;
	o->follow = lead;
	return true;
}

bool handoff(struct Seat *from, struct Seat *to) {
	struct Window *w = seat_window(from);
	if (!canvas_grid || wm.locked || !to || to == from || !to->receive_windows || !to->camera ||
	    !from->camera || to->op_window || from->op_window || !w || w->space != from->camera->active ||
	    !canvas_window(w))
		return false;
	if (canvas_held(w))
		return false;
	struct Seat *s;
	wl_list_for_each (s, &wm.seats, link)
		if (s != from && seat_window(s) == w)
			return false;
	history_begin(from);
	unpair(w);
	replace_window(w);
	w->space = to->camera->active;
	float_window(w);
	canvas_place(w, seat_window(to));
	seat_focus_window(to, w);
	history_end(from);
	return true;
}
