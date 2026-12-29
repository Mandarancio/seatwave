// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include <math.h>
#include "jrwm.h"

// The live canvas uses client dimensions. The map has its own visual scale.
int canvas_grid;

bool canvas_window(struct Window *w) {
	return canvas_grid && w->floating && w->snap == FREE && !w->fullscreen && !w->float_requested;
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
	int title = w->csd ? 0 : titlebar_height;
	return (struct Rect){r.x-FRAME, r.y-FRAME-title, r.width+2*FRAME, r.height+2*FRAME+title};
}

static int grid_up(int n) {
	return ((int64_t)n + (n > 0 ? canvas_grid-1 : 0)) / canvas_grid * canvas_grid;
}

static bool neighbour(struct Window *w, struct Window *other) {
	return other != w && other->space == w->space && canvas_window(other) &&
	       other->layout.width > 0 && other->layout.height > 0;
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

// Try the four edges of the previously focused client first. If surrounded,
// search the perimeter of the other windows for the nearest empty slot.
void canvas_place(struct Window *w, struct Window *anchor) {
	if (!canvas_window(w) || w->layout.width <= 0 || w->layout.height <= 0)
		return;
	int gap = MAX(10, tiled_margin);
	struct Rect r = w->layout;
	r.x = canvas_snap(r.x);
	r.y = canvas_snap(r.y);
	if (anchor && !neighbour(w, anchor))
		anchor = NULL;
	if (!anchor && available(w, r, gap)) {
		w->layout = r;
		return;
	}
	struct Rect origin = anchor ? anchor->layout : r;
	int64_t best = G_MAXINT64;
	struct Window *other;
	wl_list_for_each(other, &wm.windows, link) {
		if (!neighbour(w, other))
			continue;
		struct Rect a = footprint(other, other->layout);
		int title = w->csd ? 0 : titlebar_height;
		int x = canvas_snap(a.x+FRAME), y = canvas_snap(a.y+FRAME+title);
		int xs[] = {grid_up(a.x+a.width+gap+FRAME), -grid_up(r.width+FRAME+gap-a.x), x, x};
		int ys[] = {y, y, grid_up(a.y+a.height+gap+FRAME+title), -grid_up(r.height+FRAME+gap-a.y)};
		for (int i = 0; i < 4; i++) {
			r.x = xs[i];
			r.y = ys[i];
			int64_t dx = r.x-origin.x, dy = r.y-origin.y;
			int64_t score = dx*dx + dy*dy;
			if ((other == anchor || score < best) && available(w, r, gap)) {
				w->layout = r;
				if (other == anchor)
					return;
				best = score;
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
		wl_list_for_each(seat,&wm.seats,link)
			camera_release(seat);
	wl_list_for_each(w, &wm.windows, link) {
		if (!canvas_grid) {
			w->zoom_dx = w->zoom_dy = 0;
			w->canvas_anchor = NULL;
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
			if (!w->space->focused && !w->minimized)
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
			if (!w->floating && w->restore.width > 0)
				w->layout = w->restore;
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
		if (w->snap == MAXIMIZE && w != w->space->focused) {
			set_snap(w, FREE);
			place = true;
		}
		if (previous_grid != canvas_grid && canvas_window(w)) {
			w->layout.x = canvas_snap(w->layout.x);
			w->layout.y = canvas_snap(w->layout.y);
		} else if (place) {
			canvas_place(w, NULL);
		}
	}
	// Wait for all former tiles to have their canvas dimensions. Keep the
	// focused client stationary while resolving collisions around it.
	if (canvas_grid && previous_grid != canvas_grid)
		wl_list_for_each(w, &wm.windows, link)
			if (w != w->space->focused)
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

static void translate(struct Space *space, int dx, int dy, struct Window *held, bool smooth) {
	if (!canvas_grid)
		return;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->op_window && seat->op_window != held && seat->op_window->space == space)
			return;
	dx = canvas_snap(dx);
	dy = canvas_snap(dy);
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
		if (w == held || w->space != space || !canvas_window(w))
			continue;
		w->layout.x = canvas_snap(w->layout.x - dx);
		w->layout.y = canvas_snap(w->layout.y - dy);
	}
}

static void pan(struct Space *space, int dx, int dy, bool smooth) {
	translate(space, dx, dy, NULL, smooth);
	struct Output *lead = active_on_output(space), *peer;
	if (!lead || !lead->pilot || !lead->pilot->receive_windows || wm.locked)
		return;
	wl_list_for_each(peer,&wm.outputs,link)
		if (peer->follow == lead && peer->active)
			translate(peer->active, dx, dy, NULL, smooth);
}

void canvas_pan(struct Space *space, int dx, int dy) {
	pan(space, dx, dy, false);
}

static int edge_step(int position, int size) {
	int distance = MIN(position, size-1-position);
	if (distance >= 32)
		return 0;
	int step = distance < 10 ? 20 : 10;
	return position < size/2 ? -step : step;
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
	int dx = edge_step(map ? s->x : s->pointer_x-b.x, b.width);
	int dy = edge_step(map ? s->y : s->pointer_y-b.y, b.height);
	if (!dx && !dy) {
		s->edge_next = 0;
		return false;
	}
	if (now < s->edge_next)
		return true;
	s->edge_next = now + 16000;
	if (map) {
		int x = canvas_snap(CLAMP(w->layout.x + dx/v->scale, -1e8, 1e8));
		int y = canvas_snap(CLAMP(w->layout.y + dy/v->scale, -1e8, 1e8));
		v->x += x - w->layout.x;
		v->y += y - w->layout.y;
		v->origin_x += x - w->layout.x;
		v->origin_y += y - w->layout.y;
		w->layout.x = x;
		w->layout.y = y;
	} else {
		translate(w->space, dx, dy, w, false);
	}
	return true;
}

void canvas_reveal(struct Window *w) {
	struct Output *o = active_on_output(w->space);
	if (!o || !canvas_window(w))
		return;
	struct Rect b = o->windowed, r = footprint(w, w->layout);
	int dx = 0, dy = 0;
	if (r.x < b.x || r.width > b.width)
		dx = -grid_up(b.x-r.x);
	else if (r.x+r.width > b.x+b.width)
		dx = grid_up(r.x+r.width-b.x-b.width);
	if (r.y < b.y || r.height > b.height)
		dy = -grid_up(b.y-r.y);
	else if (r.y+r.height > b.y+b.height)
		dy = grid_up(r.y+r.height-b.y-b.height);
	if (dx || dy)
		pan(w->space, dx, dy, true);
}

// A normal Wayland wheel notch is 15 units on River. Using a logarithmic
// step makes split events and reversing direction give the same result.
double canvas_scroll_factor(double distance) {
	return exp2(-CLAMP(distance, -150., 150.) / 150.);
}

static void set_zoom(struct Output *o, struct Seat *seat, double scale) {
	int x = seat->pointer_x-o->real.x, y = seat->pointer_y-o->real.y;
	// Keep the anchor through the integer rounding of a compositor warp.
	if (o->zoom_seat != seat || fabs(x-o->anchor_x*o->real.width) > 2 ||
	    fabs(y-o->anchor_y*o->real.height) > 2) {
		o->anchor_x = (double)x/o->real.width;
		o->anchor_y = (double)y/o->real.height;
	}
	o->canvas_scale = scale;
	o->zoom_seat = seat;
	o->zoom_time = g_get_monotonic_time();
}

void canvas_reset_zoom(struct Seat *seat) {
	if (!canvas_grid || wm.locked || seat->op_window)
		return;
	struct Output *o = pointer_output(seat);
	if (!camera_allowed(seat,o))
		return;
	// Reset is absolute, even over a panel or while wheel events are queued.
	seat->pending_zoom = 0;
	seat->zoom_reset = g_get_monotonic_time();
	set_zoom(o, seat, 1.);
}

// Request a temporary compositor scale. Client rectangles stay in logical
// pixels. Only translate them once River reports the new logical viewport.
bool canvas_zoom_live(struct Seat *seat, double factor) {
	if (!canvas_grid || wm.locked || seat->op_window || !isfinite(factor) || factor <= 0)
		return false;
	struct Output *o = pointer_output(seat);
	if (!camera_allowed(seat,o) || !o->active || (o->active->focused && o->active->focused->fullscreen))
		return false;
	struct Rect b = o->windowed;
	int x = seat->pointer_x, y = seat->pointer_y;
	if (seat->view.mode) {
		if (seat->view.mode != VIEW_CANVAS || seat->view.pressed || seat->focused != o->active)
			return false;
		canvas_zoom(&seat->view, factor, x-b.x-b.width/2, y-b.y-b.height/2);
		return true;
	}
	struct Seat *other;
	wl_list_for_each(other, &wm.seats, link)
		if (other->op_window && other->op_window->space == o->active)
			return false;
	double scale = o->canvas_scale ?: 1.;
	double next = CLAMP(scale * factor, 0.5, 2.);
	if (fabs(next-1.) < 0.001)
		next = 1.;
	if (next == scale)
		return false;
	set_zoom(o, seat, next);
	return true;
}

// Some clients choose new dimensions on a scale change. Resolve collisions
// once all dimensions arrive, and undo only our own temporary displacement.
void canvas_reflow(struct Output *o) {
	o->zoom_reflow = false;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (!canvas_window(w) || w->space != o->active)
			continue;
		w->layout.x -= w->zoom_dx;
		w->layout.y -= w->zoom_dy;
	}
	wl_list_for_each(w, &wm.windows, link) {
		if (!canvas_window(w) || w->space != o->active)
			continue;
		int x = w->layout.x, y = w->layout.y;
		canvas_place(w, NULL);
		w->zoom_dx = w->layout.x-x;
		w->zoom_dy = w->layout.y-y;
	}
}

void canvas_viewport(struct Output *o) {
	struct Rect old = o->viewport, now = o->real;
	o->viewport = now;
	if (!canvas_grid) {
		o->base_width = 0;
		o->ui_scale = 1.;
		o->warp_after = 0;
		o->cover_until = o->zoom_time = 0;
		o->canvas_scale = 0;
		o->canvas_x = o->canvas_y = 0;
		o->residual_x = o->residual_y = 0;
		o->zoom_seat = NULL;
		return;
	}
	if (!o->base_width || !o->zoom_time)
		o->base_width = now.width;
	o->ui_scale = now.width ? (double)o->base_width/now.width : 1.;
	if (!old.width || !old.height || !now.width || !now.height)
		return;
	// A neighbouring display can shift when the logical output grows.
	int dx = old.x-now.x, dy = old.y-now.y;
	struct Seat *seat = o->zoom_seat;
	if (seat && !wm.locked && g_get_monotonic_time()-o->zoom_time < 1000000 &&
	    (old.width != now.width || old.height != now.height)) {
		// Carry sub-grid movement across steps to avoid drifting on reset.
		o->residual_x += (old.width-now.width)*o->anchor_x;
		o->residual_y += (old.height-now.height)*o->anchor_y;
		int sx = canvas_snap(o->residual_x), sy = canvas_snap(o->residual_y);
		o->residual_x -= sx;
		o->residual_y -= sy;
		dx += sx;
		dy += sy;
		// River still clamps warps to the old output in this sequence.
		int64_t now_us = g_get_monotonic_time();
		if (seat->obj)
			o->warp_after = now_us+20000;
		o->cover_until = now_us+180000;
	} else if (o->warp_after && g_get_monotonic_time() >= o->warp_after) {
		o->warp_after = 0;
		if (seat && !seat->op_window && !wm.locked)
			river_seat_v1_pointer_warp(seat->obj,
			    now.x + MIN(now.width-1, (int)round(now.width*o->anchor_x)),
			    now.y + MIN(now.height-1, (int)round(now.height*o->anchor_y)));
	}
	if (dx || dy) {
		canvas_pan(o->active, dx, dy);
		o->canvas_x -= canvas_snap(old.x-now.x);
		o->canvas_y -= canvas_snap(old.y-now.y);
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

// Explicitly unpack overlapping windows without resizing clients.
void canvas_arrange(struct Seat *seat) {
	struct Window *w;
	int n = 0, width = 0, height = 0;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != seat->focused || !canvas_window(w))
			continue;
		n++;
		int spacing = MAX(48, tiled_margin + 2*FRAME + canvas_grid);
		width = MAX(width, w->layout.width + spacing);
		height = MAX(height, w->layout.height + titlebar_height + spacing);
	}
	if (!n)
		return;
	int cols = 1;
	while (cols * cols < n)
		cols++;
	struct Rect b = seat->focused->output->windowed;
	int rows = (n+cols-1)/cols, i = 0;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != seat->focused || !canvas_window(w))
			continue;
		w->zoom_dx = w->zoom_dy = 0;
		w->layout.x = canvas_snap(b.x + (b.width - cols*width)/2 + i%cols*width + 24);
		w->layout.y = canvas_snap(b.y + (b.height - rows*height)/2 + i/cols*height + titlebar_height + 24);
		i++;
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
	struct Seat *s;
	wl_list_for_each (s, &wm.seats, link)
		if (s->op_window == w || s->view.drag == w || (s != from && seat_window(s) == w))
			return false;
	history_begin(from);
	replace_window(w);
	w->space = to->camera->active;
	float_window(w);
	canvas_place(w, seat_window(to));
	seat_focus_window(to, w);
	history_end(from);
	return true;
}
