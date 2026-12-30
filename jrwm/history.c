// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include "jrwm.h"

// IDs survive list reordering and are never reused after a client closes.
static uint64_t serial;

uint64_t window_id(struct Window *w) {
	if (!w)
		return 0;
	if (!w->uid)
		w->uid = ++serial;
	return w->uid;
}

struct Window *find_window(uint64_t id) {
	struct Window *w;
	wl_list_for_each (w, &wm.windows, link)
		if (id && w->uid == id)
			return w;
	return NULL;
}

struct State {
	uint64_t id, space, group, revision, previous, push_owner;
	int push_x, push_y;
	unsigned stack_id;
	bool reordered, tab_hidden;
	struct Rect layout, restore, pair_home, preferred;
	enum Snap snap, slot;
	bool floating, minimized, paused, detached, return_tile;
	int order, width, row, row_weight, depth;
	float split, bottom;
	double weight;
	int64_t pan_x, pan_y;
};

struct Edit {
	GArray *states;
	uint64_t revision;
	int mode;
};

static int mode(void) {
	return canvas_grid ? 1 : mosaic ? 2 : scroll_mode ? 3 : 0;
}

static struct Window *previous_window(struct Window *w) {
	struct Window *p;
	wl_list_for_each_reverse (p, &w->link, link) {
		if (&p->link == &wm.windows)
			break;
		if (p->space == w->space)
			return p;
	}
	return NULL;
}

uint64_t space_id(struct Space *p) {
	if (!p->uid)
		p->uid = ++serial;
	return p->uid;
}

static struct State capture(struct Window *w) {
	struct Space *p = w->space;
	space_id(p);
	struct Output *o = p->output;
	return (struct State){
	    .id = window_id(w),
	    .revision = w->revision,
	    .space = p->uid,
	    .group = w->group,
	    .stack_id = w->stack_id,
	    .tab_hidden = w->tab_hidden,
	    .previous = window_id(previous_window(w)),
	    .layout = w->layout,
	    .restore = w->restore,
	    .push_owner = w->push_owner,
	    .push_x = w->push_x,
	    .push_y = w->push_y,
	    .pair_home = w->pair_home,
	    .preferred = w->preferred,
	    .snap = w->snap,
	    .slot = w->tile_slot,
	    .floating = w->floating,
	    .minimized = w->minimized,
	    .paused = w->pair_paused,
	    .detached = w->detached,
	    .return_tile = w->return_to_tile,
	    .order = w->strip_order,
	    .row = w->strip_row,
	    .row_weight = w->strip_weight,
	    .width = w->strip_width,
	    .weight = w->tile_weight,
	    .split = p->tiled_splitratio,
	    .bottom = p->bottom_split,
	    .depth = p->tiled_max_depth,
	    .pan_x = o ? o->canvas_x : 0,
	    .pan_y = o ? o->canvas_y : 0,
	};
}

static bool changed(struct State a, struct State b) {
	return a.space != b.space || a.group != b.group || a.stack_id != b.stack_id || a.tab_hidden != b.tab_hidden ||
	       a.paused != b.paused || a.floating != b.floating ||
	       a.snap != b.snap || a.minimized != b.minimized || a.detached != b.detached ||
	       a.row != b.row || a.row_weight != b.row_weight || a.order != b.order || a.width != b.width || a.weight != b.weight || a.slot != b.slot ||
	       (!a.floating && (a.split != b.split || a.bottom != b.bottom || a.depth != b.depth)) ||
	       (a.floating && !scroll_mode && !mosaic &&
	        (a.layout.x + a.pan_x != b.layout.x + b.pan_x ||
	         a.layout.y + a.pan_y != b.layout.y + b.pan_y || a.layout.width != b.layout.width ||
	         a.layout.height != b.layout.height)) ||
	       (mosaic && memcmp(&a.preferred, &b.preferred, sizeof a.preferred));
}

static void discard(void *ptr) {
	struct Edit *e = ptr;
	g_array_unref(e->states);
	g_free(e);
}

void history_begin(struct Seat *s) {
	if (s->edit || wm.locked)
		return;
	struct Edit *e = s->edit = g_new0(struct Edit, 1);
	e->states = g_array_new(false, false, sizeof(struct State));
	e->mode = mode();
	struct Window *w;
	wl_list_for_each (w, &wm.windows, link) {
		if (!w->space || w->float_requested)
			continue;
		struct State a = capture(w);
		g_array_append_val(e->states, a);
	}
}

static bool busy(struct Seat *s, struct Window *w) {
	struct Seat *other;
	wl_list_for_each (other, &wm.seats, link)
		if (other != s && (other->op_window == w || other->view.drag == w))
			return true;
	return false;
}

void history_end(struct Seat *s) {
	struct Edit *e = s->edit;
	if (!e)
		return;
	s->edit = NULL;
	e->revision = ++serial;
	for (int i = e->states->len - 1; i >= 0; i--) {
		struct State a = g_array_index(e->states, struct State, i);
		struct Window *w = find_window(a.id);
		if (wm.locked || e->mode != mode() || !w || w->revision != a.revision || busy(s, w)) {
			g_array_remove_index(e->states, i);
			continue;
		}
		struct State after = capture(w);
		bool reordered = a.previous != after.previous && a.space == after.space &&
		                 (!a.previous || find_window(a.previous)) &&
		                 (mosaic || !a.floating || !after.floating);
		if (!reordered && !changed(a, after)) {
			g_array_remove_index(e->states, i);
			continue;
		}
		g_array_index(e->states, struct State, i).reordered = reordered;
		w->revision = e->revision;
	}
	if (!e->states->len) {
		discard(e);
		return;
	}
	s->undo = g_list_prepend(s->undo, e);
	GList *old = g_list_nth(s->undo, 40);
	if (old) {
		discard(old->data);
		s->undo = g_list_delete_link(s->undo, old);
	}
}

static struct Space *lookup(uint64_t uid) {
	struct Space *p;
	wl_list_for_each (p, &wm.spaces, link)
		if (p->uid == uid)
			return p;
	return NULL;
}

void binding_undo(struct Seat *s, union Arg arg) {
	if (wm.locked || s->op_window || s->edit)
		return;
	while (s->undo) {
		struct Edit *e = s->undo->data;
		s->undo = g_list_delete_link(s->undo, s->undo);
		bool valid = e->mode == mode(), live = false;
		// Treat paired edits as a unit. Never overwrite another seat's newer work.
		for (int i = 0; i < e->states->len; i++) {
			struct State a = g_array_index(e->states, struct State, i);
			struct Window *w = find_window(a.id);
			if (!w)
				continue;
			live = true;
			if (w->revision != e->revision || busy(s, w) || !lookup(a.space))
				valid = false;
		}
		if (valid && live) {
			for (int i = 0; i < e->states->len; i++) {
				struct State a = g_array_index(e->states, struct State, i);
				struct Window *w = find_window(a.id);
				if (!w)
					continue;
				struct Space *p = lookup(a.space);
				if (w->space != p || (a.minimized && !w->minimized))
					replace_window(w);
				w->space = p;
				if (a.reordered) {
					struct Window *previous = find_window(a.previous);
					wl_list_remove(&w->link);
					wl_list_insert(previous ? &previous->link : &wm.windows, &w->link);
				}
				w->mosaic_home = NULL;
				w->activity_until = 0;
				w->layout = a.layout;
				if (canvas_grid && p->output) {
					w->layout.x += a.pan_x - p->output->canvas_x;
					w->layout.y += a.pan_y - p->output->canvas_y;
				}
				w->restore = a.restore;
				w->push_owner = a.push_owner;
				w->push_x = a.push_x;
				w->push_y = a.push_y;
				w->preferred = a.preferred;
				w->floating = a.floating;
				w->snap = a.snap;
				w->return_to_tile = a.return_tile;
				w->minimized = a.minimized;
				w->tile_slot = a.slot;
				w->tile_weight = a.weight;
				w->detached = a.detached;
				w->strip_order = a.order;
				w->strip_row = a.row;
				w->strip_weight = a.row_weight;
				w->strip_width = a.width;
				if (!a.floating) {
					p->tiled_splitratio = a.split;
					p->bottom_split = a.bottom;
					p->tiled_max_depth = a.depth;
				}
				if (!p->focused && !a.minimized)
					p->focused = w;
				w->revision = a.revision;
				w->group = a.group;
				w->stack_id = a.stack_id;
				w->tab_hidden = a.tab_hidden;
				w->pair_paused = w->group && a.paused;
				w->pair_home = a.pair_home;
			}
			// A tab may have closed since the snapshot. Keep the remaining
			// pages accessible and restore focus only on the initiating seat.
			struct Window *w;
			wl_list_for_each(w, &wm.windows, link) {
				if (!w->stack_id)
					continue;
				if (!tab_neighbor(w, 1)) {
					w->stack_id = 0;
					w->tab_hidden = false;
					continue;
				}
				if (w->tab_hidden && (w->space->focused == w || s->focused_window == w)) {
					struct Window *p = tab_neighbor(w, 1);
					while (p != w && p->tab_hidden)
						p = tab_neighbor(p, 1);
					p->tab_hidden = false;
					if (w->space->focused == w)
						w->space->focused = p;
					if (s->focused_window == w)
						s->focused_window = p;
				}
			}
		}
		discard(e);
		if (valid && live)
			break;
	}
}

void history_clear(struct Seat *s) {
	g_clear_pointer(&s->edit, discard);
	g_list_free_full(s->undo, discard);
	s->undo = NULL;
	g_list_free_full(s->favorites, g_free);
	s->favorites = NULL;
	g_clear_pointer(&s->closed_app, g_free);
}
