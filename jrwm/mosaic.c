// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include "jrwm.h"

bool mosaic;

enum { GAP = 10 };

static bool solo(struct Window *w) {
	return !w->minimized && (w->fullscreen || w->snap == MAXIMIZE);
}

static bool grabbed(struct Window *w) {
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link)
		if (seat->op_window == w)
			return true;
	return false;
}

static bool reserved(struct Space *space) {
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link)
		if (w->mosaic_home == space)
			return true;
	return false;
}

static struct Space *spare(void) {
	struct Space *space;
	wl_list_for_each(space, &wm.spaces, link)
		if (idle_space(space) && !reserved(space))
			return space;
	space = create_space();
	wl_list_insert(wm.spaces.prev, &space->link);
	return space;
}

// Switching workspaces affects only seats looking at this output.
static void show(struct Space *from, struct Space *to) {
	struct Output *o = active_on_output(from);
	if (!o || active_on_output(to))
		return;
	o->active = to;
	to->output = o;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		if (seat->focused != from)
			continue;
		seat->focused = to;
		seat->focused_window = to->focused;
		seat->warp = true;
	}
}

static void transfer(struct Window *w, struct Space *dest, bool follow) {
	struct Space *old = w->space;
	replace_window(w);
	if (!dest->output)
		dest->output = old->output;
	w->packed = false;
	w->space = dest;
	if (follow || !dest->focused)
		dest->focused = w;
	if (follow)
		show(old, dest);
}

void mosaic_closed(struct Window *w) {
	if (mosaic && active_on_output(w->space)) {
		struct Window *other;
		wl_list_for_each(other, &wm.windows, link)
			if (other != w && other->space == w->space)
				return;
		if (w->mosaic_home) {
			show(w->space, w->mosaic_home);
			return;
		}
		struct Space *space;
		wl_list_for_each_reverse(space, &wm.spaces, link)
			if (space != w->space && !active_on_output(space) && busy_space(space) &&
			    space->output == w->space->output) {
				show(w->space, space);
				return;
			}
	}
}

static void prune(void) {
	struct Space *space, *next;
	struct Seat *seat;
	struct Space *empty = spare();
	wl_list_for_each_safe(space, next, &wm.spaces, link) {
		if (space == empty || !idle_space(space))
			continue;
		bool keep = reserved(space);
		wl_list_for_each(seat, &wm.seats, link)
			if (seat->focused == space)
				keep = true;
		if (!keep) {
			wl_list_remove(&space->link);
			free(space);
		}
	}
	wl_list_remove(&empty->link);
	wl_list_insert(wm.spaces.prev, &empty->link);
	static_spaces = wl_list_length(&wm.spaces);
}

void mosaic_drop(struct Window *w, int x, int y) {
	if (w->dialog || w->detached)
		return;
	struct Window *other;
	wl_list_for_each(other, &wm.windows, link) {
		struct Rect r = other->layout;
		if (other == w || other->space != w->space || other->dialog || other->detached ||
		    other->minimized || solo(other) || grabbed(other) ||
		    x < r.x || x >= r.x+r.width || y < r.y || y >= r.y+r.height)
			continue;
		struct wl_list marker;
		wl_list_insert(&w->link, &marker);
		wl_list_remove(&w->link);
		wl_list_insert(&other->link, &w->link);
		wl_list_remove(&other->link);
		wl_list_insert(&marker, &other->link);
		wl_list_remove(&marker);
		w->packed = other->packed = false;
		w->snap = other->snap;
		other->snap = FREE;
		return;
	}
}

// Keep maximal empty rectangles. They can overlap one another, but none
// intersects a window. This preserves holes spanning several neighbours.
static bool contains(struct Rect a, struct Rect b) {
	return a.x <= b.x && a.y <= b.y && a.x+a.width >= b.x+b.width && a.y+a.height >= b.y+b.height;
}

static void add_room(GArray *rooms, struct Rect r) {
	if (r.width <= 0 || r.height <= 0)
		return;
	for (int i = rooms->len-1; i >= 0; i--) {
		struct Rect other = g_array_index(rooms, struct Rect, i);
		if (contains(other, r))
			return;
		if (contains(r, other))
			g_array_remove_index_fast(rooms, i);
	}
	g_array_append_val(rooms, r);
}

static void occupy(GArray *rooms, struct Rect used, int gap) {
	int left = used.x-gap, top = used.y-gap;
	int right = used.x+used.width+gap, bottom = used.y+used.height+gap;
	g_autoptr(GArray) next = g_array_new(false, false, sizeof(struct Rect));
	for (int i = 0; i < rooms->len; i++) {
		struct Rect r = g_array_index(rooms, struct Rect, i);
		if (left >= r.x+r.width || right <= r.x || top >= r.y+r.height || bottom <= r.y) {
			add_room(next, r);
			continue;
		}
		add_room(next, (struct Rect){r.x, r.y, left-r.x, r.height});
		add_room(next, (struct Rect){right, r.y, r.x+r.width-right, r.height});
		add_room(next, (struct Rect){r.x, r.y, r.width, top-r.y});
		add_room(next, (struct Rect){r.x, bottom, r.width, r.y+r.height-bottom});
	}
	g_array_set_size(rooms, 0);
	g_array_append_vals(rooms, next->data, next->len);
}

static struct Rect outer(struct Window *w) {
	struct Rect r = w->layout;
	int title = w->csd ? 0 : titlebar_height;
	return (struct Rect){r.x-FRAME, r.y-FRAME-title, r.width+2*FRAME, r.height+2*FRAME+title};
}

static bool obstacle(struct Window *w, struct Window *other) {
	return other != w && other->space == w->space && !other->minimized && !other->tab_hidden &&
	       other->layout.width > 0 && other->layout.height > 0;
}

// Standard mode never moves existing windows. Prefer the original size, then
// the largest usable free area, then the position with the least overlap.
void place_floating(struct Window *w, struct Rect bounds) {
	struct Rect ideal = outer(w), best = ideal;
	struct Window *other;
	int64_t score = -1, distance = INT64_MAX;
	int x = w->has_origin ? w->origin_x : bounds.x+bounds.width/2;
	int y = w->has_origin ? w->origin_y : bounds.y+bounds.height/2;
	g_autoptr(GArray) rooms = g_array_new(false, false, sizeof(struct Rect));
	for (int gap = GAP; gap >= 0; gap -= GAP) {
		g_array_set_size(rooms, 0);
		g_array_append_val(rooms, bounds);
		wl_list_for_each(other, &wm.windows, link)
			if (obstacle(w, other))
				occupy(rooms, outer(other), gap);
		// If we found room with a gap, only sacrifice it for a full-size fit.
		bool full_only = score > 0;
		for (int i = 0; i < rooms->len; i++) {
			struct Rect room = g_array_index(rooms, struct Rect, i);
			int width = MIN(ideal.width, room.width), height = MIN(ideal.height, room.height);
			if (width < MAX(w->min_width+2*FRAME, MIN(ideal.width, 192)) ||
			    height < MAX(w->min_height+2*FRAME+(w->csd ? 0 : titlebar_height), MIN(ideal.height, 132)))
				continue;
			int64_t area = (int64_t)width*height;
			if (full_only && (width != ideal.width || height != ideal.height))
				continue;
			int left = CLAMP(x-width/2, room.x, room.x+room.width-width);
			int top = CLAMP(y-height/2, room.y, room.y+room.height-height);
			int64_t dx = left+width/2-x, dy = top+height/2-y;
			int64_t d = dx*dx+dy*dy;
			if (area > score || (area == score && d < distance)) {
				score = area;
				distance = d;
				best = (struct Rect){left, top, width, height};
			}
		}
		if (score == (int64_t)ideal.width*ideal.height || (score > 0 && !gap)) {
			w->layout = snap_rect(best, FREE, w->csd);
			return;
		}
	}
	int64_t lowest = INT64_MAX;
	for (int i = 0; i < 9+w->has_origin; i++) {
		struct Rect r = ideal;
		r.x = bounds.x+(bounds.width-r.width)*(i%3)/2;
		r.y = bounds.y+(bounds.height-r.height)*(i/3)/2;
		if (i == 9) {
			r.x = CLAMP(x-r.width/2, bounds.x, bounds.x+bounds.width-r.width);
			r.y = CLAMP(y-r.height/2, bounds.y, bounds.y+bounds.height-r.height);
		}
		int64_t overlap = 0;
		wl_list_for_each(other, &wm.windows, link) {
			if (!obstacle(w, other))
				continue;
			struct Rect a = outer(other);
			int dx = MIN(r.x+r.width, a.x+a.width)-MAX(r.x, a.x);
			int dy = MIN(r.y+r.height, a.y+a.height)-MAX(r.y, a.y);
			overlap += (int64_t)MAX(0, dx)*MAX(0, dy);
		}
		int64_t dx = r.x+r.width/2-x, dy = r.y+r.height/2-y;
		int64_t d = dx*dx+dy*dy;
		if (overlap < lowest || (overlap == lowest && d < distance)) {
			lowest = overlap;
			distance = d;
			best = r;
		}
	}
	w->layout = snap_rect(best, FREE, w->csd);
}

static bool member(struct Window *w) {
	return !w->minimized && !w->dialog && !w->detached && !w->float_requested &&
	       !solo(w) && !grabbed(w) && w->preferred.width > 0;
}

struct Limits {
	int pw, ph, mw, mh; // Preferred and minimum outer dimensions.
};

static struct Limits limits_for(struct Window *w, struct Rect b) {
	int title = w->csd ? 0 : titlebar_height;
	int pw = MIN(b.width, MAX(w->min_width, w->preferred.width)+2*FRAME);
	int ph = MIN(b.height, MAX(w->min_height, w->preferred.height)+2*FRAME+title);
	int mw = MAX(w->min_width+2*FRAME, MIN(pw, MAX(440, pw*55/100)));
	int mh = MAX(w->min_height+2*FRAME+title, MIN(ph, MAX(260, ph*55/100)));
	return (struct Limits){pw, ph, mw, mh};
}

// Try different scales for the anchor and its neighbours. Penalize distortion
// so a pair of small windows can stack beside a large one.
static bool pack(GPtrArray *windows, struct Rect b, bool apply) {
	int n = windows->len;
	if (!n)
		return true;
	g_autofree struct Rect *trial = g_new(struct Rect, n);
	g_autoptr(GArray) rooms = g_array_new(false, false, sizeof(struct Rect));
	double best = -1;
	int pinned = -1;
	for (int i = 0; i < n; i++) {
		struct Window *w = windows->pdata[i];
		if (w->snap != FREE) {
			struct Rect tile = snap_bounds(b, w->snap);
			if (tile.width >= w->min_width+2*FRAME && tile.height >= w->min_height+2*FRAME+(w->csd ? 0 : titlebar_height)) {
				pinned = i;
				trial[i] = tile;
				break;
			}
		}
	}
	for (int anchor = 100; anchor >= 55; anchor -= 5) {
		for (int scale = 100; scale >= 55; scale -= 5) {
			g_array_set_size(rooms, 0);
			g_array_append_val(rooms, b);
			if (pinned >= 0)
				occupy(rooms, trial[pinned], GAP);
			double score = 0;
			int right = b.x, bottom = b.y;
			bool fits = true;
			for (int i = 0; i < n; i++) {
				if (i == pinned)
					continue;
				struct Window *w = windows->pdata[i];
				struct Limits limits = limits_for(w, b);
				int pw = limits.pw, ph = limits.ph, mw = limits.mw, mh = limits.mh;
				int percent = i == 0 ? anchor : scale;
				double quality = -1;
				double extent = 0;
				for (int j = 0; j < rooms->len; j++) {
					struct Rect r = g_array_index(rooms, struct Rect, j);
					if (n > 1 && (r.width < mw || r.height < mh))
						continue;
					r.width = MIN(r.width, MAX(mw, pw*percent/100));
					r.height = MIN(r.height, MAX(mh, ph*percent/100));
					double x = (double)r.width/pw, y = (double)r.height/ph;
					double value = x*y + MIN(x,y) - (x-y)*(x-y);
					// Prefer a compact group over a long strip when both fit.
					double dx = (double)MAX(right-b.x, r.x+r.width-b.x)/b.width;
					double dy = (double)MAX(bottom-b.y, r.y+r.height-b.y)/b.height;
					if (value > quality || (value == quality && dx*dx+dy*dy < extent)) {
						extent = dx*dx+dy*dy;
						quality = value;
						trial[i] = r;
					}
				}
				if (quality < 0) {
					fits = false;
					break;
				}
				score += quality;
				right = MAX(right, trial[i].x+trial[i].width);
				bottom = MAX(bottom, trial[i].y+trial[i].height);
				occupy(rooms, trial[i], GAP);
			}
			if (!fits || score <= best)
				continue;
			if (!apply)
				return true;
			best = score;
			for (int i = 0; i < n; i++) {
				struct Window *w = windows->pdata[i];
				struct Rect r = trial[i];
				if (pinned < 0) {
					r.x += (b.x+b.width-right)/2;
					r.y += (b.y+b.height-bottom)/2;
				}
				w->layout = snap_rect(r, FREE, w->csd);
			}
			if (score == 2*(n-(pinned >= 0)))
				return true;
		}
	}
	return best >= 0;
}

// Search forward only. Reuse a partially filled workspace before creating
// another, without stealing a workspace displayed on another monitor.
static struct Space *next_room(struct Window *w, struct Rect b) {
	struct Space *space;
	struct Window *other;
	g_autoptr(GPtrArray) items = g_ptr_array_new();
	wl_list_for_each(space, &w->space->link, link) {
		if (&space->link == &wm.spaces)
			break;
		if (active_on_output(space) || reserved(space))
			continue;
		g_ptr_array_set_size(items, 0);
		bool dedicated = false;
		wl_list_for_each_reverse(other, &wm.windows, link) {
			if (other->space == space && solo(other))
				dedicated = true;
			if ((other->space == space || other == w) && member(other))
				g_ptr_array_add(items, other);
		}
		if (!dedicated && pack(items, b, false))
			return space;
	}
	space = create_space();
	wl_list_insert(wm.spaces.prev, &space->link);
	return space;
}

// Reuse existing rectangles while inserting into free space. A close, a
// resized display or an explicit rearrangement requests a fresh packing.
static bool insert_without_moving(GPtrArray *items, struct Rect b, struct Space *space) {
	if (items->len < 2 || space->packed_count > items->len ||
	    memcmp(&space->packed_bounds, &b, sizeof b))
		return false;
	struct Window *incoming = NULL;
	g_autoptr(GArray) rooms = g_array_new(false, false, sizeof(struct Rect));
	g_array_append_val(rooms, b);
	for (int i = 0; i < items->len; i++) {
		struct Window *w = items->pdata[i];
		if (w->snap != FREE)
			return false;
		if (!w->packed) {
			if (incoming)
				return false;
			incoming = w;
			continue;
		}
		struct Rect r = outer(w);
		bool fits = false;
		for (int j = 0; j < rooms->len; j++)
			if (contains(g_array_index(rooms, struct Rect, j), r))
				fits = true;
		if (!fits || w->layout.width < w->min_width || w->layout.height < w->min_height)
			return false;
		occupy(rooms, r, GAP);
	}
	if (!incoming)
		return true;
	struct Window *w = incoming;
	struct Limits limits = limits_for(w, b);
	struct Rect best = {0};
	for (int i = 0; i < rooms->len; i++) {
		struct Rect r = g_array_index(rooms, struct Rect, i);
		if (r.width < limits.mw || r.height < limits.mh)
			continue;
		r.width = MIN(limits.pw, r.width);
		r.height = MIN(limits.ph, r.height);
		if (r.width*r.height > best.width*best.height)
			best = r;
	}
	if (!best.width)
		return false;
	w->layout = snap_rect(best, FREE, w->csd);
	return true;
}

static bool arrange(GPtrArray *items, struct Rect b, struct Space *space) {
	if (!insert_without_moving(items, b, space) && !pack(items, b, true))
		return false;
	space->packed_bounds = b;
	space->packed_count = items->len;
	for (int i = 0; i < items->len; i++) {
		struct Window *w = items->pdata[i];
		w->packed = w->snap == FREE;
	}
	return true;
}

static void layout_output(struct Output *o) {
	struct Rect b = o->windowed;
	if (b.width < 100 || b.height < 100)
		return;
	b.x += GAP;
	b.y += GAP;
	b.width -= 2*GAP;
	b.height -= 2*GAP;
	struct Space *space = o->active;
	struct Window *w;
	g_autoptr(GPtrArray) items = g_ptr_array_new();
	wl_list_for_each_reverse(w, &wm.windows, link)
		if (w->space == space && member(w))
			g_ptr_array_add(items, w);
	while (!arrange(items, b, space)) {
		w = g_ptr_array_remove_index(items, items->len-1);
		transfer(w, next_room(w, b), space->focused == w);
	}
	if (space != o->active) {
		g_ptr_array_set_size(items, 0);
		wl_list_for_each_reverse(w, &wm.windows, link)
			if (w->space == o->active && member(w))
				g_ptr_array_add(items, w);
		arrange(items, b, o->active);
	}
}

static bool enabled;

// Restore manual geometry before Canvas snapshots it or workspace counts change.
void mosaic_leave(void) {
	if (!enabled || mosaic)
		return;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		w->packed = false;
		w->detached = false;
		w->mosaic_home = NULL;
		if (w->manual_layout.width > 0) {
			w->layout = w->manual_layout;
			w->floating = w->manual_floating;
			w->snap = w->manual_snap;
			w->return_to_tile = w->manual_return;
			w->manual_layout = (struct Rect){0};
		}
	}
	enabled = false;
}

void mosaic_manage(void) {
	if (!mosaic)
		return;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (!enabled) {
			w->manual_layout = w->layout;
			w->manual_floating = w->floating;
			w->manual_snap = w->snap;
			w->manual_return = w->return_to_tile;
		}
		if (!w->preferred.width && w->layout.width && !solo(w))
			w->preferred = w->layout;
		if (!w->floating) {
			w->floating = true;
			w->snap = FREE;
		}
		if (!member(w))
			w->packed = false;
		if (w->dialog || grabbed(w))
			continue;
		if (!solo(w)) {
			if (w->mosaic_home) {
				struct Space *home = w->mosaic_home;
				w->mosaic_home = NULL;
				if (home != w->space)
					transfer(w, home, !w->minimized && w->space->focused == w);
			}
			continue;
		}
		struct Window *other;
		wl_list_for_each(other, &wm.windows, link) {
			if (other == w || other->space != w->space || other->dialog)
				continue;
			if (!w->mosaic_home)
				w->mosaic_home = w->space;
			transfer(w, spare(), w->space->focused == w);
			break;
		}
	}
	enabled = true;
	struct Output *o;
	wl_list_for_each(o, &wm.outputs, link)
		layout_output(o);
	prune();
}
