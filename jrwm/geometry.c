// SPDX-License-Identifier: GPL-3.0-or-later
#include "jrwm.h"

int titlebar_height = COMPACT_TITLE;

// All coordinates are logical pixels. Split odd dimensions without losing a pixel.
enum Snap snap_at(struct Rect r, int x, int y) {
	x -= r.x;
	y -= r.y;
	if (x < 0 || y < 0 || x >= r.width || y >= r.height)
		return FREE;
	bool left = x < 20, right = x >= r.width - 20;
	bool top = y < 20, bottom = y >= r.height - 20;
	if (left || right) {
		if (y < 64) return left ? TOP_LEFT : TOP_RIGHT;
		if (y >= r.height - 64) return left ? BOTTOM_LEFT : BOTTOM_RIGHT;
		return left ? LEFT_HALF : RIGHT_HALF;
	}
	if (top || bottom) {
		if (x < 64) return top ? TOP_LEFT : BOTTOM_LEFT;
		if (x >= r.width - 64) return top ? TOP_RIGHT : BOTTOM_RIGHT;
		return top ? MAXIMIZE : BOTTOM_HALF;
	}
	return FREE;
}

struct Rect snap_bounds(struct Rect r, enum Snap snap) {
	if (snap == LEFT_HALF || snap == TOP_LEFT || snap == BOTTOM_LEFT)
		r.width /= 2;
	if (snap == RIGHT_HALF || snap == TOP_RIGHT || snap == BOTTOM_RIGHT) {
		r.x += r.width / 2;
		r.width -= r.width / 2;
	}
	if (snap == TOP_LEFT || snap == TOP_RIGHT)
		r.height /= 2;
	if (snap == BOTTOM_LEFT || snap == BOTTOM_RIGHT || snap == BOTTOM_HALF) {
		r.y += r.height / 2;
		r.height -= r.height / 2;
	}
	return r;
}

struct Rect snap_rect(struct Rect r, enum Snap snap, bool csd) {
	int title = csd ? 0 : titlebar_height;
	r = snap_bounds(r, snap);
	r.x += FRAME;
	r.y += title + FRAME;
	r.width = MAX(1, r.width - 2 * FRAME);
	r.height = MAX(1, r.height - title - 2 * FRAME);
	return r;
}

bool fixed_size(const struct Window *w) {
	return w->max_width && w->max_width == w->min_width &&
	       w->max_height && w->max_height == w->min_height;
}

uint32_t allowed_edges(const struct Window *w, uint32_t edges) {
	if (w->max_width && w->min_width == w->max_width)
		edges &= ~(RIVER_WINDOW_V1_EDGES_LEFT | RIVER_WINDOW_V1_EDGES_RIGHT);
	if (w->max_height && w->min_height == w->max_height)
		edges &= ~(RIVER_WINDOW_V1_EDGES_TOP | RIVER_WINDOW_V1_EDGES_BOTTOM);
	return edges;
}

// Zero means unspecified. Keep the opposite edge anchored at a size limit.
struct Rect constrain_size(const struct Window *w, struct Rect r, uint32_t edges) {
	int width = MAX(r.width, w->min_width), height = MAX(r.height, w->min_height);
	if (w->max_width)
		width = MIN(width, w->max_width);
	if (w->max_height)
		height = MIN(height, w->max_height);
	if (edges & RIVER_WINDOW_V1_EDGES_LEFT)
		r.x += r.width-width;
	if (edges & RIVER_WINDOW_V1_EDGES_TOP)
		r.y += r.height-height;
	r.width = width;
	r.height = height;
	return r;
}

struct Rect resize_rect(struct Rect r, uint32_t edges, int dx, int dy) {
	if (edges & RIVER_WINDOW_V1_EDGES_LEFT) {
		dx = MIN(dx, r.width - 144);
		r.x += dx;
		r.width -= dx;
	}
	if (edges & RIVER_WINDOW_V1_EDGES_TOP) {
		dy = MIN(dy, r.height - 60);
		r.y += dy;
		r.height -= dy;
	}
	if (edges & RIVER_WINDOW_V1_EDGES_RIGHT)
		r.width = MAX(144, r.width + dx);
	if (edges & RIVER_WINDOW_V1_EDGES_BOTTOM)
		r.height = MAX(60, r.height + dy);
	return r;
}
