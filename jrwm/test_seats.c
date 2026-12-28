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
	// Preserve the bar's physical dimensions and reserve the logical height.
	output.ui_scale = 2.;
	second.ui_scale = 0.5;
	assert(g_file_set_contents(path, "{\"panel_profiles\":{\"*\":{\"bars\":[{}]}}}", -1, NULL));
	panel_read();
	panel_layout(&output);
	panel_layout(&second);
	assert(output.panels[0].draw_height == PANEL && output.panels[0].height == PANEL/2);
	assert(second.panels[0].draw_height == PANEL && second.panels[0].height == PANEL*2);
	assert(output.windowed.height == 680-PANEL/2 && second.windowed.height == 1080-PANEL*2);
	output.ui_scale = 1.;
	desktop_remove_output(&second);

	// Reading a drag snapshot again must not repeat the pan.
	struct Space space = {.output = &output};
	struct Window window = {.space = &space, .floating = true, .layout = {-900, 200, 320, 200}};
	output.active = &space;
	wl_list_init(&wm.windows);
	wl_list_insert(&wm.windows, &window.link);
	const char *drag = "{\"canvas\":true,\"workspaces\":5,\"canvas_drags\":{"
	                   "\"DP-1\":{\"id\":2,\"x\":53,\"y\":-31}}}";
	assert(g_file_set_contents(path, drag, -1, NULL));
	panel_read();
	assert(canvas_grid == 10 && static_spaces == 1);
	panel_layout(&output);
	panel_layout(&output);
	assert(window.layout.x == -850 && window.layout.y == 170);
	assert(g_file_set_contents(path, "{\"workspaces\":9}", -1, NULL));
	panel_read();
	assert(!canvas_grid && static_spaces == 9);
	wl_list_init(&wm.windows);
	g_remove(path);
	g_rmdir(config);
	g_rmdir(base);
	g_rmdir(dir);
}

static void test_decoration_cursors(void) {
	assert(frame_edges(1, false, 400, 32, 180, 2) == 1);
	assert(frame_edges(1, false, 400, 32, 180, 16) == 0);
	assert(frame_edges(1, false, 400, 32, 1, 21) == 4);
	assert(frame_edges(1, false, 400, 32, 398, 21) == 8);
	assert(frame_edges(1, false, 400, 32, 2, 2) == 5);
	assert(frame_edges(1, false, 400, 32, 399, 2) == 9);
	assert(frame_edges(2, false, 400, 4, 1, 2) == 6);
	assert(frame_edges(2, false, 400, 4, 397, 2) == 10);
	assert(frame_edges(4, true, 4, 300, 2, 8) == 5);
	assert(frame_edges(8, true, 4, 300, 2, 297) == 10);
	assert(frame_edges(4, false, 4, 300, 2, 8) == 4);
	assert(!strcmp(frame_cursor(0, false), "default"));
	assert(!strcmp(frame_cursor(0, true), "pointer"));
	assert(!strcmp(frame_cursor(1, false), "ns-resize"));
	assert(!strcmp(frame_cursor(2, false), "ns-resize"));
	assert(!strcmp(frame_cursor(4, false), "ew-resize"));
	assert(!strcmp(frame_cursor(8, false), "ew-resize"));
	assert(!strcmp(frame_cursor(1|4, false), "nwse-resize"));
	assert(!strcmp(frame_cursor(2|8, false), "nwse-resize"));
	assert(!strcmp(frame_cursor(1|8, false), "nesw-resize"));
	assert(!strcmp(frame_cursor(2|4, false), "nesw-resize"));
}

static void test_gestures(void) {
	struct Gesture g = {.fingers = 3, .swipe = 3, .pinch = 3, .dx = -90, .dy = 10,
	                    .left = GESTURE_NEXT, .right = GESTURE_PREV, .up = GESTURE_RESTORE,
	                    .down = GESTURE_SHOW, .inward = GESTURE_SHOW, .outward = GESTURE_RESTORE};
	assert(gesture_action(g) == GESTURE_NEXT);
	g.dx = 90;
	assert(gesture_action(g) == GESTURE_PREV);
	g.dy = 95;
	assert(gesture_action(g) == GESTURE_NONE);
	g.dx = 10;
	assert(gesture_action(g) == GESTURE_SHOW);
	g.dy = -95;
	assert(gesture_action(g) == GESTURE_RESTORE);
	g.up = GESTURE_NONE;
	assert(gesture_action(g) == GESTURE_NONE);
	g.is_pinch = true;
	g.scale = 0.7;
	assert(gesture_action(g) == GESTURE_SHOW);
	g.scale = 1.4;
	assert(gesture_action(g) == GESTURE_RESTORE);
	g.outward = GESTURE_SHOW;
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

static void test_navigation(void) {
	struct Output left = {.windowed = {-1000, 40, 1000, 700}}, right = {.windowed = {0, 0, 1100, 700}};
	struct Space a = {.output = &left}, b = {.output = &right}, c = {0};
	left.active = &a;
	right.active = &b;
	struct Window first = {.space = &a, .floating = true, .layout = {-870, 130, 300, 240}};
	struct Window other = {.space = &a, .floating = true, .layout = first.layout};
	struct Window tile = {.space = &a, .layout = {-980, 100, 440, 320}};
	struct Window remote = {.space = &b, .floating = true, .layout = {110, 180, 680, 300}};
	struct Window hidden = {.space = &c, .minimized = true};
	struct Seat one = {.focused = &a, .focused_window = &first};
	struct Seat two = {.focused = &b, .focused_window = &remote};
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.spaces);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.seats, &one.link);
	wl_list_insert(&wm.seats, &two.link);
	wl_list_insert(&wm.spaces, &a.link);
	wl_list_insert(&a.link, &b.link);
	wl_list_insert(&b.link, &c.link);
	wl_list_insert(&wm.windows, &first.link);
	wl_list_insert(&first.link, &other.link);
	wl_list_insert(&other.link, &tile.link);
	wl_list_insert(&tile.link, &remote.link);
	wl_list_insert(&remote.link, &hidden.link);

	assert(!canvas_grid && !apply_gesture(&one, GESTURE_CANVAS));
	assert(apply_gesture(&one, GESTURE_OVERVIEW));
	assert(one.view.mode == VIEW_OVERVIEW && !two.view.mode);
	binding_view(&one, (union Arg){.i = VIEW_OVERVIEW});
	assert(!one.view.mode);
	canvas_grid = 10;
	assert(canvas_snap(-24) == -20 && canvas_snap(-25) == -30 && canvas_snap(26) == 30);
	canvas_pan(&a, 1303, -102);
	assert(first.layout.x == -2170 && first.layout.y == 230 && canvas_offscreen(&first));
	assert(tile.layout.x == -980 && remote.layout.x == 110);
	canvas_reveal(&first);
	assert(!canvas_offscreen(&first) && first.layout.x == -990 && first.layout.y == 230);
	canvas_grid = 5;
	assert(canvas_snap(-23) == -25 && canvas_snap(22) == 20);
	assert(apply_gesture(&one, GESTURE_CANVAS));
	assert(one.view.mode == VIEW_CANVAS && one.view.scale > 0);
	canvas_arrange(&one);
	assert(other.layout.x >= first.layout.x + first.layout.width);
	assert(!(other.layout.x % 5) && !(first.layout.y % 5));
	double anchor = one.view.x + 68/one.view.scale;
	canvas_zoom(&one.view, 1.25, 68, 0);
	g_assert_cmpfloat_with_epsilon(anchor, one.view.x + 68/one.view.scale, 0.001);
	binding_view(&one, (union Arg){.i = VIEW_CANVAS});
	assert(!one.view.mode && seat_window(&two) == &remote);
	focus_from_overview(&one, &hidden);
	assert(!hidden.minimized && left.active == &c && seat_window(&one) == &hidden);
	assert(right.active == &b && seat_window(&two) == &remote && !two.warp);
	focus_from_overview(&one, &remote);
	assert(one.focused == &b && seat_window(&one) == &remote && left.active == &c);
	canvas_grid = 0;
	canvas_pan(&a, 320, 320);
	assert(canvas_snap(17) == 17);
	g_list_free(one.recent);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.spaces);
}

static void test_live_zoom(void) {
	struct Output left = {.real = {0, 0, 900, 600}}, right = {.real = {900, 0, 900, 600}};
	left.windowed = left.real;
	right.windowed = right.real;
	struct Space a = {.output = &left}, b = {.output = &right};
	left.active = &a;
	right.active = &b;
	struct Window local = {.floating = true, .space = &a, .layout = {200, 150, 400, 300}};
	struct Window remote = {.floating = true, .space = &b, .layout = {1100, 150, 400, 300}};
	struct Seat one = {.focused = &a, .focused_window = &local, .pointer_x = 400, .pointer_y = 300};
	struct Seat two = {.focused = &b, .focused_window = &remote, .pointer_x = 1300, .pointer_y = 300};
	wl_list_init(&wm.outputs);
	wl_list_insert(&wm.outputs, &left.link);
	wl_list_insert(&wm.outputs, &right.link);
	wl_list_init(&wm.windows);
	wl_list_insert(&wm.windows, &local.link);
	wl_list_insert(&wm.windows, &remote.link);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.seats, &one.link);
	wl_list_insert(&wm.seats, &two.link);
	struct Gesture g = {.fingers = 2, .is_pinch = true, .scale = 1};
	assert(!pinch_zoom(&g, 0.8) && !canvas_zoom_live(&one, 0.8));
	canvas_grid = 10;
	g.scale = 1;
	double factor = pinch_zoom(&g, 0.9);
	factor *= pinch_zoom(&g, 0.5);
	g_assert_cmpfloat_with_epsilon(factor, 0.5, 0.0001);
	canvas_viewport(&left);
	assert(canvas_zoom_live(&one, factor));
	assert(left.canvas_scale == 0.5 && local.layout.x == 200);
	left.real.width = 1800;
	left.real.height = 1200;
	canvas_viewport(&left);
	assert(local.layout.x == 600 && local.layout.y == 450);
	assert(local.layout.width == 400 && local.layout.height == 300);
	assert(left.canvas_x == -400 && left.canvas_y == -300);
	one.pointer_x = 800;
	one.pointer_y = 600;
	left.windowed = left.real;
	assert(remote.layout.x == 1100 && remote.layout.width == 400 && !right.canvas_scale);
	assert(seat_window(&one) == &local && seat_window(&two) == &remote);
	assert(canvas_zoom_live(&one, pinch_zoom(&g, 1)));
	left.real = left.windowed = (struct Rect){0, 0, 900, 600};
	canvas_viewport(&left);
	one.pointer_x = 400;
	one.pointer_y = 300;
	assert(!left.canvas_x && !left.canvas_y);
	assert(local.layout.x == 200 && local.layout.y == 150);
	assert(local.layout.width == 400 && local.layout.height == 300);
	g.fingers = 3;
	assert(!pinch_zoom(&g, 0.6));
	one.op_window = &local;
	assert(!canvas_zoom_live(&one, 2));
	assert(canvas_zoom_live(&two, 2));
	assert(remote.layout.width == 400 && local.layout.width == 400 && right.canvas_scale == 2);
	one.op_window = NULL;
	wm.locked = true;
	assert(!canvas_zoom_live(&one, 2));
	wm.locked = false;
	one.view = (struct Navigation){.mode = VIEW_CANVAS, .scale = 0.5};
	assert(canvas_zoom_live(&one, 2) && one.view.scale == 1 && local.layout.width == 400);
	one.view.mode = VIEW_NONE;
	assert(canvas_zoom_live(&one, 0.01));
	assert(left.canvas_scale == 0.5 && local.layout.width == 400);
	assert(!canvas_zoom_live(&one, 0.8));
	one.pointer_y = 599;
	left.windowed.height = 550;
	one.pending_zoom = 1.2;
	canvas_reset_zoom(&one);
	assert(left.canvas_scale == 1 && !one.pending_zoom && right.canvas_scale == 2);
	double up = canvas_scroll_factor(-15);
	assert(up > 1 && up < 1.1);
	g_assert_cmpfloat_with_epsilon(up*canvas_scroll_factor(15), 1., 1e-10);
	g_assert_cmpfloat_with_epsilon(canvas_scroll_factor(-10)*canvas_scroll_factor(-5), up, 1e-10);

	// Clients can choose different cell dimensions under fractional scaling.
	struct Window adjacent = {.space = &a, .floating = true, .layout = {640, 150, 400, 300}};
	wl_list_insert(&wm.windows, &adjacent.link);
	local.layout.width = 490;
	canvas_reflow(&left);
	assert(local.layout.x+local.layout.width < adjacent.layout.x);
	local.layout.width = 400;
	canvas_reflow(&left);
	assert(local.layout.x == 200 && adjacent.layout.x == 640);
	assert(seat_window(&one) == &local && seat_window(&two) == &remote);
	canvas_grid = 0;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
}

static void test_canvas_placement(void) {
	struct Output left = {.windowed = {0, 0, 900, 600}}, right = {.windowed = {900, 0, 900, 600}};
	struct Space a = {.output = &left}, b = {.output = &right}, inactive = {.output = &left};
	left.active = &a;
	right.active = &b;
	struct Window anchor = {.space = &a, .layout = {200, 150, 360, 240}};
	struct Window remote = {.space = &b, .floating = true, .layout = {1030, 130, 500, 300}};
	struct Window old = {.space = &inactive, .floating = true, .layout = {-600, 150, 360, 240}};
	struct Seat one = {.focused = &a, .focused_window = &anchor};
	struct Seat two = {.focused = &b, .focused_window = &remote};
	a.focused = &anchor;
	inactive.focused = &old;
	wl_list_init(&wm.outputs);
	wl_list_insert(&wm.outputs, &left.link);
	wl_list_insert(&wm.outputs, &right.link);
	wl_list_init(&wm.windows);
	wl_list_insert(&wm.windows, &anchor.link);
	wl_list_insert(&anchor.link, &remote.link);
	wl_list_insert(&remote.link, &old.link);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.seats, &one.link);
	wl_list_insert(&wm.seats, &two.link);
	canvas_grid = 10;
	canvas_sync(0);
	assert(anchor.floating && old.space == &a && !inactive.focused);
	toggle_tile(&anchor);
	set_snap(&anchor, LEFT_HALF);
	assert(anchor.floating && anchor.snap == FREE);
	struct Window windows[8] = {0};
	for (int i = 0; i < 8; i++) {
		struct Window *w = &windows[i];
		w->layout = (struct Rect){200, 150, 360+i*3, 240+i*7};
		w->floating = true;
		w->csd = i % 2;
		wm.last_seat = &one;
		seat_focus_window(&one, &anchor);
		place_window(w);
		wl_list_insert(&wm.windows, &w->link);
		assert(w->canvas_anchor == &anchor);
		canvas_place(w, w->canvas_anchor);
		assert(w->layout.x % 10 == 0 && w->layout.y % 10 == 0);
		struct Window *other;
		wl_list_for_each(other, &wm.windows, link) {
			if (other == w || other->space != &a)
				continue;
			struct Rect p = w->layout, q = other->layout;
			int pad = 2*FRAME + 10;
			assert(p.x+p.width+pad <= q.x || q.x+q.width+pad <= p.x ||
			       p.y+p.height+pad <= q.y-(other->csd ? 0 : TITLE) ||
			       q.y+q.height+pad <= p.y-(w->csd ? 0 : TITLE));
		}
	}
	struct Window *next = &windows[0];
	assert(next->layout.x > anchor.layout.x && next->layout.x + next->layout.width > 900);
	seat_focus_window(&one, &anchor);
	binding_focus_tile(&one, (union Arg){.i = RIVER_WINDOW_V1_EDGES_RIGHT});
	assert(seat_window(&one) == next);
	canvas_reveal(next);
	assert(next->layout.x + next->layout.width + FRAME <= 900);
	assert(seat_window(&two) == &remote && remote.layout.x == 1030);
	binding_focus_tile(&one, (union Arg){.i = RIVER_WINDOW_V1_EDGES_LEFT});
	assert(seat_window(&one) == &anchor);
	binding_focus_tile(&one, (union Arg){.i = RIVER_WINDOW_V1_EDGES_BOTTOM});
	assert(seat_window(&one)->layout.y > anchor.layout.y);
	binding_focus_tile(&one, (union Arg){.i = RIVER_WINDOW_V1_EDGES_TOP});
	assert(seat_window(&one) == &anchor);
	// Dragging at an edge scrolls only this output, leaving the grab fixed.
	left.real = left.windowed;
	right.real = right.windowed;
	one.op_window = &anchor;
	one.dragged = true;
	one.pointer_x = 899;
	one.pointer_y = 300;
	int held_x = anchor.layout.x, other_x = next->layout.x;
	assert(canvas_edge_pan(&one, 100000));
	assert(canvas_edge_pan(&one, 101000));
	assert(anchor.layout.x == held_x && next->layout.x == other_x - 20);
	assert(remote.layout.x == 1030 && seat_window(&two) == &remote);
	one.pointer_x = 450;
	assert(!canvas_edge_pan(&one, 102000));
	one.pointer_x = one.pointer_y = 0;
	int other_y = next->layout.y;
	assert(canvas_edge_pan(&one, 103000));
	assert(next->layout.x == other_x && next->layout.y == other_y + 20);
	one.op_edges = RIVER_WINDOW_V1_EDGES_LEFT;
	assert(!canvas_edge_pan(&one, 120000));
	one.op_edges = 0;
	one.pointer_x = 901;
	assert(!canvas_edge_pan(&one, 120000));
	one.op_window = NULL;
	one.dragged = false;
	canvas_grid = 0;
	canvas_sync(10);
	assert(!anchor.floating && anchor.layout.x == 200);
	assert(old.space == &inactive && inactive.focused == &old);
	assert(seat_window(&two) == &remote);
	g_list_free(one.recent);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
}

static void test_launcher(void) {
	struct Output output = {.windowed = {0, 0, 1000, 720}};
	struct Space space = {.output = &output};
	struct Seat a = {.focused = &space}, b = {.focused = &space};
	output.active = &space;
	wl_list_init(&wm.outputs);
	wl_list_insert(&wm.outputs, &output.link);
	binding_launcher(&a, (union Arg){0});
	assert(output.menu_open && output.menu_seat == &a);
	assert(output.menu_panel == -1 && output.menu_x == 500);
	binding_launcher(&b, (union Arg){0});
	assert(output.menu_open && output.menu_seat == &b);
	binding_launcher(&b, (union Arg){0});
	assert(!output.menu_open);
	wm.last_seat = NULL;
	wl_list_init(&wm.outputs);
}

static void test_workspace_cycle(void) {
	struct Output left = {0}, right = {0};
	struct Space a = {.output = &left};
	struct Space b = {.output = &right};
	struct Space c = {0};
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

static void test_workspace_count(void) {
	struct Output left = {0}, right = {0};
	wl_list_init(&wm.outputs);
	wl_list_insert(&wm.outputs, &left.link);
	wl_list_insert(&wm.outputs, &right.link);
	static_spaces = 3;
	reconcile_workspaces();
	struct Space *a = wl_container_of(wm.spaces.next, a, link);
	struct Space *b = wl_container_of(a->link.next, b, link);
	struct Space *c = wl_container_of(b->link.next, c, link);
	left.active = c;
	c->output = &left;
	right.active = b;
	b->output = &right;
	struct Seat first = {.focused = c}, second = {.focused = b};
	struct Window one = {.space = a}, two = {.space = b}, three = {.space = c};
	wl_list_insert(&wm.windows, &one.link);
	wl_list_insert(&wm.windows, &two.link);
	wl_list_insert(&wm.windows, &three.link);
	wl_list_insert(&wm.seats, &first.link);
	wl_list_insert(&wm.seats, &second.link);
	seat_focus_window(&first, &three);
	seat_focus_window(&second, &two);
	static_spaces = 1;
	reconcile_workspaces();
	assert(wl_list_length(&wm.spaces) == 2 && left.active == a && right.active == b);
	assert(three.space == a && seat_window(&first) == &three && seat_window(&second) == &two);
	assert(!apply_gesture(&first, GESTURE_NEXT));
	binding_move_to_space(&first, (union Arg){.i = 2});
	binding_activate_space(&first, (union Arg){.i = 2});
	assert(three.space == a && first.focused == a);
	static_spaces = 3;
	reconcile_workspaces();
	assert(wl_list_length(&wm.spaces) == 3);
	binding_activate_next_idle_space(&first, (union Arg){0});
	assert(first.focused != a && second.focused == b);
	binding_activate_next_idle_space(&first, (union Arg){0});
	assert(wl_list_length(&wm.spaces) == 3);
	g_list_free(first.recent);
	g_list_free(second.recent);
	struct Space *space, *next;
	wl_list_for_each_safe(space, next, &wm.spaces, link) {
		wl_list_remove(&space->link);
		free(space);
	}
	static_spaces = 9;
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.outputs);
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
	animation_configure(true, 200);
	assert(animation_remaining(80000) == 0);
	animation_configure(true, 50);
	assert(animation_remaining(160000) == 0.125);
	animation_configure(true, 100);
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
	test_decoration_cursors();
	test_gestures();
	test_navigation();
	test_canvas_placement();
	test_live_zoom();
	test_launcher();
	test_workspace_cycle();
	test_workspace_count();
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
	assert(pointer_follows_focus && a.warp && b.warp);
	a.warp = b.warp = false;
	binding_switch(&a, (union Arg){.i = 1});
	assert(a.switch_target == &second && !b.switch_target && seat_window(&a) == &first);
	finish_switch(&a, false);
	assert(!a.warp && seat_window(&a) == &first);
	binding_switch(&a, (union Arg){.i = -1});
	finish_switch(&a, true);
	assert(a.warp && !b.warp && seat_window(&a) == &second && seat_window(&b) == &second);
	minimize_window(&first);
	binding_switch(&a, (union Arg){.i = 1});
	finish_switch(&a, true);
	assert(!first.minimized && seat_window(&a) == &first && seat_window(&b) == &second);
	assert(wm.windows.next == &second.link && second.link.next == &first.link);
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
