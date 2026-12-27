// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include "jrwm.h"

// River positions clients at native size. The map scales their footprints,
// and moving the viewport translates floating clients by whole grid cells.
int canvas_grid;

bool canvas_window(struct Window *w) {
	return canvas_grid && w->floating && w->snap == FREE && !w->fullscreen && !w->float_requested;
}

bool canvas_offscreen(struct Window *w) {
	if (!canvas_window(w) || !active_on_output(w->space))
		return false;
	struct Rect b = w->space->output->windowed, r = w->layout;
	return r.x + r.width + FRAME <= b.x || r.x - FRAME >= b.x + b.width ||
	       r.y + r.height + FRAME <= b.y || r.y - TITLE - FRAME >= b.y + b.height;
}

int canvas_snap(int n) {
	if (!canvas_grid)
		return n;
	int64_t v = CLAMP(n, -100000000, 100000000);
	return (v + (v < 0 ? -1 : 1) * (canvas_grid/2)) / canvas_grid * canvas_grid;
}

void canvas_pan(struct Space *space, int dx, int dy) {
	if (!canvas_grid)
		return;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->op_window && seat->op_window->space == space)
			return;
	dx = canvas_snap(dx);
	dy = canvas_snap(dy);
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->space != space || !canvas_window(w))
			continue;
		w->layout.x = canvas_snap(w->layout.x - dx);
		w->layout.y = canvas_snap(w->layout.y - dy);
	}
}

void canvas_reveal(struct Window *w) {
	struct Output *o = active_on_output(w->space);
	if (!o || !canvas_window(w))
		return;
	struct Rect b = o->windowed, r = w->layout;
	int x = r.x + r.width/2, y = r.y + r.height/2;
	if (r.x < b.x || r.y < b.y || r.x+r.width > b.x+b.width || r.y+r.height > b.y+b.height)
		canvas_pan(w->space, x - b.x - b.width/2, y - b.y - b.height/2);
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
		width = MAX(width, w->layout.width + 48);
		height = MAX(height, w->layout.height + TITLE + 48);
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
		w->layout.x = canvas_snap(b.x + (b.width - cols*width)/2 + i%cols*width + 24);
		w->layout.y = canvas_snap(b.y + (b.height - rows*height)/2 + i/cols*height + TITLE + 24);
		i++;
	}
	canvas_fit(seat);
}

void binding_pan(struct Seat *seat, union Arg arg) {
	if (!canvas_grid || wm.locked || !seat->focused || !active_on_output(seat->focused))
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
