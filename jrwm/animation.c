// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include <math.h>
#include "jrwm.h"

// All transitions in one River render sequence share the same clock.
// Edge scrolling uses this frame timer even with transitions turned off.
static int64_t frame_time, deadline;
static bool enabled = true;
static int duration_us = 160000;

void animation_configure(bool value, int speed) {
	duration_us = 16000000 / (speed >= 50 && speed <= 200 ? speed : 100);
	enabled = value;
	if (!enabled)
		deadline = 0;
}

int64_t animation_frame(void) {
	frame_time = g_get_monotonic_time();
	deadline = 0;
	return frame_time;
}

void schedule_frame(void) {
	deadline = frame_time + 16667;
}

double animation_remaining(int64_t elapsed_us) {
	if (elapsed_us <= 0)
		return 1;
	if (elapsed_us >= duration_us)
		return 0;
	double t = 1 - (double)elapsed_us / duration_us;
	return t*t*t;
}

double animation_step(int64_t *start) {
	if (!*start)
		return 0;
	if (*start < 0)
		*start = g_get_monotonic_time();
	double remaining = !enabled || wm.locked ? 0 : animation_remaining(frame_time - *start);
	if (remaining > 0)
		deadline = MAX(frame_time, *start) + 16667;
	else
		*start = 0;
	return remaining;
}

int animation_timeout(void) {
	if (!deadline)
		return -1;
	int64_t left = deadline - g_get_monotonic_time();
	return left > 0 ? (int)((left + 999)/1000) : 0;
}

void animation_tick(void) {
	if (animation_timeout() == 0) {
		deadline = 0;
		river_window_manager_v1_manage_dirty(window_manager_v1);
	}
}

// Overview cards use output-local coordinates. Offscreen windows fade in place.
struct Rect overview_rect(struct Rect card, struct Rect window, struct Rect bounds, double progress) {
	if (progress >= 1 || window.width < 1 || window.height < 1)
		return card;
	window.x -= bounds.x;
	window.y -= bounds.y;
	if (window.x >= bounds.width || window.y >= bounds.height ||
	    window.x + window.width <= 0 || window.y + window.height <= 0)
		return card;
	return (struct Rect){
		window.x + (card.x - window.x)*progress,
		window.y + (card.y - window.y)*progress,
		window.width + (card.width - window.width)*progress,
		window.height + (card.height - window.height)*progress,
	};
}

// All clients in a viewport share one displacement, including windows
// which were completely hidden at the start of the transition.
void shift_view(struct Space *space, int dx, int dy) {
	space->spring_x = space->spring_y = 0;
	space->from_x = space->shift_x += dx;
	space->from_y = space->shift_y += dy;
	space->shift_start = -1;
}

void step_view(struct Space *space) {
	if ((!canvas_grid && !scroll_mode) || !effect("layout"))
		space->shift_start = 0;
	double t = animation_step(&space->shift_start);
	// Only the extra inset springs past its target, even on a long pan.
	if (t && (space->spring_x || space->spring_y)) {
		double p = MAX(0., (double)(frame_time-space->shift_start)/duration_us);
		double bounce = 3*p*(1-p)*(1-p);
		space->shift_x = round(space->from_x*t - space->spring_x*bounce);
		space->shift_y = round(space->from_y*t - space->spring_y*bounce);
		return;
	}
	space->shift_x = space->from_x*t;
	space->shift_y = space->from_y*t;
}

// Retarget from the last painted position. Client dimensions always stay final.
void animate_position(struct Window *w, int *x, int *y) {
	struct Rect r = w->layout;
	struct Seat *s;
	bool direct = wm.locked || w->fullscreen || canvas_grid ||
	              (in_strip(w) && (w->space->shift_start || w->space->shift_x));
	wl_list_for_each(s, &wm.seats, link)
		if (s->op_window == w || same_group(w, s->op_window) ||
		    (in_strip(w) && s->op_edges && s->op_window && w->space == s->op_window->space))
			direct = true;
	if (direct || !effect("layout"))
		w->move_start = 0;
	else if (w->previous.width && !w->reveal_start &&
	         (abs(w->previous.x-r.x) > 10 || abs(w->previous.y-r.y) > 10)) {
		w->move_from = w->painted;
		w->move_start = -1;
	}
	if (direct || !effect("windows"))
		w->reveal_start = 0;
	if (w->reveal_start) {
		w->move_start = 0;
		double t = animation_step(&w->reveal_start);
		struct Rect a = w->source;
		*x += (int)((a.width ? a.x+(a.width-r.width)/2-r.x : 0)*t);
		*y += (int)((a.width ? a.y+(a.height-r.height)/2-r.y : 18)*t);
	} else {
		double t = animation_step(&w->move_start);
		*x += (int)((w->move_from.x-r.x)*t);
		*y += (int)((w->move_from.y-r.y)*t);
	}
	w->previous = r;
	w->painted = (struct Rect){*x,*y,r.width,r.height};
}

void reset_slide(struct Output *o) {
	o->slide_active = o->slide_peer = 0;
	o->peer_x = o->peer_y = o->swipe_x = o->swipe_y = 0;
	o->swipe_seat = NULL;
	o->settle_start = 0;
}

void step_slide(struct Output *o) {
	if (wm.locked || !effect("swipe") || !o->active ||
	    (o->slide_active && o->active->uid != o->slide_active)) {
		reset_slide(o);
		return;
	}
	if (o->settle_start) {
		double t = animation_step(&o->settle_start);
		o->swipe_x = o->swipe_origin_x*t;
		o->swipe_y = o->swipe_origin_y*t;
		if (!o->settle_start)
			reset_slide(o);
	}
}
