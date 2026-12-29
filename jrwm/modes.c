// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include "jrwm.h"

bool scroll_mode;
int magnet_distance = 12;
enum { GAP = 8 };

static bool stackable(struct Window *w) {
	return w && !canvas_grid && !mosaic && !scroll_mode && !w->tab_hidden &&
	       !w->fullscreen && !w->dialog && !w->minimized && w->layout.width > 0;
}

static bool standard(struct Window *w) {
	return stackable(w) && w->floating && w->snap == FREE;
}

static struct Rect outer(struct Window *w) {
	struct Rect r = w->layout;
	int title = w->csd && !w->stack_id ? 0 : titlebar_height;
	return (struct Rect){r.x-FRAME, r.y-FRAME-title, r.width+2*FRAME, r.height+2*FRAME+title};
}

bool same_stack(struct Window *w, struct Window *p) {
	return w && p && w->stack_id && w->stack_id == p->stack_id;
}

bool same_group(struct Window *w, struct Window *p) {
	return same_stack(w, p) || (w && p && w->group && w->group == p->group &&
	                           !w->pair_paused && !p->pair_paused);
}

// Only the front client participates in layout. Protocol state such as
// inform_maximized stays with each client when the front changes.
static void inherit_slot(struct Window *w, struct Window *front) {
	w->previous = w->painted = w->layout = front->layout;
	w->move_start = w->reveal_start = 0;
	w->floating = front->floating;
	w->float_requested = front->float_requested;
	w->restore = front->restore;
	w->snap = front->snap;
	w->return_to_tile = front->return_to_tile;
	w->tile_slot = front->tile_slot;
	w->tile_group = front->tile_group;
	w->tile_weight = front->tile_weight;
	w->tile = front->tile;
	w->pair_home = front->pair_home;
}

static void set_group(struct Window *w, unsigned id) {
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (p == w || same_stack(w, p)) {
			p->group = id;
			p->pair_paused = false;
		}
	}
}

// A stack counts as one member even when it contains many clients.
void leave_group(struct Window *w) {
	unsigned id = w->group;
	if (!id)
		return;
	set_group(w, 0);
	struct Window *p, *last = NULL;
	wl_list_for_each(p, &wm.windows, link) {
		if (p->group != id)
			continue;
		if (last && !same_stack(last, p))
			return;
		last = p;
	}
	if (last)
		set_group(last, 0);
}

// Closing or detaching one client leaves the stack's group with its peers.
void unpair(struct Window *w) {
	if (!w)
		return;
	struct Window *next = tab_neighbor(w, 1);
	if (!next) {
		leave_group(w);
	} else {
		if (!w->tab_hidden) {
			next->tab_hidden = false;
			inherit_slot(next, w);
		}
		w->group = 0;
		w->pair_paused = false;
	}
	w->stack_id = 0;
	w->tab_hidden = false;
	if (next && !tab_neighbor(next, 1))
		next->stack_id = 0;
}

void join_stack(struct Window *w, struct Window *p) {
	static unsigned serial;
	if (!p->stack_id)
		p->stack_id = ++serial;
	w->stack_id = p->stack_id;
	w->group = p->group;
	w->pair_paused = p->pair_paused;
	w->pair_home = p->pair_home;
}

void join_group(struct Window *w, struct Window *p) {
	static unsigned serial;
	if (w->group || p->pair_paused || w == p || same_stack(w, p) || w->space != p->space)
		return;
	if (!p->group)
		set_group(p, ++serial);
	set_group(w, p->group);
}

void restore_group(struct Window *w) {
	if (!w->stack_id && (!w->group || w->pair_paused))
		return;
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (p != w && same_group(w, p) && p->minimized) {
			p->source = p->task_button;
			p->reveal_start = p->tab_hidden ? 0 : -1;
			p->minimized = p->desktop_hidden = false;
		}
	}
}

static bool group_busy(struct Window *w) {
	struct Seat *s;
	wl_list_for_each(s, &wm.seats, link) {
		struct Window *p = s->op_window;
		if (p && (p == w || same_stack(w, p) || (w->group && w->group == p->group)))
			return true;
	}
	return false;
}

static bool grabbed(struct Window *w) {
	struct Seat *s;
	wl_list_for_each(s, &wm.seats, link)
		if (s->op_window == w)
			return true;
	return false;
}

// A stack shares the group's geometry and grab ownership. Only its selected
// member is painted. Hidden tabs remain addressable by the taskbar and overview.
struct Window *tab_neighbor(struct Window *w, int direction) {
	if (!w || !w->stack_id)
		return NULL;
	struct wl_list *link = &w->link;
	for (;;) {
		link = direction > 0 ? link->prev : link->next;
		if (link == &w->link)
			return NULL;
		if (link == &wm.windows)
			continue;
		struct Window *p = wl_container_of(link, p, link);
		if (same_stack(w, p))
			return p;
	}
}

// Keep members adjacent after detaching a middle tab, restoring a saved
// activity or reordering windows. Layout and the panel use this same list.
void arrange_tabs(void) {
	g_autoptr(GHashTable) tails = NULL;
	struct Window *w, *tmp;
	wl_list_for_each_safe(w, tmp, &wm.windows, link) {
		if (!w->stack_id)
			continue;
		if (!tails)
			tails = g_hash_table_new(g_direct_hash, g_direct_equal);
		struct Window *tail = g_hash_table_lookup(tails, GUINT_TO_POINTER(w->stack_id));
		if (tail && tail->link.next != &w->link) {
			wl_list_remove(&w->link);
			wl_list_insert(&tail->link, &w->link);
		}
		g_hash_table_insert(tails, GUINT_TO_POINTER(w->stack_id), w);
	}
}

void select_tab(struct Window *w) {
	if (!w || !w->stack_id)
		return;
	bool changing = w->tab_hidden;
	if (w->space->focused && same_stack(w, w->space->focused))
		w->space->focused = w;
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (!same_stack(w, p))
			continue;
		if (changing && !p->tab_hidden) {
			// A hidden client skips manage_space, including its focus-loss exit.
			if (p->fullscreen)
				p->exit_fullscreen = true;
			inherit_slot(w, p);
		}
		p->tab_hidden = p != w;
		if (p == w)
			continue;
		struct Seat *s;
		wl_list_for_each(s, &wm.seats, link) {
			if (s->focused_window == p)
				s->focused_window = NULL;
			if (s->entered == p)
				s->entered = NULL;
		}
	}
	w->raise = true;
}

struct Window *tab_target(struct Window *w, struct Seat *drag) {
	if (!standard(w) || w->group || w->stack_id)
		return NULL;
	struct Window *best = NULL, *p;
	int64_t score = INT64_MAX;
	wl_list_for_each(p, &wm.windows, link) {
		if (p == w || p->space != w->space || !stackable(p) ||
		    group_busy(p))
			continue;
		struct Rect r = p->layout;
		if (drag) {
			int top = r.y - (p->csd && !p->stack_id ? 0 : titlebar_height);
			if (tab_contains(p, drag->pointer_x-r.x, drag->pointer_y-r.y) ||
			    (drag->pointer_x >= r.x && drag->pointer_x < r.x+r.width &&
			     drag->pointer_y >= top && drag->pointer_y < top+titlebar_height))
				return p;
			continue;
		}
		int64_t x = r.x+r.width/2-w->layout.x-w->layout.width/2;
		int64_t y = r.y+r.height/2-w->layout.y-w->layout.height/2;
		if (x*x+y*y < score) {
			score = x*x+y*y;
			best = p;
		}
	}
	return best;
}

void stack_window(struct Window *w, struct Window *target) {
	if (!target || !standard(w) || !stackable(target) || w->group ||
	    w->stack_id || w == target || w->space != target->space || group_busy(target))
		return;
	join_stack(w, target);
	// Append at the end of the displayed strip (reverse window order).
	struct Window *first;
	wl_list_for_each(first, &wm.windows, link)
		if (first != w && same_stack(first, target))
			break;
	wl_list_remove(&w->link);
	wl_list_insert(first->link.prev, &w->link);
	struct Rect from = w->layout;
	inherit_slot(w, target);
	struct Rect r = target->layout;
	r.width = MAX(r.width, w->min_width);
	r.height = MAX(r.height, w->min_height);
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (!same_stack(w, p))
			continue;
		p->layout = p->previous = p->painted = r;
		p->move_start = p->reveal_start = 0;
	}
	select_tab(w);
	w->move_from = from;
	if (abs(from.x-r.x) < 10 && abs(from.y-r.y) < 10)
		w->move_from.y += 18;
	w->move_start = -1;
}

void binding_tabs(struct Seat *seat, union Arg arg) {
	struct Window *w = seat_window(seat);
	if (!w || group_busy(w))
		return;
	if (arg.i) {
		struct Window *next = tab_neighbor(w, arg.i);
		if (next)
			seat_focus_window(seat, next);
		return;
	}
	if (w->stack_id) {
		struct Rect from = w->layout;
		unpair(w);
		// Detaching leaves the original slot with the remaining tabs.
		w->return_to_tile = false;
		set_snap(w, FREE);
		w->previous = w->painted = from;
		w->reveal_start = 0;
		w->layout.x += 36;
		w->layout.y += 36;
	} else {
		stack_window(w, tab_target(w, NULL));
	}
	seat_focus_window(seat, w);
}

// Only join facing edges with a useful overlap. Align the adjacent ends too.
static struct Window *attract(struct Window *w, bool apply, bool pairing) {
	if (!standard(w) || (w->group && !w->pair_paused) || !magnet_distance)
		return NULL;
	struct Rect a = outer(w);
	struct Window *p, *best = NULL;
	int dx = 0, dy = 0, distance = magnet_distance+1;
	wl_list_for_each(p, &wm.windows, link) {
		if (p == w || p->space != w->space || !standard(p) || grabbed(p) ||
		    (pairing && p->pair_paused) || (!p->pair_paused && group_busy(p)))
			continue;
		struct Rect b = outer(p);
		int x = b.x > a.x ? b.x-a.x-a.width-GAP : b.x+b.width+GAP-a.x;
		int y = b.y > a.y ? b.y-a.y-a.height-GAP : b.y+b.height+GAP-a.y;
		if (abs(x) < distance && MIN(a.y+a.height,b.y+b.height)-MAX(a.y,b.y) >= 40) {
			dx = x;
			dy = abs(a.y-b.y) <= magnet_distance ? b.y-a.y : 0;
			distance = abs(x);
			best = p;
		}
		if (abs(y) < distance && MIN(a.x+a.width,b.x+b.width)-MAX(a.x,b.x) >= 40) {
			dy = y;
			dx = abs(a.x-b.x) <= magnet_distance ? b.x-a.x : 0;
			distance = abs(y);
			best = p;
		}
	}
	if (apply && best) {
		w->layout.x += dx;
		w->layout.y += dy;
	}
	return best;
}

struct Window *magnet(struct Window *w, bool apply) {
	return attract(w, apply, false);
}

struct Window *pair_target(struct Window *w, bool apply) {
	return attract(w, apply, true);
}

void toggle_pair(struct Window *w) {
	if (!w || group_busy(w))
		return;
	if (w->group) {
		leave_group(w);
		return;
	}
	struct Window *p = pair_target(w, true);
	if (p)
		join_group(w, p);
}

void pause_pair(struct Window *w) {
	if (!w || !w->group || group_busy(w))
		return;
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (p->group != w->group)
			continue;
		if (p->pair_paused)
			p->layout = p->pair_home;
		else
			p->pair_home = p->layout;
		p->pair_paused = !p->pair_paused;
	}
}

void binding_pair(struct Seat *seat, union Arg arg) {
	if (arg.i)
		pause_pair(seat_window(seat));
	else
		toggle_pair(seat_window(seat));
}

// Only the neighbours touching this divider should change size.
static struct Rect adjacent(struct Seat *s, struct Window *w, struct Window *p) {
	if (same_stack(w, p))
		return w->layout;
	struct Rect a = w->group_start, b = p->group_start, r = w->layout;
	int top = w->csd && !w->stack_id ? 0 : titlebar_height;
	int other = p->csd && !p->stack_id ? 0 : titlebar_height;
	int gap = GAP+2*FRAME;
	if (MIN(a.y+a.height,b.y+b.height) > MAX(a.y-top,b.y-other)) {
		if (a.x+a.width+gap == b.x && (s->op_edges & RIVER_WINDOW_V1_EDGES_RIGHT)) {
			b.x += r.width-a.width;
			b.width -= r.width-a.width;
		} else if (b.x+b.width+gap == a.x && (s->op_edges & RIVER_WINDOW_V1_EDGES_LEFT))
			b.width += r.x-a.x;
	} else if (MIN(a.x+a.width,b.x+b.width) > MAX(a.x,b.x)) {
		if (a.y+a.height+gap == b.y-other && (s->op_edges & RIVER_WINDOW_V1_EDGES_BOTTOM)) {
			b.y += r.height-a.height;
			b.height -= r.height-a.height;
		} else if (b.y+b.height+gap == a.y-top && (s->op_edges & RIVER_WINDOW_V1_EDGES_TOP))
			b.height += r.y-a.y;
	}
	return b;
}

void move_pair(struct Seat *s, struct Window *w) {
	if (!w->stack_id && (!w->group || w->pair_paused))
		return;
	struct Window *p;
	struct Rect a = w->group_start, b = w->space->output->windowed;
	int dx = w->layout.x-a.x, dy = w->layout.y-a.y;
	wl_list_for_each(p, &wm.windows, link) {
		if (!same_group(w, p))
			continue;
		struct Rect r = p->group_start;
		if (!s->op_edges) {
			dx = CLAMP(dx, b.x+FRAME-r.x, b.x+b.width-FRAME-r.x-r.width);
			dy = CLAMP(dy, b.y+FRAME+(p->csd && !p->stack_id ? 0 : titlebar_height)-r.y, b.y+b.height-FRAME-r.y-r.height);
		} else {
			r = p == w ? w->layout : adjacent(s, w, p);
			if (r.width < MIN(p->group_start.width, MAX(144,p->min_width)) ||
			    r.height < MIN(p->group_start.height, MAX(80,p->min_height))) {
				w->layout = a;
				break;
			}
		}
	}
	wl_list_for_each(p, &wm.windows, link) {
		if (!same_group(w, p))
			continue;
		if (!s->op_edges) {
			p->layout = p->group_start;
			p->layout.x += dx;
			p->layout.y += dy;
		} else if (p != w)
			p->layout = adjacent(s, w, p);
	}
}

// Strip order is separate from the window list used for stacking and focus.
void scroll_insert(struct Window *w, struct Window *after) {
	int index = after ? after->strip_order+1 : 1;
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link)
		if (p != w && p->space == w->space && p->strip_order >= index)
			p->strip_order++;
	w->strip_order = index;
}

void scroll_leave(void) {
	if (scroll_mode)
		return;
	struct Window *w;
	wl_list_for_each(w, &wm.windows, link) {
		if (w->strip_saved) {
			w->layout = w->manual_layout;
			w->snap = w->manual_snap;
			w->floating = w->manual_floating;
			w->return_to_tile = w->manual_return;
			w->manual_layout = (struct Rect){0};
			w->strip_saved = false;
		}
		w->strip_order = 0;
	}
}

static int order(const void *a, const void *b) {
	const struct Window *x = *(struct Window *const *)a, *y = *(struct Window *const *)b;
	return x->strip_order-y->strip_order;
}

bool in_strip(struct Window *w) {
	return scroll_mode && !w->dialog && !w->minimized && !w->fullscreen && w->snap != MAXIMIZE;
}

void scroll_drop(struct Window *w, int x) {
	struct Window *p;
	wl_list_for_each(p, &wm.windows, link) {
		if (p == w || !in_strip(p) || p->space != w->space || grabbed(p))
			continue;
		if (x >= p->layout.x && x < p->layout.x+p->layout.width) {
			int old = w->strip_order;
			w->strip_order = p->strip_order;
			p->strip_order = old;
			break;
		}
	}
}

void scroll_layout(struct Space *space, struct Rect b) {
	g_autoptr(GPtrArray) items = g_ptr_array_new();
	struct Window *w;
	wl_list_for_each_reverse(w, &wm.windows, link) {
		if (w->space != space || w->dialog || w->float_requested)
			continue;
		if (!w->strip_saved) {
			w->manual_layout = w->layout;
			w->manual_snap = w->snap;
			w->manual_return = w->return_to_tile;
			w->manual_floating = w->floating;
			w->strip_saved = true;
			w->strip_width = w->layout.width;
			w->floating = true;
			if (w->snap != MAXIMIZE)
				w->snap = FREE;
		}
		if (!w->strip_order) {
			struct Window *p;
			int last = 0;
			wl_list_for_each(p, &wm.windows, link)
				if (p->space == space)
					last = MAX(last, p->strip_order);
			w->strip_order = last+1;
		}
		if (in_strip(w))
			g_ptr_array_add(items, w);
	}
	g_ptr_array_sort(items, order);
	int x = GAP, offset = space->strip_offset;
	for (int i = 0; i < items->len; i++) {
		w = items->pdata[i];
		int max_width = MAX(1, b.width-2*GAP);
		int width = MIN(max_width, MAX(MAX(w->min_width+2*FRAME, 240),
		                    MIN(w->strip_width+2*FRAME, b.width*9/10)));
		if (!grabbed(w)) {
			w->layout = snap_rect((struct Rect){b.x+x,b.y+GAP,width,b.height-2*GAP}, FREE, w->csd);
			if (space->focused == w)
				offset = CLAMP(offset, x+width+GAP-b.width, x-GAP);
		}
		x += width+GAP;
	}
	offset = CLAMP(offset, 0, MAX(0,x-b.width));
	if (offset != space->strip_offset) {
		shift_view(space, offset-space->strip_offset, 0);
		space->strip_offset = offset;
	}
	for (int i = 0; i < items->len; i++) {
		w = items->pdata[i];
		if (!grabbed(w))
			w->layout.x -= space->strip_offset;
	}
}
