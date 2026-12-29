// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include "jrwm.h"

int main(void) {
	struct Rect output = {-1921, -101, 1921, 1081};
	assert(snap_at(output, 0, 0) == FREE);
	assert(snap_at(output, -500, 300) == FREE);
	assert(snap_at(output, -1910, 400) == LEFT_HALF);
	assert(snap_at(output, -1, 400) == RIGHT_HALF);
	assert(snap_at(output, -500, -101) == MAXIMIZE);
	assert(snap_at(output, -500, 979) == BOTTOM_HALF);
	assert(snap_at(output, -1921, -101) == TOP_LEFT);
	assert(snap_at(output, -1921, 979) == BOTTOM_LEFT);
	assert(snap_at(output, -1, -101) == TOP_RIGHT);
	assert(snap_at(output, -1, 979) == BOTTOM_RIGHT);
	output.y += 32;
	output.height -= 32 + PANEL;
	struct Rect a = snap_rect(output, TOP_LEFT, false);
	struct Rect b = snap_rect(output, BOTTOM_RIGHT, false);
	struct Rect csd = snap_rect(output, TOP_LEFT, true);
	assert(csd.x == a.x && csd.width == a.width);
	assert(csd.y == a.y - COMPACT_TITLE && csd.height == a.height + COMPACT_TITLE);
	assert(a.x - FRAME == output.x && a.y - FRAME - COMPACT_TITLE == output.y);
	assert(a.x + a.width + FRAME == b.x - FRAME);
	assert(a.y + a.height + FRAME == b.y - COMPACT_TITLE - FRAME);
	assert(b.x + b.width + FRAME == 0);
	assert(b.y + b.height + FRAME == 980 - PANEL);
	struct Rect r = resize_rect(a, RIVER_WINDOW_V1_EDGES_RIGHT, 80, 90);
	assert(r.x == a.x && r.y == a.y && r.width == a.width + 80 && r.height == a.height);
	r = resize_rect(a, RIVER_WINDOW_V1_EDGES_TOP | RIVER_WINDOW_V1_EDGES_LEFT, 4000, 4000);
	assert(r.width == 144 && r.height == 60);
	assert(r.x + r.width == a.x + a.width && r.y + r.height == a.y + a.height);
	return 0;
}
