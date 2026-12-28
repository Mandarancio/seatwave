// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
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
