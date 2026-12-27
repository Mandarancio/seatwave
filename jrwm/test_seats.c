// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <xkbcommon/xkbcommon.h>
#include <json-c/json.h>
#include <glib/gstdio.h>
#include "jrwm.h"

static void test_panels(void) {
	g_autofree char *dir = g_dir_make_tmp("jrwm-test-XXXXXX", NULL);
	assert(dir && g_setenv("XDG_RUNTIME_DIR", dir, TRUE));
	assert(g_setenv("WAYLAND_DISPLAY", "test", TRUE));
	g_autofree char *base = g_build_filename(dir, "mpx-panels", NULL);
	g_autofree char *config = g_build_filename(base, "test", NULL);
	g_autofree char *path = g_build_filename(config, "panels.json", NULL);
	assert(g_mkdir_with_parents(config, 0700) == 0);
	struct Output output = {.available = {-1280, 40, 1280, 680}, .connector = "DP-1"};
	struct Output second = {.available = {0, 0, 1920, 1080}, .connector = "HDMI-A-1"};
	panel_read();
	panel_layout(&output);
	json_object *left = json_object_object_get(output.panels[0].config, "left");
	assert(!strcmp(json_object_get_string(json_object_array_get_idx(left, 0)), "apps"));
	assert(!strcmp(json_object_get_string(json_object_array_get_idx(left, 1)), "workspace"));
	assert(output.panel_count == 1 && output.panels[0].y == 720-PANEL);
	assert(output.windowed.y == 40 && output.windowed.height == 680-PANEL);
	const char *json = "{\"animations\":false,\"panel_profiles\":{\"*\":{\"bars\":[{\"enabled\":false}]},"
	                   "\"DP-1\":{\"bars\":[{\"position\":\"top\",\"height\":52,\"compact\":true},"
	                   "{\"height\":42},{\"height\":36},{\"position\":\"top\"}]}}}";
	assert(g_file_set_contents(path, json, -1, NULL));
	panel_read();
	animation_frame();
	int64_t start = -1;
	assert(animation_step(&start) == 0 && !start && animation_timeout() == -1);
	panel_layout(&output);
	panel_layout(&output);
	panel_layout(&second);
	assert(output.panel_count == 4 && output.panels[0].compact);
	assert(output.panels[0].y == 40 && output.panels[3].y == 92);
	assert(output.panels[1].y == 678 && output.panels[2].y == 642);
	assert(output.windowed.y == 136 && output.windowed.height == 506);
	assert(second.windowed.y == 0 && second.windowed.height == 1080 && !second.panels[0].height);
	output.menu_panel = 3;
	output.menu_open = true;
	assert(g_file_set_contents(path, "{\"panel_profiles\":{\"*\":{\"bars\":[]}}}", -1, NULL));
	panel_read();
	panel_layout(&output);
	assert(!output.menu_open && !output.panel_count && output.windowed.height == 680);
	start = -1;
	animation_frame();
	assert(animation_step(&start) == 1);
	desktop_remove_output(&second);
	g_remove(path);
	g_rmdir(config);
	g_rmdir(base);
	g_rmdir(dir);
}

static void test_gestures(void) {
	struct Gesture g = {.fingers = 3, .swipe = 3, .pinch = 3, .dx = -90, .dy = 10};
	assert(gesture_action(g) == GESTURE_NEXT);
	g.reverse_swipe = true;
	assert(gesture_action(g) == GESTURE_PREV);
	g.dy = 95;
	assert(gesture_action(g) == GESTURE_NONE);
	g.is_pinch = true;
	g.scale = 0.7;
	assert(gesture_action(g) == GESTURE_SHOW);
	g.scale = 1.4;
	assert(gesture_action(g) == GESTURE_RESTORE);
	g.reverse_pinch = true;
	assert(gesture_action(g) == GESTURE_SHOW);
	g.fingers = 2;
	assert(gesture_action(g) == GESTURE_NONE);
	g.fingers = 4;
	assert(gesture_action(g) == GESTURE_NONE);
	g.pinch = 4;
	assert(gesture_action(g) == GESTURE_SHOW);
	g.pinch = 0;
	assert(gesture_action(g) == GESTURE_NONE);
}

static void test_workspace_cycle(void) {
	struct Output left = {0}, right = {0};
	struct Space a = {.is_static = true, .output = &left};
	struct Space b = {.is_static = true, .output = &right};
	struct Space c = {.is_static = true};
	struct Window window = {.space = &b}, visible = {.space = &a}, hidden = {.space = &a, .minimized = true};
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.windows);
	wl_list_insert(&wm.windows, &visible.link);
	wl_list_insert(&wm.windows, &hidden.link);
	wl_list_insert(&wm.windows, &window.link);
	struct Seat first = {.focused = &a, .focused_window = &visible}, second = {.focused = &b, .focused_window = &window};
	left.active = &a;
	right.active = &b;
	wl_list_init(&wm.spaces);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.spaces, &a.link);
	wl_list_insert(&a.link, &b.link);
	wl_list_insert(&b.link, &c.link);
	wl_list_insert(&wm.seats, &first.link);
	wl_list_insert(&wm.seats, &second.link);
	wm.locked = true;
	assert(!apply_gesture(&first, GESTURE_NEXT) && left.active == &a);
	wm.locked = false;
	assert(apply_gesture(&first, GESTURE_SHOW));
	assert(visible.desktop_hidden && visible.minimized && !window.minimized);
	assert(apply_gesture(&first, GESTURE_SHOW) && visible.minimized);
	assert(apply_gesture(&first, GESTURE_RESTORE) && !visible.minimized && hidden.minimized);
	assert(first.focused_window == &visible && second.focused_window == &window);
	assert(apply_gesture(&first, GESTURE_NEXT));
	assert(left.active == &c && first.focused == &c);
	assert(right.active == &b && second.focused_window == &window);
	assert(apply_gesture(&first, GESTURE_PREV));
	assert(left.active == &a && first.focused == &a);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.spaces);
	wl_list_init(&wm.seats);
}

static void test_dynamic_tiles(void) {
	struct Output output = {.windowed = {-1200, 40, 1200, 800}};
	struct Space space = {.output = &output, .layout = tiled_layout,
	                      .tiled_max_depth = 1, .tiled_splitratio = .5f};
	output.active = &space;
	struct Window first = {.space = &space, .floating = true, .layout = {-1100, 88, 440, 300}};
	struct Window left = {.space = &space, .floating = true, .layout = {-710, 171, 380, 240}};
	struct Window last = {.space = &space, .floating = true, .csd = true};
	struct Seat a = {.focused = &space, .focused_window = &first};
	struct Seat b = {.focused = &space, .focused_window = &left};
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.windows, &first.link);
	wl_list_insert(&wm.windows, &left.link);
	wl_list_insert(&wm.windows, &last.link);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);

	binding_toggle_floating(&a, (union Arg){0});
	tiled_layout(&space, output.windowed);
	assert(first.tile.width == 1200 && first.tile.height == 800);
	binding_snap(&b, (union Arg){.i = LEFT_HALF});
	tiled_layout(&space, output.windowed);
	assert(left.tile.x == -1200 && left.tile.width == first.tile.width);
	assert(first.tile.x == left.tile.x + left.tile.width + tiled_margin);
	assert(first.tile.x + first.tile.width == 0);

	start_pointer_op(&b, &left, RIVER_WINDOW_V1_EDGES_RIGHT);
	b.op_pending = false; // simulate an active grab without a compositor
	update_pointer_op(&b, 133, 0);
	for (int i = 0; i < 2; i++) {
		manage_pointer_op(&b);
		tiled_layout(&space, output.windowed);
		assert(!left.floating && left.tile.width == (1200-tiled_margin)/2 + 133);
		assert(first.tile.x == left.tile.x + left.tile.width + tiled_margin);
		assert(first.tile.x + first.tile.width == 0);
	}
	finish_pointer_op(&b);
	manage_pointer_op(&b);
	assert(seat_window(&a) == &first && seat_window(&b) == &left);

	set_snap(&last, RIGHT_HALF);
	tiled_layout(&space, output.windowed);
	assert(left.tile.width == (1200-tiled_margin)/2 + 133);
	int height = first.tile.height;
	start_pointer_op(&a, &first, RIVER_WINDOW_V1_EDGES_BOTTOM);
	a.op_pending = false;
	update_pointer_op(&a, 0, 64);
	finish_pointer_op(&a);
	manage_pointer_op(&a);
	tiled_layout(&space, output.windowed);
	assert(first.tile.height == height + 64);
	assert(first.tile.y + first.tile.height + tiled_margin == last.tile.y);
	assert(last.tile.y + last.tile.height == 840);
	assert(left.tile.height == 800);
	minimize_window(&last);
	tiled_layout(&space, output.windowed);
	assert(first.tile.height == 800);

	binding_toggle_floating(&b, (union Arg){0});
	tiled_layout(&space, output.windowed);
	assert(left.floating && left.layout.x == -710 && left.layout.width == 380);
	assert(first.tile.width == 1200 && first.tile.x == -1200);
	binding_snap(&a, (union Arg){.i = MAXIMIZE});
	binding_snap(&a, (union Arg){.i = MAXIMIZE});
	assert(!first.floating && first.snap == FREE);
	binding_toggle_floating(&a, (union Arg){0});
	assert(first.floating && first.layout.width == 440 && first.layout.x == -1100);
	wm.last_seat = NULL;
}

static void test_corner_tiles(void) {
	struct Output output = {.windowed = {-1200, 40, 1200, 800}};
	struct Space space = {.output = &output, .layout = tiled_layout};
	output.active = &space;
	struct Window tiles[5] = {0};
	struct Seat a = {.focused = &space}, b = {.focused = &space};
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);
	for (int i = 0; i < 5; i++) {
		tiles[i].space = &space;
		tiles[i].floating = true;
		tiles[i].layout = (struct Rect){-930, 110, 340, 220};
		wl_list_insert(&wm.windows, &tiles[i].link);
	}
	struct Window *tl = tiles, *tr = tiles+1, *bl = tiles+2, *br = tiles+3, *bottom = tiles+4;
	set_snap(br, BOTTOM_RIGHT);
	tiled_layout(&space, output.windowed);
	assert(!br->floating && br->tile.x == -600 && br->tile.y == 440);
	set_snap(tl, TOP_LEFT);
	set_snap(bl, BOTTOM_LEFT);
	set_snap(tr, TOP_RIGHT);
	tiled_layout(&space, output.windowed);
	assert(tl->tile.x == -1200 && tr->tile.x == tl->tile.x + tl->tile.width + tiled_margin);
	assert(tl->tile.y == 40 && tl->tile.y + tl->tile.height + tiled_margin == bl->tile.y);
	assert(bl->tile.x == tl->tile.x && br->tile.x == tr->tile.x && br->tile.y == bl->tile.y);
	assert(br->tile.y + br->tile.height == 840 && br->tile.x + br->tile.width == 0);

	seat_focus_window(&a, tl);
	seat_focus_window(&b, bl);
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_RIGHT});
	assert(seat_window(&a) == tr && seat_window(&b) == bl);
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_BOTTOM});
	assert(seat_window(&a) == br);
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_LEFT});
	assert(seat_window(&a) == bl);
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_TOP});
	assert(seat_window(&a) == tl && seat_window(&b) == bl);

	set_snap(bottom, BOTTOM_HALF);
	tiled_layout(&space, output.windowed);
	assert(!bottom->floating && bottom->tile.width == 1200 && bottom->tile.height == 398);
	assert(bl->tile.y + bl->tile.height + tiled_margin == bottom->tile.y);
	binding_focus_tile(&b, (union Arg){.i = RIVER_WINDOW_V1_EDGES_BOTTOM});
	assert(seat_window(&b) == bottom && seat_window(&a) == tl);
	start_pointer_op(&b, bottom, RIVER_WINDOW_V1_EDGES_TOP);
	b.op_pending = false;
	update_pointer_op(&b, 0, 60);
	finish_pointer_op(&b);
	manage_pointer_op(&b);
	tiled_layout(&space, output.windowed);
	assert(bottom->tile.height == 338);
	assert(bl->tile.y + bl->tile.height + tiled_margin == bottom->tile.y);
	assert(br->tile.y + br->tile.height + tiled_margin == bottom->tile.y);
	toggle_tile(bottom);
	toggle_tile(tl);
	tiled_layout(&space, output.windowed);
	assert(bottom->floating && bottom->layout.width == 340);
	assert(bl->tile.height == 800 && bl->tile.y == 40);
	assert(br->tile.y + br->tile.height == 840);
	wm.last_seat = NULL;
}

static void test_keyconfig(void) {
	g_autofree char *dir = g_dir_make_tmp("jrwm-keys-XXXXXX", NULL);
	g_autofree char *path = g_build_filename(dir, "jrwm.conf", NULL);
	wl_list_init(&wm.seats);
	assert(g_file_set_contents(path, "tile-gap = 7\nMeta+Y = toggle-tile\n"
	                          "Ctrl+Alt+Return = exec foot -T 'Two words'\n", -1, NULL));
	assert(read_keyconfig(path, true));
	assert(tiled_margin == 7 && active_binds[0].key == XKB_KEY_y);
	assert(active_binds[0].dispatch == binding_toggle_floating);
	assert(active_binds[1].dispatch == binding_spawn);
	assert(!strcmp(active_binds[1].arg.v[2], "Two words") && !active_binds[2].dispatch);
	assert(g_file_set_contents(path, "tile-gap = 9\nMeta+F = fullscreen\nmeta+f = close\n", -1, NULL));
	assert(!read_keyconfig(path, true));
	assert(tiled_margin == 7 && active_binds[0].key == XKB_KEY_y);
	assert(g_file_set_contents(path, "tile-gap = 4\nMeta+T = toggle-tile\n", -1, NULL));
	assert(read_keyconfig(path, true));
	assert(tiled_margin == 4 && active_binds[0].key == XKB_KEY_t && !active_binds[1].dispatch);
	g_remove(path);
	g_rmdir(dir);
}

static void test_animation(void) {
	assert(animation_remaining(0) == 1 && animation_remaining(80000) == 0.125);
	assert(animation_remaining(160000) == 0 && animation_remaining(200000) == 0);
	int64_t start = -1;
	animation_frame();
	assert(animation_timeout() == -1);
	assert(animation_step(&start) == 1 && animation_timeout() >= 0);
	wm.locked = true;
	animation_frame();
	assert(animation_step(&start) == 0 && start == 0 && animation_timeout() == -1);
	wm.locked = false;
}

int main(void) {
	test_animation();
	test_keyconfig();
	test_panels();
	test_gestures();
	test_workspace_cycle();
	test_dynamic_tiles();
	test_corner_tiles();
	struct Space desktop = {0};
	struct Window first = {.space = &desktop, .floating = true, .layout = {12, 45, 600, 400}};
	struct Window second = {.space = &desktop, .floating = true, .layout = {800, 45, 700, 500}};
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
	assert(!first.floating);
	toggle_tile(&first);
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
