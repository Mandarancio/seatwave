// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <glib/gstdio.h>
#include "jrwm.h"

static void test_taskbars(void) {
	g_autofree char *dir = g_dir_make_tmp("jrwm-test-XXXXXX", NULL);
	assert(dir && g_setenv("XDG_CONFIG_HOME", dir, TRUE));
	g_autofree char *config = g_build_filename(dir, "river", NULL);
	g_autofree char *path = g_build_filename(config, "desktop.json", NULL);
	assert(g_mkdir(config, 0700) == 0);
	struct Output output = {.available = {-1280, 40, 1280, 680}, .connector = "DP-1"};
	panel_read();
	panel_layout(&output);
	assert(output.windowed.y == 40 && output.windowed.height == 680-PANEL);
	const char *json = "{\"panel_profiles\":{\"*\":{\"taskbar\":{\"enabled\":false}},"
	                   "\"DP-1\":{\"taskbar\":{\"position\":\"top\",\"height\":52,\"reverse\":true}}}}";
	assert(g_file_set_contents(path, json, -1, NULL));
	panel_read();
	panel_layout(&output);
	panel_layout(&output);
	assert(output.windowed.y == 92 && output.windowed.height == 628 && output.bar.reverse);
	output.connector = "HDMI-A-1";
	panel_layout(&output);
	assert(output.windowed.y == 40 && output.windowed.height == 680 && !output.bar.height);
	g_remove(path);
	g_rmdir(config);
	g_rmdir(dir);
}

int main(void) {
	test_taskbars();
	struct Space desktop = {0};
	struct Window first = {.space = &desktop, .layout = {12, 45, 600, 400}};
	struct Window second = {.space = &desktop, .layout = {800, 45, 700, 500}};
	struct Seat a = {.focused = &desktop}, b = {.focused = &desktop};
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.outputs);
	wl_list_insert(&wm.windows, &first.link);
	wl_list_insert(&wm.windows, &second.link);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);

	seat_focus_window(&a, &first);
	assert(!seat_window(&b));
	seat_focus_window(&b, &second);
	assert(seat_window(&a) == &first && seat_window(&b) == &second);
	set_snap(&first, LEFT_HALF);
	first.layout = snap_rect((struct Rect){0,0,1920,1080}, LEFT_HALF, false);
	set_snap(&first, MAXIMIZE);
	set_snap(&first, FREE);
	assert(first.layout.x == 12 && first.layout.width == 600);
	assert(second.layout.x == 800 && second.snap == FREE);

	start_pointer_op(&a, &first, 0);
	start_pointer_op(&b, &first, 0);
	assert(a.op_pending && !b.op_pending);
	start_pointer_op(&b, &second, RIVER_WINDOW_V1_EDGES_RIGHT);
	assert(b.op_pending && b.op_window == &second);
	// Model two started grabs without issuing requests to a compositor.
	a.op_pending = b.op_pending = false;
	a.op_started = b.op_started = true;
	update_pointer_op(&a, 90, 50);
	update_pointer_op(&b, 40, 100);
	manage_pointer_op(&a);
	manage_pointer_op(&b);
	assert(first.layout.x == 102 && first.layout.y == 95);
	assert(second.layout.width == 740 && second.layout.y == 45);
	minimize_window(&first);
	assert(!a.op_window && a.op_release && b.op_window == &second);
	assert(seat_window(&a) == &second && seat_window(&b) == &second);
	seat_focus_window(&a, &first);
	assert(!first.minimized && seat_window(&b) == &second);
	replace_window(&second);
	assert(!b.op_window && b.op_release && seat_window(&b) == &first);
	return 0;
}
