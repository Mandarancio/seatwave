// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <cairo.h>
#include <xkbcommon/xkbcommon.h>
#include <json-c/json.h>
#include <glib/gstdio.h>
#include "jrwm.h"

static void test_panels(void) {
	g_autofree char *dir = g_dir_make_tmp("jrwm-test-XXXXXX", NULL);
	assert(dir && g_setenv("XDG_RUNTIME_DIR", dir, TRUE));
	assert(g_setenv("WAYLAND_DISPLAY", "test", TRUE));
	g_autofree char *base = g_build_filename(dir, "seatwave-panels", NULL);
	g_autofree char *config = g_build_filename(base, "test", NULL);
	g_autofree char *path = g_build_filename(config, "panels.json", NULL);
	assert(g_mkdir_with_parents(config, 0700) == 0);
	struct Output output = {.available = {-1280, 40, 1280, 680}, .connector = "DP-1"};
	struct Output second = {.available = {0, 0, 1920, 1080}, .connector = "HDMI-A-1"};
	panel_read();
	assert(!adwaita_controls());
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
	assert(g_file_set_contents(path, "{\"canvas\":true,\"canvas_grid_enabled\":false}", -1, NULL));
	panel_read();
	assert(canvas_grid == 1 && static_spaces == 1 && canvas_snap(-17) == -17);
	window.layout.x = -853;
	canvas_drop(&window);
	assert(window.layout.x == -853);
	assert(g_file_set_contents(path, "{\"workspaces\":9,\"tab_accent\":123456}", -1, NULL));
	panel_read();
	assert(!canvas_grid && static_spaces == 9);
	assert(tab_accent() == 123456);
	assert(g_file_set_contents(path, "{\"decoration_style\":\"adwaita\"}", -1, NULL));
	panel_read();
	assert(adwaita_controls());
	struct Rect bounds = {50, 20, 800, 600};
	struct Rect tall = snap_rect(bounds, MAXIMIZE, false);
	struct Rect native = snap_rect(bounds, MAXIMIZE, true);
	assert(tall.y == bounds.y + 38 && tall.y + tall.height + FRAME == 620);
	assert(native.y == bounds.y + FRAME);
	struct Window tab = {.stack_id = 1};
	assert(tab_height(&tab, true, 6) == 32);
	tab.floating = true;
	assert(tab_height(&tab, true, 6) == 44);
	assert(g_file_set_contents(path, "{\"decoration_style\":\"compact\"}", -1, NULL));
	panel_read();
	assert(!adwaita_controls());
	struct Rect compact = snap_rect(bounds, MAXIMIZE, false);
	assert(compact.y == bounds.y + 32 && compact.height == tall.height + 6);
	assert(snap_rect(bounds, MAXIMIZE, true).height == native.height);
	wl_list_init(&wm.windows);
	g_remove(path);
	g_rmdir(config);
	g_rmdir(base);
	g_rmdir(dir);
}

static void test_frame_clip(void) {
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 108, 116);
	cairo_t *cr = cairo_create(surface);
	// The right strip rounds both ends of a client-drawn header, leaving
	// its controls and the rest of the client untouched.
	frame_clip(cr, 100, 80, 0, 24, 8, 20);
	assert(cairo_in_clip(cr, 103.5, 4.5));
	assert(cairo_in_clip(cr, 103.5, 83.5));
	assert(!cairo_in_clip(cr, 103.5, 44));
	assert(!cairo_in_clip(cr, 92, 5));
	assert(cairo_in_clip(cr, 100, 8));
	assert(!cairo_in_clip(cr, 99, 9));
	cairo_reset_clip(cr);
	// The upper backing fills transparent corners without covering the centre.
	frame_clip(cr, 100, 80, 0, 24, 1, 20);
	assert(cairo_in_clip(cr, 103, 5));
	assert(!cairo_in_clip(cr, 54, 5));
	cairo_reset_clip(cr);
	// Server-side headers meet the client along a straight seam.
	frame_clip(cr, 100, 80, COMPACT_TITLE, 24, 4, 0);
	assert(!cairo_in_clip(cr, 4.5, FRAME+COMPACT_TITLE+0.5));
	assert(cairo_in_clip(cr, 4.5, FRAME+COMPACT_TITLE+79.5));
	cairo_reset_clip(cr);
	frame_clip(cr, 100, 80, 0, 0, 4, 20);
	assert(!cairo_in_clip(cr, 4.5, 4.5));
	assert(cairo_in_clip(cr, 2, 4.5));
	cairo_destroy(cr);
	cairo_surface_destroy(surface);
}

static void test_tab_hint(void) {
	struct Rect bounds = {-1200, 40, 1200, 720};
	struct Window target = {.layout = {-960, 320, 600, 350}, .stack_id = 1};
	struct Rect hint = tab_hint_rect(&target, bounds);
	assert(hint.x+hint.width/2 == target.layout.x+target.layout.width/2);
	assert(hint.y >= bounds.y && hint.y+hint.height <= target.layout.y-titlebar_height-FRAME);
	target.layout.y = bounds.y+titlebar_height+FRAME;
	target.layout.x = -150;
	hint = tab_hint_rect(&target, bounds);
	assert(hint.y >= target.layout.y && hint.x+hint.width <= bounds.x+bounds.width);
	target.stack_id = 0;
	target.csd = true;
	target.layout.x = -1500;
	hint = tab_hint_rect(&target, bounds);
	assert(hint.x >= bounds.x && hint.y >= target.layout.y+titlebar_height);
}

static void test_tab_base(void) {
	uint32_t pixels[26][100] = {0};
	cairo_surface_t *surface = cairo_image_surface_create_for_data(
	    (unsigned char *)pixels, CAIRO_FORMAT_ARGB32, 100, 26, sizeof pixels[0]);
	cairo_t *cr = cairo_create(surface);
	cairo_move_to(cr, 72, 2); // A label can leave a current point.
	draw_tab_base(cr, (struct Rect){20, 0, 60, 26}, 0xffffff);
	cairo_surface_flush(surface);
	for (int y = 0; y < 26; y++)
		for (int x = 0; x < 100; x++)
			if (y < 14 || y >= 24 || (x >= 20 && x < 80))
				assert(!pixels[y][x]);
	assert(pixels[23][16] && pixels[23][83]);
	assert(!pixels[15][16] && !pixels[15][83]);
	cairo_destroy(cr);
	cairo_surface_destroy(surface);
}

static void test_decoration_cursors(void) {
	struct Window tab = {.stack_id = 1, .tab_rect = {42, -38, 140, 38}};
	assert(tab_height(&tab, true, 80) == COMPACT_TITLE-2);
	tab.floating = true;
	tab.snap = MAXIMIZE;
	assert(tab_height(&tab, true, 80) == tab_height(&tab, false, 80));
	tab.snap = FREE;
	assert(tab_height(&tab, true, 80) == 38);
	assert(tab_height(&tab, true, 2) == COMPACT_TITLE+FRAME+2);
	assert(tab_contains(&tab, 100, -38));
	assert(!tab_contains(&tab, 41, -12));
	assert(tab_contains(&tab, 41, -6));
	assert(tab_contains(&tab, 188, -3));
	assert(!tab_contains(&tab, 189, -3));
	assert(!tab_contains(&tab, 41, -2));
	const int insets[] = {5, 3, 2, 1, 1, 0, 0, 0};
	for (int row = 0; row < G_N_ELEMENTS(insets); row++) {
		int inset = insets[row];
		assert(!tab_contains(&tab, 41+inset, -38+row));
		assert(tab_contains(&tab, 42+inset, -38+row));
		assert(tab_contains(&tab, 181-inset, -38+row));
		assert(!tab_contains(&tab, 182-inset, -38+row));
	}
	assert(tab_contains(&tab, 42, -28));
	assert(!tab_contains(&tab, 42, -38));
	assert(!tab_contains(&tab, 181, -38));
	assert(!tab_contains(&tab, 182, -24));
	assert(!tab_contains(&tab, 100, 0));
	tab.stack_id = 0;
	assert(!tab_contains(&tab, 100, -10));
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
	assert(overview_reorder(1, 3));
	assert(wm.spaces.next == &b.link && wm.spaces.prev == &a.link);
	assert(one.focused == &a && left.active == &a && two.focused == &b && right.active == &b);
	assert(overview_reorder(3, 1));
	assert(wm.spaces.next == &a.link && a.link.next == &b.link);
	b.focused = &remote;
	assert(!overview_move(&one, &remote, 1));
	two.op_window = &other;
	assert(!overview_move(&one, &other, 2));
	two.op_window = NULL;
	assert(overview_move(&one, &other, 2));
	assert(other.space == &b && other.layout.x == 130 && other.layout.y == 90);
	assert(one.focused_window == &first && two.focused_window == &remote && b.focused == &remote);
	assert(overview_move(&one, &other, 1));
	assert(other.layout.x == first.layout.x && other.layout.y == first.layout.y);
	assert(!overview_move(&one, &other, 4));
	one.view.drag = &other;
	one.view.pressed = true;
	desktop_remove_window(&other);
	assert(!one.view.drag && !one.view.pressed);
	binding_view(&one, (union Arg){.i = VIEW_OVERVIEW});
	assert(!one.view.mode);
	canvas_grid = 10;
	assert(!overview_reorder(1, 2));
	assert(!overview_move(&one, &other, 2));
	assert(canvas_snap(-24) == -20 && canvas_snap(-25) == -30 && canvas_snap(26) == 30);
	canvas_pan(&a, 1303, -102);
	assert(first.layout.x == -2170 && first.layout.y == 230 && canvas_offscreen(&first));
	assert(tile.layout.x == -980 && remote.layout.x == 110);
	canvas_reveal(&first);
	animation_frame();
	step_view(&a);
	assert(a.shift_x == -1206 && a.shift_y == 0);
	a.shift_start -= 80000;
	step_view(&a);
	assert(a.shift_x < 0 && a.shift_x > -1206);
	a.shift_start -= 400000;
	step_view(&a);
	assert(!a.shift_x && !a.shift_start);
	assert(!canvas_offscreen(&first) && first.layout.x == -964 && first.layout.y == 230);
	canvas_grid = 5;
	assert(canvas_snap(-23) == -25 && canvas_snap(22) == 20);
	assert(apply_gesture(&one, GESTURE_CANVAS));
	assert(one.view.mode == VIEW_CANVAS && one.view.scale > 0);
	canvas_arrange(&one);
	assert(other.layout.x >= first.layout.x + first.layout.width);
	assert(!((other.layout.x+left.canvas_x) % 5) && !((first.layout.y+left.canvas_y) % 5));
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

static void test_map_zoom(void) {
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
	assert(!pinch_zoom(&g, 0.8) && !canvas_pinch_map(&one, 0.8));
	canvas_grid = 10;
	canvas_viewport(&left);
	canvas_viewport(&right);
	left.pilot = &two;
	binding_canvas_zoom(&one, (union Arg){.i=-1});
	assert(!left.zoom_step);
	left.pilot = NULL;
	for (int i = 0; i < 6; i++)
		binding_canvas_zoom(&one, (union Arg){.i=-1});
	assert(left.zoom_step == -2 && !right.zoom_step);
	left.real.width = right.real.x = 1200;
	left.real.height = 800;
	canvas_viewport(&left);
	canvas_viewport(&right);
	assert(left.ui_scale == 0.75 && local.layout.x == 350 && local.layout.y == 250);
	assert(local.layout.width == 400 && local.layout.height == 300);
	assert(remote.layout.x == 1400 && !right.canvas_x && right.ui_scale == 1.);
	binding_canvas_zoom(&one, (union Arg){0});
	left.real = left.windowed;
	right.real = right.windowed;
	canvas_viewport(&left);
	canvas_viewport(&right);
	assert(!left.zoom_base_width && left.ui_scale == 1. && !left.canvas_x && !left.canvas_y);
	assert(local.layout.x == 200 && local.layout.y == 150 && remote.layout.x == 1100);
	g.scale = 1;
	double factor = pinch_zoom(&g, 0.9);
	factor *= pinch_zoom(&g, 0.5);
	g_assert_cmpfloat_with_epsilon(factor, 0.5, 0.0001);
	assert(!canvas_pinch_map(&one, factor));
	one.view = (struct Navigation){.mode = VIEW_CANVAS, .scale = 0.5};
	assert(canvas_pinch_map(&one, 2) && one.view.scale == 1);
	assert(!canvas_pinch_map(&two, 2));
	assert(local.layout.x == 200 && local.layout.width == 400 && remote.layout.x == 1100);
	assert(seat_window(&one) == &local && seat_window(&two) == &remote);
	wm.locked = true;
	assert(!canvas_pinch_map(&one, factor));
	wm.locked = false;
	one.view.pressed = true;
	assert(!canvas_pinch_map(&one, factor));
	g.fingers = 3;
	assert(!pinch_zoom(&g, 0.6));
	canvas_grid = 0;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
}

// Each launch focuses the new client and can pan the viewport. Compare
// world positions so a pan cannot hide one-directional growth or a reflow.
static void test_canvas_growth(int grid) {
	struct Output o = {.windowed = {0, 0, 1280, 676}, .canvas_x = -17, .canvas_y = 33};
	struct Space space = {.output = &o};
	struct Window windows[9] = {0};
	struct Rect placed[9];
	o.active = &space;
	wl_list_init(&wm.outputs);
	wl_list_insert(&wm.outputs, &o.link);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	canvas_grid = grid;
	bool left = false, right = false, top = false, bottom = false;
	for (int i = 0; i < 9; i++) {
		struct Window *w = &windows[i];
		w->layout = (struct Rect){400, 180, 470, 330};
		w->floating = true;
		w->space = &space;
		wl_list_insert(&wm.windows, &w->link);
		canvas_place(w, space.focused);
		space.focused = w;
		canvas_reveal(w);
		struct Rect r = w->layout;
		r.x += o.canvas_x;
		r.y += o.canvas_y;
		assert(r.x % grid == 0 && r.y % grid == 0);
		assert(r.width == 470 && r.height == 330);
		for (int j = 0; j < i; j++) {
			assert(windows[j].layout.x+o.canvas_x == placed[j].x);
			assert(windows[j].layout.y+o.canvas_y == placed[j].y);
			assert(abs(r.x-placed[j].x) >= 470+2*FRAME+10 ||
			       abs(r.y-placed[j].y) >= 330+2*FRAME+titlebar_height+10);
		}
		placed[i] = r;
		left |= r.x < placed[0].x;
		right |= r.x > placed[0].x;
		top |= r.y < placed[0].y;
		bottom |= r.y > placed[0].y;
	}
	assert(left && right && top && bottom);
	// A replacement should reuse the central hole before extending the bounds.
	windows[0].layout = (struct Rect){0, 0, 470, 330};
	canvas_place(&windows[0], &windows[1]);
	assert(windows[0].layout.x+o.canvas_x == placed[0].x);
	assert(windows[0].layout.y+o.canvas_y == placed[0].y);
	canvas_grid = 0;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
}

static void test_dialog_placement(void) {
	struct Output left = {.windowed = {-1000, 40, 1000, 700}}, right = {.windowed = {0, 0, 900, 600}};
	struct Space a = {.output = &left}, b = {.output = &right};
	left.active = &a;
	right.active = &b;
	struct Window parent = {.space = &a, .layout = {-930, 160, 480, 360}, .csd = true};
	struct Window other = {.space = &b, .layout = {120, 80, 320, 280}};
	struct Window child = {.space = &b, .origin_pending = true, .has_origin = true};
	struct Seat one = {.focused = &a}, two = {.focused = &b};
	wl_list_init(&wm.outputs);
	wl_list_insert(&wm.outputs, &left.link);
	wl_list_insert(&wm.outputs, &right.link);
	wl_list_init(&wm.windows);
	wl_list_insert(&wm.windows, &parent.link);
	wl_list_insert(&wm.windows, &other.link);
	wl_list_insert(&wm.windows, &child.link);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.seats, &one.link);
	wl_list_insert(&wm.seats, &two.link);
	seat_focus_window(&one, &parent);
	seat_focus_window(&two, &other);
	seat_focus_window(&two, &child);
	set_dialog_parent(&child, &parent);
	assert(child.space == &a && child.floating && child.dialog && !child.origin_pending);
	assert(seat_window(&one) == &child && seat_window(&two) == &other);
	center_dialog(&child);
	assert(child.center_pending && child.float_requested);
	child.float_requested = false;
	child.layout = (struct Rect){0, 0, 240, 160};
	center_dialog(&child);
	assert(child.layout.x == -810 && child.layout.y == 260+titlebar_height/2);
	assert(!child.center_pending && !parent.floating && parent.layout.x == -930);
	child.layout.x += 50;
	center_dialog(&child);
	assert(child.layout.x == -760); // A later frame must respect manual moves.

	parent.floating = true;
	child.csd = true;
	child.layout.width = 800;
	set_dialog_parent(&child, NULL);
	set_dialog_parent(&child, &parent);
	center_dialog(&child);
	assert(child.layout.x == left.windowed.x+FRAME && child.layout.y == 260);

	canvas_grid = 10;
	set_dialog_parent(&child, NULL);
	set_dialog_parent(&child, &parent);
	center_dialog(&child);
	assert(child.layout.x == left.windowed.x+FRAME+32);
	assert(child.layout.x+400 == parent.layout.x+240 && child.layout.y == 260);
	assert(other.layout.x == 120 && seat_window(&two) == &other);
	replace_window(&child);
	assert(seat_window(&one) == &parent);
	canvas_grid = 0;
	g_list_free(one.recent);
	g_list_free(two.recent);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
}

static void test_canvas_neighbors(void) {
	struct Output o = {.windowed = {0, 0, 1200, 780}};
	struct Space space = {.output = &o}, other = {0};
	struct Window w[10] = {0};
	struct Seat a = {.focused = &space}, b = {.focused = &space};
	o.active = &space;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.outputs, &o.link);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);
	canvas_grid = 10;
	int down = 180+titlebar_height+20;
	for (int i = 0; i < G_N_ELEMENTS(w); i++) {
		w[i].space = &space;
		w[i].floating = true;
		w[i].layout = (struct Rect){300+i*260,300,240,180};
		wl_list_insert(&wm.windows, &w[i].link);
	}
	w[3].layout.x = 40;
	w[4].layout = (struct Rect){300,300+down,240,180};
	w[5].layout = (struct Rect){300,300-down,240,180};
	w[6].layout.x = 325; // Deliberate overlap.
	w[7].layout = w[1].layout;
	w[7].space = &other;
	w[8].layout = w[1].layout;
	w[8].minimized = true;
	seat_focus_window(&a, &w[0]);
	seat_focus_window(&b, &w[2]);
	struct Rect original = w[0].layout;
	struct Rect larger = {300,300,290,215};
	canvas_resize(w, larger);
	assert(w[1].layout.x == 610 && w[2].layout.x == 870 && w[2].layout.width == 240);
	assert(w[4].layout.y == 335+down && w[5].layout.y == 300-down);
	assert(w[3].layout.x == 40 && w[6].layout.x == 325 && w[7].layout.x == 560 && w[8].layout.x == 560);
	canvas_resize(w, original);
	assert(w[1].layout.x == 560 && w[2].layout.x == 820 && w[4].layout.y == 300+down);
	b.op_window = &w[1];
	canvas_resize(w, larger);
	assert(w[1].layout.x == 560 && w[2].layout.x == 820);
	canvas_resize(w, original);
	b.op_window = NULL;

	set_snap(w, MAXIMIZE);
	assert(w[1].layout.x == 1216 && w[2].layout.x == 1476 && w[3].layout.x == -256);
	assert(w[4].layout.y == 780+16+titlebar_height && w[5].layout.y == -196);
	assert(canvas_window(w) && is_maximized(w) && w->snap == FREE);
	assert(w->layout.x == FRAME && w->layout.y == titlebar_height+FRAME);
	assert(w->layout.width == 1200-2*FRAME && w->layout.height == 780-titlebar_height-2*FRAME);
	seat_focus_window(&a, &w[1]);
	canvas_sync(10);
	assert(is_maximized(w) && seat_window(&b) == &w[2]);
	canvas_pan(&space, 30, -10);
	assert(w->layout.x == FRAME-30 && w->layout.y == titlebar_height+FRAME+10);
	set_snap(w, FREE);
	assert(w[0].layout.x == 270 && w[0].layout.y == 310);
	assert(w[1].layout.x == 530 && w[2].layout.x == 790 && w[3].layout.x == 10);
	assert(w[4].layout.y == 310+down && w[5].layout.y == 310-down);
	canvas_pan(&space, -30, 10);

	// A border drag starts at the expanded edge, including client limits.
	w->max_width = 900;
	set_snap(w, MAXIMIZE);
	assert(w->layout.width == 900 && w[1].layout.x == FRAME+900+20);
	struct Rect narrowed = w->layout;
	narrowed.width -= 45;
	canvas_resize(w, narrowed);
	assert(!is_maximized(w) && w[1].layout.x == FRAME+855+20);
	canvas_resize(w, original);
	assert(w[1].layout.x == 560 && w[2].layout.x == 820 && w[3].layout.x == 40);
	w->max_width = 0;

	w[2].layout.x = 1600; // Only the stack is in magnetic range.
	stack_window(&w[9], w);
	assert(same_stack(w, &w[9]) && !canvas_window(w) && canvas_window(&w[9]));
	toggle_pair(&w[1]);
	assert(same_group(&w[9], &w[1]) && w[1].layout.x == 556);
	seat_focus_window(&a, &w[9]);
	set_snap(&w[9], MAXIMIZE);
	binding_tabs(&a, (union Arg){.i=1});
	assert(seat_window(&a) == w && is_maximized(w) && canvas_window(w) && seat_window(&b) == &w[2]);
	set_snap(w, FREE);
	assert(w[1].layout.x == 556 && same_group(w, &w[1]));
	canvas_move(w, -300, -60);
	assert(w[1].layout.x == -44 && w[1].layout.y == -60);
	a.view = (struct Navigation){.mode=VIEW_CANVAS, .drag=w};
	assert(canvas_held(&w[1]));
	start_pointer_op(&b, &w[1], 0);
	assert(!b.op_window);
	a.view = (struct Navigation){0};
	canvas_arrange(&a);
	assert(w[1].layout.x-w->layout.x == 256 && w[1].layout.y == w->layout.y);
	assert(w[9].tab_hidden && seat_window(&b) == &w[2]);

	// The active stack survives mode switches on one workspace. Returning
	// clients to different home workspaces must not leave a hidden orphan.
	w[9].home = &other;
	w[9].home_floating = true;
	canvas_grid = 0;
	canvas_sync(10);
	assert(!w[9].tab_hidden && !w[9].stack_id && w[9].space == &other);
	assert(!w->stack_id && same_group(w, &w[1]));
	g_list_free(a.recent);
	g_list_free(b.recent);
	wm.last_seat = NULL;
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
			       p.y+p.height+pad <= q.y-(other->csd ? 0 : COMPACT_TITLE) ||
			       q.y+q.height+pad <= p.y-(w->csd ? 0 : COMPACT_TITLE));
		}
	}
	struct Window *next = &windows[0];
	assert(next->layout.x > anchor.layout.x && next->layout.x + next->layout.width > 900);
	seat_focus_window(&one, &anchor);
	binding_focus_tile(&one, (union Arg){.i = RIVER_WINDOW_V1_EDGES_RIGHT});
	assert(seat_window(&one) == next);
	canvas_reveal(next);
	assert(next->layout.x + next->layout.width + FRAME == 900-32);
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
	assert(canvas_edge_pan(&one, 116667));
	assert(anchor.layout.x == held_x && next->layout.x == other_x - 20);
	assert(remote.layout.x == 1030 && seat_window(&two) == &remote);
	one.pointer_x = 450;
	assert(!canvas_edge_pan(&one, 117000));
	one.pointer_x = one.pointer_y = 0;
	int other_y = next->layout.y;
	assert(canvas_edge_pan(&one, 118000));
	assert(canvas_edge_pan(&one, 134667));
	assert(next->layout.x == other_x && next->layout.y == other_y + 20);
	one.op_edges = RIVER_WINDOW_V1_EDGES_LEFT;
	assert(!canvas_edge_pan(&one, 120000));
	one.op_edges = 0;
	one.pointer_x = 901;
	assert(!canvas_edge_pan(&one, 120000));
	one.op_window = NULL;
	one.dragged = false;

	// Overlap survives a drop and a pan. Keep the pointer's grip while
	// sliding the viewport, then round the final position in world space.
	anchor.layout.x = next->layout.x+2;
	anchor.layout.y = next->layout.y-2;
	canvas_drop(&anchor);
	assert(anchor.layout.x == next->layout.x && anchor.layout.y == next->layout.y);
	one.op_window = &anchor;
	held_x = anchor.layout.x;
	canvas_pan(&a, 30, 0);
	assert(anchor.layout.x == held_x && next->layout.x == held_x-30);
	one.op_window = NULL;
	one.view = (struct Navigation){.mode = VIEW_CANVAS, .pressed = true, .moved = true,
	                               .drag = &anchor, .scale = 0.5, .x = 450, .y = 300};
	one.x = 899;
	one.y = 300;
	one.edge_time = 0;
	double relative = anchor.layout.x-one.view.x;
	assert(canvas_edge_pan(&one, 180000));
	assert(canvas_edge_pan(&one, 188333));
	assert(canvas_edge_pan(&one, 196667));
	assert(anchor.layout.x == held_x+40 && anchor.layout.x-one.view.x == relative);
	assert(one.view.origin_x == 40 && remote.layout.x == 1030);
	one.view = (struct Navigation){0};
	left.canvas_x += 3;
	canvas_drop(&anchor);
	assert((left.canvas_x+anchor.layout.x)%10 == 0);

	// A corner drop fits the decorated frame, then gently overshoots the inset.
	one.pointer_x = 899;
	one.pointer_y = 599;
	one.op_window = &anchor;
	one.op_start_x = 560;
	one.op_start_y = 380;
	one.op_start_w = 360;
	one.op_start_h = 240;
	one.dragged = one.op_release = true;
	animation_configure(true, 100);
	manage_pointer_op(&one);
	assert(!one.op_window && anchor.layout.x+360+FRAME == 900-32);
	assert(anchor.layout.y+240+FRAME == 600-32);
	animation_frame();
	step_view(&a);
	assert(a.shift_x > 32 && a.shift_y > 32);
	a.shift_start -= 110000;
	step_view(&a);
	assert(a.shift_x < 0 && a.shift_y < 0);
	a.shift_start -= 160000;
	step_view(&a);
	assert(!a.shift_x && !a.shift_y);

	// Tight fits split the spare pixels. An exact fit stays flush.
	anchor.layout = (struct Rect){-1, -8, 900-2*FRAME-12, 600-2*FRAME-titlebar_height};
	canvas_reveal(&anchor);
	assert(anchor.layout.x == FRAME+6 && anchor.layout.y == FRAME+titlebar_height);
	animation_configure(false, 100);
	step_view(&a);
	assert(!a.shift_x && !a.shift_y);
	animation_configure(true, 100);

	// Swipe travel is cumulative, reversible and independent of grid spacing.
	int x = left.canvas_x, y = left.canvas_y;
	struct Gesture swipe = {.fingers = 3, .swipe = 3, .dx = -17.3, .dy = 11.6};
	swipe_motion(&one, swipe, false, false);
	assert(left.canvas_x == x+17 && left.canvas_y == y-12);
	swipe.previous_dx = swipe.dx;
	swipe.previous_dy = swipe.dy;
	swipe.dx = swipe.dy = 0;
	swipe_motion(&one, swipe, false, false);
	assert(left.canvas_x == x && left.canvas_y == y);
	swipe_motion(&one, swipe, true, false);
	left.pilot = &two;
	swipe_motion(&one, swipe, false, false);
	left.pilot = NULL;
	swipe.swipe = 0;
	swipe_motion(&one, swipe, false, false);
	assert(left.canvas_x == x && left.canvas_y == y);
	assert(remote.layout.x == 1030 && seat_window(&two) == &remote);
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
	struct Rect menu = launcher_rect(&output, 1000, 720);
	assert(menu.x == 133 && menu.y == 78);
	struct Panel panel = {0};
	struct Output other = {.menu_panel = 0, .menu_x = 30, .panels = &panel, .panel_count = 1};
	menu = launcher_rect(&other, 1000, 720);
	assert(menu.x == 8 && menu.y+menu.height == 712);
	other.panels[0].top = true;
	other.menu_x = 999;
	menu = launcher_rect(&other, 1000, 720);
	assert(menu.x+menu.width == 992 && menu.y == 8);
	menu = launcher_rect(&other, 640, 480);
	assert(menu.x == 8 && menu.y == 8 && menu.width == 624 && menu.height == 464);
	binding_launcher(&b, (union Arg){0});
	assert(output.menu_open && output.menu_seat == &b);
	binding_launcher(&b, (union Arg){0});
	assert(!output.menu_open);

	struct Window window = {.space = &space};
	output.windowed = (struct Rect){-1000, 44, 1000, 676};
	output.ui_scale = 1.5;
	window_menu(&window, &a, -900, 104);
	assert(output.menu_open && output.menu_window == &window && output.menu_seat == &a);
	assert(output.menu_x == 150 && output.menu_y == 90 && output.selection == -1);
	window_menu(&window, &b, -600, 244);
	assert(output.menu_seat == &b && output.menu_x == 600 && output.menu_y == 300);
	binding_launcher(&a, (union Arg){0});
	assert(output.menu_open && !output.menu_window && output.menu_seat == &a);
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
	wl_list_insert(&wm.outputs, &left.link);
	wl_list_insert(&left.link, &right.link);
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
	left.windowed = (struct Rect){0,0,1200,800};
	struct Gesture swipe = {.swipe=3, .fingers=3, .dx=-150, .left=GESTURE_NEXT};
	swipe_motion(&first, swipe, false, false);
	assert(left.active == &a && left.swipe_x == -600 && left.peer_x == 1200);
	assert(left.slide_peer == c.uid && !right.swipe_x);
	swipe_motion(&first, swipe, true, true);
	animation_frame();
	step_slide(&left);
	assert(left.active == &a && left.swipe_x == -600);
	left.settle_start -= 500000;
	step_slide(&left);
	assert(!left.slide_peer && !left.swipe_x);
	swipe_motion(&first, swipe, false, false);
	swipe_motion(&first, swipe, true, false);
	assert(left.swipe_x == 600 && left.peer_x == -1200 && left.slide_peer == a.uid);
	assert(left.active == &c && first.focused == &c);
	assert(right.active == &b && second.focused_window == &window);
	assert(apply_gesture(&first, GESTURE_PREV));
	assert(left.active == &a && first.focused == &a);
	reset_slide(&left);
	swipe = (struct Gesture){.swipe=3, .fingers=3, .dy=90, .down=GESTURE_NEXT};
	swipe_motion(&first, swipe, false, false);
	assert(left.peer_y == -800 && left.swipe_y == 240);
	swipe_motion(&first, swipe, true, false);
	assert(left.active == &c && left.swipe_y == -560 && left.peer_y == 800);
	assert(left.swipe_y+left.peer_y == 240 && !left.swipe_x);
	animation_configure(false, 100);
	step_slide(&left);
	assert(!left.slide_peer && !left.swipe_y);
	animation_configure(true, 100);
	wm.last_seat = NULL;
	wl_list_init(&wm.outputs);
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
	left.real = left.windowed = (struct Rect){-1200, 0, 1200, 800};
	three.layout = (struct Rect){-950, 100, 440, 300};
	three.floating = true;
	first.pointer_x = -1;
	first.pointer_y = 300;
	start_pointer_op(&first, &three, 0);
	first.op_pending = false; // no compositor in this fixture
	first.dragged = true;
	assert(!edge_workspace(&first, &left));
	first.op_workspace = true;
	assert(edge_workspace(&first, &left) == 1);
	assert(!edge_workspace(&first, &right) && !edge_workspace(&second, &left));
	first.pointer_x = -1199;
	assert(edge_workspace(&first, &left) == 2);
	first.pointer_x = -900;
	assert(!edge_workspace(&first, &left));
	first.pointer_x = -1;
	mosaic = true;
	assert(!edge_workspace(&first, &left));
	mosaic = false;
	update_pointer_op(&first, 810, 0);
	finish_pointer_op(&first);
	manage_pointer_op(&first);
	assert(three.space == a && three.layout.x == -950 && three.snap == FREE);
	assert(left.active == c && second.focused == b && seat_window(&second) == &two);
	three.space = c;
	a->focused = &one;
	seat_focus_window(&first, &three);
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

static void test_mixed_focus(void) {
	struct Output output = {.windowed = {0, 0, 1200, 800}};
	struct Space space = {.output = &output, .layout = tiled_layout}, inactive = {.output = &output};
	output.active = &space;
	struct Window tile = {.space = &space, .tile = {0, 0, 600, 800}, .layout = {4, 32, 592, 764}};
	struct Window floating = {.space = &space, .floating = true, .layout = {500, 300, 240, 200}};
	struct Window hidden = {.space = &space, .layout = {350, 300, 100, 200}, .minimized = true};
	struct Window away = {.space = &inactive, .layout = {350, 300, 100, 200}};
	struct Seat a = {.focused = &space, .focused_window = &floating};
	struct Seat b = {.focused = &space, .focused_window = &tile};
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);
	wl_list_insert(&wm.windows, &tile.link);
	wl_list_insert(&wm.windows, &floating.link);
	wl_list_insert(&wm.windows, &hidden.link);
	wl_list_insert(&wm.windows, &away.link);
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_LEFT});
	assert(seat_window(&a) == &tile && seat_window(&b) == &tile);
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_RIGHT});
	assert(seat_window(&a) == &floating && seat_window(&b) == &tile);
	floating.snap = MAXIMIZE;
	floating.layout = output.windowed;
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_LEFT});
	assert(seat_window(&a) == &tile && floating.snap == MAXIMIZE);
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_RIGHT});
	assert(seat_window(&a) == &floating && hidden.minimized && !b.warp);
	canvas_grid = 10;
	// Directional focus uses the expanded frame, even when the saved
	// position would put the neighbor on the opposite side.
	floating.snap = FREE;
	floating.canvas_restore = (struct Rect){-1000, 300, 240, 200};
	tile.layout.x = -610;
	binding_focus_tile(&a, (union Arg){.i = RIVER_WINDOW_V1_EDGES_LEFT});
	assert(seat_window(&a) == &tile && !tile.floating && a.reveal_focus);
	canvas_grid = 0;
	g_list_free(a.recent);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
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
	assert(g_file_set_contents(path, "XF86MonBrightnessUp = brightness-up\n"
	                          "XF86MonBrightnessDown = brightness-down\n"
	                          "XF86AudioRaiseVolume = volume-up\nXF86AudioLowerVolume = volume-down\n"
	                          "XF86AudioMute = toggle-mute\nXF86AudioMicMute = toggle-mic-mute\n", -1, NULL));
	assert(read_keyconfig(path, true));
	assert(active_binds[0].key == XKB_KEY_XF86MonBrightnessUp && active_binds[0].arg.i == 1);
	assert(active_binds[1].key == XKB_KEY_XF86MonBrightnessDown && active_binds[1].arg.i == -1);
	assert(active_binds[2].key == XKB_KEY_XF86AudioRaiseVolume && !strcmp(active_binds[2].arg.v[3], "+5%"));
	assert(active_binds[3].key == XKB_KEY_XF86AudioLowerVolume && !strcmp(active_binds[3].arg.v[3], "-5%"));
	assert(active_binds[4].key == XKB_KEY_XF86AudioMute && !strcmp(active_binds[4].arg.v[1], "set-sink-mute"));
	assert(active_binds[5].key == XKB_KEY_XF86AudioMicMute && !strcmp(active_binds[5].arg.v[1], "set-source-mute"));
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
	struct Rect bounds = {-1000, 40, 1000, 700}, window = {-900, 60, 800, 600};
	struct Rect card = {300, 100, 400, 200};
	struct Rect r = overview_rect(card, window, bounds, 0);
	assert(r.x == 100 && r.y == 20 && r.width == 800 && r.height == 600);
	r = overview_rect(card, window, bounds, 0.5);
	assert(r.x == 200 && r.y == 60 && r.width == 600 && r.height == 400);
	assert(overview_rect(card, window, bounds, 1).x == card.x);
	window.x = 100;
	assert(overview_rect(card, window, bounds, 0).x == card.x);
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

static void test_previews(void) {
	assert(preview_scale(1600, 900, 400, 300) == 0.25);
	assert(preview_scale(900, 1600, 400, 200) == 0.125);
	assert(preview_scale(100, 100, 300, 200) == 2);
	assert(preview_scale(0, 900, 400, 300) == 0);
	// A second frame must replace the first without modifying the source.
	uint32_t pixels[] = {0x00123456, 0x00ff0000};
	cairo_surface_t *image = preview_update(NULL, pixels, 2, 1, WL_SHM_FORMAT_XBGR8888);
	assert(image);
	cairo_surface_flush(image);
	uint32_t *row = (uint32_t *)cairo_image_surface_get_data(image);
	assert(row[0] == 0xff563412 && row[1] == 0xff0000ff);
	assert(pixels[0] == 0x00123456);
	pixels[0] = 0x000000ff;
	assert(preview_update(image, pixels, 2, 1, WL_SHM_FORMAT_XBGR8888) == image);
	cairo_surface_flush(image);
	assert(row[0] == 0xffff0000);
	pixels[0] = 0x80123456;
	preview_update(image, pixels, 2, 1, WL_SHM_FORMAT_ABGR8888);
	cairo_surface_flush(image);
	assert(row[0] == 0x80563412);
	preview_update(image, pixels, 2, 1, WL_SHM_FORMAT_XRGB8888);
	cairo_surface_flush(image);
	assert(row[0] == 0xff123456);
	cairo_surface_destroy(image);
	assert(!preview_update(NULL, pixels, 2, 1, WL_SHM_FORMAT_RGB565));
	assert(!preview_get("", NULL));
	assert(preview_timeout(-1) == -1);
	assert(preview_timeout(16) == 16);
}

static bool overlaps(struct Rect a, struct Rect b) {
	return a.x < b.x+b.width && b.x < a.x+a.width && a.y < b.y+b.height && b.y < a.y+a.height;
}

static void test_floating_placement(void) {
	wl_list_init(&wm.windows);
	struct Space space = {0}, hidden = {0};
	struct Rect bounds = {-1280, 40, 1280, 680};
	struct Window first = {.space = &space, .layout = {-1276, 72, 600, 644}};
	struct Window other = {.space = &hidden, .layout = {-660, 72, 650, 644}};
	struct Window w = {.space = &space, .layout = {-900, 200, 520, 360}};
	wl_list_insert(&wm.windows, &first.link);
	wl_list_insert(&wm.windows, &other.link);
	wl_list_insert(&wm.windows, &w.link);
	place_floating(&w, bounds);
	assert(w.layout.width == 520 && w.layout.height == 360);
	assert(w.layout.x >= first.layout.x+first.layout.width+2*FRAME);
	assert(first.layout.x == -1276 && first.layout.width == 600);
	w.layout.width = 900;
	place_floating(&w, bounds);
	assert(!overlaps(w.layout, first.layout) && w.layout.x+w.layout.width <= -FRAME);
	first.minimized = true;
	place_floating(&w, bounds);
	assert(w.layout.x == bounds.x+(bounds.width-w.layout.width)/2);
	first.minimized = false;
	first.layout.width = 1100;
	w.layout.width = 520;
	place_floating(&w, bounds);
	assert(w.layout.x+w.layout.width == -FRAME);
	wl_list_init(&wm.windows);
}

static void test_mosaic(void) {
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.spaces);
	struct Space *space = create_space();
	struct Output o = {.active = space, .windowed = {100, 50, 1280, 680}};
	space->output = &o;
	wl_list_insert(&wm.outputs, &o.link);
	wl_list_insert(&wm.spaces, &space->link);
	struct Seat a = {.focused = space}, b = {.focused = space};
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);
	struct Window windows[9] = {0};
	mosaic = true;
	// A small second window fits beside the first without recentering it.
	struct Window small = {.space = space, .floating = true, .preferred = {0,0,320,280}};
	struct Window more = {.space = space, .floating = true, .preferred = {0,0,300,280}};
	wl_list_insert(&wm.windows, &small.link);
	mosaic_manage();
	struct Rect fixed = small.layout;
	wl_list_insert(&wm.windows, &more.link);
	mosaic_manage();
	mosaic_manage();
	assert(!memcmp(&fixed, &small.layout, sizeof fixed) && !overlaps(small.layout, more.layout));
	wl_list_remove(&small.link);
	wl_list_remove(&more.link);
	mosaic = false;
	mosaic_leave();
	mosaic = true;
	for (int i = 0; i < 8; i++) {
		if (i >= 5)
			binding_activate_space(&a, (union Arg){.i = 1});
		struct Window *w = &windows[i];
		w->preferred = (struct Rect){0, 0, 800, 500};
		w->layout = (struct Rect){121, 71, 800, 500};
		w->space = space;
		w->floating = true;
		wl_list_insert(&wm.windows, &w->link);
		seat_focus_window(&a, w);
		mosaic_manage();
		if (i == 0) {
			assert(w->layout.x == 340 && w->layout.width == 800);
			assert(static_spaces == 2);
		}
		if (i == 1) {
			assert(windows[0].layout.x+windows[0].layout.width < w->layout.x);
			mosaic_drop(w, windows[0].layout.x+20, windows[0].layout.y+20);
			mosaic_manage();
			assert(w->layout.x < windows[0].layout.x);
			set_snap(w, TOP_RIGHT);
			mosaic_manage();
			assert(w->layout.x > windows[0].layout.x && w->layout.height < 340);
			set_snap(w, FREE);
			set_snap(w, MAXIMIZE);
			mosaic_manage();
			assert(w->space != space && w->space == o.active && w->mosaic_home == space);
			assert(static_spaces == 3 && seat_window(&a) == w);
			set_snap(w, FREE);
			mosaic_manage();
			assert(w->space == space && o.active == space && static_spaces == 2);
			w->fullscreen = true;
			mosaic_manage();
			assert(o.active != space && o.active == w->space);
			w->fullscreen = false;
			mosaic_manage();
			assert(w->space == space && o.active == space);
			seat_focus_window(&b, &windows[0]);
		}
	}
	struct Space *next_room = windows[4].space;
	assert(next_room != space && static_spaces == 3);
	for (int i = 0; i < 8; i++) {
		assert(windows[i].space == (i < 4 ? space : next_room));
		for (int j = 0; j < i; j++)
			if (windows[i].space == windows[j].space)
				assert(!overlaps(windows[i].layout, windows[j].layout));
	}
	assert(o.active == next_room && seat_window(&a) == &windows[7]);
	// Both existing groups are full. Opening another window on the first
	// workspace must skip the second and create another spare.
	binding_activate_space(&a, (union Arg){.i = 1});
	windows[8].space = space;
	windows[8].preferred = windows[0].preferred;
	windows[8].floating = true;
	wl_list_insert(&wm.windows, &windows[8].link);
	seat_focus_window(&a, &windows[8]);
	mosaic_manage();
	assert(static_spaces == 4 && o.active != next_room && o.active != space);
	assert(seat_window(&a) == &windows[8] && windows[8].space == o.active);
	mosaic_closed(&windows[8]);
	replace_window(&windows[8]);
	wl_list_remove(&windows[8].link);
	mosaic_manage();
	assert(static_spaces == 3 && o.active == next_room);
	binding_activate_space(&a, (union Arg){.i = 1});
	assert(o.active == space);
	seat_focus_window(&b, &windows[0]);
	seat_focus_window(&a, &windows[3]);
	mosaic_manage();
	assert(seat_window(&b) == &windows[0] && seat_window(&a) == &windows[3]);
	minimize_window(&windows[3]);
	mosaic_manage();
	assert(windows[0].layout.height > windows[1].layout.height);
	assert(windows[1].layout.x == windows[2].layout.x);
	for (int i = 1; i < 8; i++)
		minimize_window(&windows[i]);
	mosaic_manage();
	assert(windows[0].layout.width == 800 && windows[0].layout.x == 340);
	mosaic = false;
	mosaic_leave();
	assert(windows[0].layout.x == 121 && windows[0].layout.y == 71);
	g_list_free(a.recent);
	g_list_free(b.recent);
	struct Space *s, *next;
	wl_list_for_each_safe(s, next, &wm.spaces, link) {
		wl_list_remove(&s->link);
		free(s);
	}
	wm.last_seat = NULL;
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	static_spaces = 9;
}

static void test_modes(void) {
	struct Output o = {.windowed = {0, 0, 1000, 660}, .real = {0,0,1000,700}};
	struct Space space = {.output = &o};
	struct Window a = {.space = &space, .floating = true, .layout = {50,90,330,300}};
	struct Window b = {.space = &space, .floating = true, .layout = {401,92,350,300}};
	struct Seat one = {.focused = &space, .focused_window = &a};
	struct Seat two = {.focused = &space, .focused_window = &b};
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.outputs, &o.link);
	wl_list_insert(&wm.seats, &one.link);
	wl_list_insert(&one.link, &two.link);
	wl_list_insert(&wm.windows, &b.link);
	wl_list_insert(&b.link, &a.link);
	o.active = &space;
	space.focused = &a;
	two.offline = true;
	seat_focus_window(&two, &a);
	assert(!seat_window(&two) && seat_window(&one) == &a);
	two.offline = false;
	assert(seat_window(&two) == &b);
	magnet_distance = 0;
	assert(!magnet(&a, true));
	magnet_distance = 12;
	toggle_pair(&a);
	assert(same_group(&a, &b) && a.layout.x == 55 && a.layout.y == 92);
	start_pointer_op(&one, &a, 0);
	start_pointer_op(&two, &b, 0);
	assert(one.op_window == &a && !two.op_window && seat_window(&two) == &b);
	a.layout.x += 40;
	move_pair(&one, &a);
	assert(b.layout.x == 441);
	one.op_edges = RIVER_WINDOW_V1_EDGES_RIGHT;
	a.layout.x = one.op_start_x;
	a.layout.width += 50;
	move_pair(&one, &a);
	assert(b.layout.x == 451 && b.layout.width == 300);
	one.op_window = NULL;
	one.op_pending = false;
	minimize_window(&a);
	assert(a.minimized && b.minimized);
	seat_focus_window(&one, &b);
	assert(!a.minimized && !b.minimized);
	pause_pair(&a);
	a.layout.x += 6;
	assert(magnet(&a, true) == &b && a.layout.x == 55);
	a.layout.x = 225;
	assert(a.pair_paused && b.pair_paused);
	pause_pair(&b);
	assert(!a.pair_paused && a.layout.x == 55 && b.layout.x == 451);
	struct Window third = {.floating=true, .space=&space, .layout={770,92,180,300}};
	wl_list_insert(&wm.windows, &third.link);
	toggle_pair(&third);
	assert(same_group(&third, &a) && same_group(&third, &b));
	start_pointer_op(&one, &a, 0);
	start_pointer_op(&two, &third, 0);
	assert(!two.op_window);
	a.layout.y += 15;
	move_pair(&one, &a);
	assert(third.layout.y == 107 && b.layout.y == 107);
	one.op_window = NULL;
	one.op_pending = false;
	minimize_window(&a);
	assert(third.minimized && b.minimized);
	seat_focus_window(&one, &b);
	assert(!third.minimized && !a.minimized);
	unpair(&third);
	wl_list_remove(&third.link);
	assert(same_group(&a, &b));
	toggle_pair(&a);
	assert(!a.group && !b.group && a.layout.width == 380);
	struct Rect saved = a.layout;
	scroll_mode = true;
	scroll_layout(&space, o.windowed);
	assert(a.layout.x < b.layout.x);
	struct Window c = {.space = &space, .floating = true, .layout = {0,0,470,260}};
	scroll_insert(&c, &a);
	wl_list_insert(&wm.windows, &c.link);
	scroll_layout(&space, o.windowed);
	assert(a.layout.x < c.layout.x && c.layout.x < b.layout.x);
	assert(a.layout.x < 0 && b.layout.x+b.layout.width <= 1000);
	animation_frame();
	step_view(&space);
	assert(space.shift_x == space.strip_offset && space.shift_x > 0);
	space.shift_start = 0;
	step_view(&space);
	assert(!space.shift_x);
	struct Gesture swipe = {.swipe = 3, .fingers = 3, .dx = 90};
	swipe_motion(&one, swipe, false, false);
	assert(o.swipe_x == 90 && o.swipe_seat == &one);
	swipe_motion(&two, (struct Gesture){.swipe = 3, .fingers = 3, .dx = -80}, false, false);
	assert(o.swipe_x == 90 && o.swipe_seat == &one);
	swipe_motion(&one, swipe, true, true);
	assert(o.settle_start == -1 && seat_window(&one) == &b);
	swipe_motion(&one, swipe, true, false);
	assert(seat_window(&one) == &c);
	scroll_layout(&space, (struct Rect){-650,0,650,680});
	assert(c.layout.x >= -650 && c.layout.x+c.layout.width <= 0);
	scroll_drop(&c, b.layout.x+10, b.layout.y+b.layout.height/2, true);
	assert(c.strip_order > b.strip_order);
	scroll_layout(&space, o.windowed);
	// A second seat's grab protects its target from a split.
	two.op_window = &b;
	toggle_tile(&c);
	assert(c.strip_order != b.strip_order);
	two.op_window = NULL;
	toggle_tile(&c);
	scroll_layout(&space, o.windowed);
	assert(b.layout.x == c.layout.x && b.layout.width == c.layout.width);
	assert(b.layout.y+b.layout.height < c.layout.y);
	binding_focus_tile(&one, (union Arg){.i = RIVER_WINDOW_V1_EDGES_TOP});
	assert(seat_window(&one) == &b);
	seat_focus_window(&two, &a);
	binding_focus_tile(&one, (union Arg){.i = RIVER_WINDOW_V1_EDGES_BOTTOM});
	assert(seat_window(&one) == &c && seat_window(&two) == &a);
	int before = b.layout.height;
	one.op_window = &b;
	one.op_edges = RIVER_WINDOW_V1_EDGES_BOTTOM | RIVER_WINDOW_V1_EDGES_RIGHT;
	struct Rect resized = b.layout;
	resized.height += 40;
	resized.width = 426;
	scroll_resize(&one, resized);
	one.op_window = NULL;
	one.op_edges = 0;
	scroll_layout(&space, o.windowed);
	assert(b.layout.height == before+40 && c.layout.height < before);
	assert(b.layout.width == 426 && c.layout.width == 426);
	int left = a.strip_order;
	struct Rect preview = scroll_drop(&a, b.layout.x+10, b.layout.y+5, false);
	assert(preview.width && a.strip_order == left);
	scroll_drop(&a, b.layout.x+10, b.layout.y+5, true);
	scroll_layout(&space, o.windowed);
	assert(a.layout.x == b.layout.x && a.layout.y < b.layout.y && b.layout.y < c.layout.y);
	toggle_tile(&a);
	scroll_layout(&space, o.windowed);
	assert(a.layout.x > b.layout.x && b.layout.x == c.layout.x);
	stack_window(&a, &b);
	scroll_layout(&space, o.windowed);
	assert(b.tab_hidden && !in_strip(&b) && same_stack(&a, &b));
	assert(a.layout.x == c.layout.x && a.layout.y < c.layout.y);
	select_tab(&b);
	scroll_layout(&space, o.windowed);
	assert(a.tab_hidden && !b.tab_hidden && b.layout.x == c.layout.x);
	detach_tab(&a, &b);
	scroll_layout(&space, o.windowed);
	assert(!a.stack_id && !b.stack_id && a.layout.x > c.layout.x);
	scroll_mode = false;
	scroll_leave();
	assert(a.layout.x == saved.x && a.layout.y == saved.y && a.layout.width == saved.width);
	assert(c.layout.width == 470 && !c.strip_saved);
	int x = a.layout.x, y = a.layout.y;
	a.previous = a.painted = a.layout;
	a.move_start = a.reveal_start = 0;
	animation_frame();
	animate_position(&a, &x, &y);
	a.layout.x += 120;
	x = a.layout.x;
	animate_position(&a, &x, &y);
	assert(x == saved.x && a.move_start);
	one.op_window = &a;
	x = a.layout.x;
	animate_position(&a, &x, &y);
	assert(x == a.layout.x && !a.move_start);
	wm.last_seat = NULL;
	g_list_free(one.recent);
	g_list_free(two.recent);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.windows);
}

static void test_tab_drag(void) {
	struct Output o = {.windowed = {0, 0, 1200, 800}, .real = {0, 0, 1200, 800}};
	struct Space space = {.output = &o};
	struct Seat a = {.focused = &space, .pointer_x = 360, .pointer_y = 150};
	struct Seat b = {.focused = &space};
	struct Window w[4] = {0};
	o.active = &space;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.outputs, &o.link);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);
	for (int i = 0; i < 4; i++) {
		w[i].space = &space;
		w[i].floating = true;
		w[i].layout = (struct Rect){64, 100, 300, 260};
		wl_list_insert(&wm.windows, &w[i].link);
		if (i && i < 3)
			stack_window(&w[i], &w[i-1]);
	}
	w[3].layout.x = 380;
	toggle_pair(&w[2]);
	seat_focus_window(&b, &w[3]);
	// A Ctrl-click with slight jitter selects the tab without detaching it.
	start_pointer_op(&a, &w[2], 0);
	a.op_pending = false;
	a.op_detach = &w[1];
	update_pointer_op(&a, 19, 0);
	finish_pointer_op(&a);
	manage_pointer_op(&a);
	assert(seat_window(&a) == &w[1] && same_stack(&w[1], &w[2]));
	// Drag a background tab, then the active tab. Only that client moves.
	for (int i = 0; i < 2; i++) {
		start_pointer_op(&a, &w[1], 0);
		a.op_pending = false;
		a.op_detach = &w[i];
		update_pointer_op(&a, 15, 12);
		manage_pointer_op(&a);
		assert(!a.dragged && !a.edit && same_stack(&w[i], &w[2]));
		assert(w[1].layout.x == 64 && w[1].layout.y == 100);
		update_pointer_op(&a, 16, 12);
		manage_pointer_op(&a);
		assert(a.dragged && a.op_window == &w[i] && !w[i].stack_id);
		assert(w[i].layout.x == 80 && w[i].layout.y == 112);
		// Moving back inside the threshold must not stall or reattach.
		update_pointer_op(&a, 1, 14);
		manage_pointer_op(&a);
		assert(w[i].layout.y == 114 && !w[i].stack_id);
		update_pointer_op(&a, 50, 80+i*50);
		finish_pointer_op(&a);
		manage_pointer_op(&a);
		assert(!w[i].stack_id && !w[i].group && !w[i].tab_hidden);
		assert(w[i].layout.x == 114 && w[i].layout.y == 180+i*50);
		assert(w[2].layout.x == 64 && w[2].layout.y == 100 && same_group(&w[2], &w[3]));
		assert(seat_window(&a) == &w[i] && seat_window(&b) == &w[3]);
		assert(!a.op_window && !a.op_detach);
	}
	assert(!w[2].stack_id && !w[2].tab_hidden);
	history_clear(&a);
	g_list_free(a.recent);
	g_list_free(b.recent);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.outputs);
}

static void test_grouped_stacks(void) {
	struct Output o = {.windowed = {0, 0, 1200, 800}};
	struct Space space = {.output = &o};
	struct Seat a = {.focused = &space}, b = {.focused = &space};
	struct Window w[6] = {0};
	o.active = &space;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.outputs, &o.link);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);
	for (int i = 0; i < 6; i++) {
		w[i].space = &space;
		w[i].floating = true;
		w[i].layout = (struct Rect){64+(i/2)*316,100,300,260};
		wl_list_insert(&wm.windows, &w[i].link);
	}
	stack_window(&w[1], &w[0]);
	stack_window(&w[3], &w[2]);
	seat_focus_window(&a, &w[1]);
	seat_focus_window(&b, &w[3]);
	toggle_pair(&w[1]);
	assert(w[0].group && same_group(&w[0], &w[2]) && !same_stack(&w[0], &w[2]));
	toggle_pair(&w[4]);
	assert(same_group(&w[0], &w[4]));
	stack_window(&w[5], &w[1]);
	seat_focus_window(&a, &w[5]);
	assert(same_group(&w[5], &w[4]));
	binding_tabs(&a, (union Arg){.i=1});
	assert(seat_window(&a) == &w[0] && seat_window(&b) == &w[3]);

	// A covered or separately minimized peer returns with the group.
	w[4].minimized = true;
	seat_focus_window(&a, &w[0]);
	assert(!w[4].minimized && w[4].reveal_start == -1);
	assert(w[2].tab_hidden && !w[3].tab_hidden && seat_window(&b) == &w[3]);
	assert(space.focused == &w[0] && w[0].raise);

	start_pointer_op(&a, &w[0], 0);
	start_pointer_op(&b, &w[3], 0);
	assert(a.op_window && !b.op_window);
	w[0].layout.y += 15;
	move_pair(&a, &w[0]);
	for (int i = 0; i < 6; i++)
		assert(w[i].layout.y == 115);
	a.op_edges = RIVER_WINDOW_V1_EDGES_RIGHT;
	w[0].layout.y = 100;
	w[0].layout.width += 30;
	move_pair(&a, &w[0]);
	for (int i = 2; i < 4; i++)
		assert(w[i].layout.x == 410 && w[i].layout.width == 270);
	assert(w[4].layout.x == 696 && w[5].layout.width == 330);
	a.op_window = NULL;
	a.op_pending = false;

	pause_pair(&w[0]);
	assert(same_group(&w[0], &w[1]) && !same_group(&w[0], &w[2]));
	w[0].layout.x += 20;
	w[4].minimized = true;
	seat_focus_window(&a, &w[1]);
	assert(w[4].minimized);
	w[4].minimized = false;
	pause_pair(&w[1]);
	assert(w[1].layout.x == 64);
	minimize_window(&w[1]);
	for (int i = 0; i < 6; i++)
		assert(w[i].minimized);
	seat_focus_window(&a, &w[5]);
	for (int i = 0; i < 6; i++)
		assert(!w[i].minimized);
	binding_tabs(&a, (union Arg){0});
	assert(!w[5].group && !w[5].stack_id && same_stack(&w[0], &w[1]));
	toggle_pair(&w[4]);
	assert(!w[4].group && same_group(&w[1], &w[3]));
	toggle_pair(&w[0]);
	assert(same_stack(&w[0], &w[1]) && same_stack(&w[2], &w[3]));
	for (int i = 0; i < 4; i++)
		assert(!w[i].group);
	g_list_free(a.recent);
	g_list_free(b.recent);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.outputs);
}

static void test_tab_layout(void) {
	struct Output o = {.windowed = {0, 0, 1200, 800}};
	struct Space space = {.output = &o, .layout = tiled_layout,
	                      .tiled_max_depth = 1, .tiled_splitratio = .5f};
	struct Seat a = {.focused = &space}, b = {.focused = &space};
	struct Window tabs[4] = {0};
	struct Window neighbor = {.space = &space, .floating = true, .layout = {520,100,400,300}};
	o.active = &space;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.outputs, &o.link);
	wl_list_insert(&wm.seats, &a.link);
	wl_list_insert(&wm.seats, &b.link);
	wl_list_insert(&wm.windows, &neighbor.link);
	seat_focus_window(&b, &neighbor);
	for (int i = 0; i < 4; i++) {
		struct Window *w = &tabs[i];
		w->space = &space;
		w->floating = true;
		w->layout = (struct Rect){100+20*i,100,400,300};
		wl_list_insert(&wm.windows, &w->link);
		seat_focus_window(&a, w);
		if (i) {
			stack_window(w, &tabs[i-1]);
			assert(w->move_start && w->move_from.x == 100+20*i);
		}
	}
	struct Window *front = &tabs[3];
	assert(magnet(front, true) == &neighbor);
	assert(front->layout.x+400+2*FRAME+8 == neighbor.layout.x);
	assert(magnet(&neighbor, true) == front);
	toggle_pair(&neighbor);
	assert(neighbor.group && same_group(&neighbor, front) && front->stack_id);
	toggle_pair(front);
	assert(!neighbor.group && !front->group && same_stack(front, &tabs[0]));
	toggle_pair(front);
	assert(neighbor.group && same_group(&neighbor, &tabs[0]));
	set_snap(front, LEFT_HALF);
	assert(!neighbor.group && !front->group && front->stack_id);
	toggle_tile(&neighbor);
	tiled_layout(&space, o.windowed);
	struct Rect slot = front->tile;
	assert(slot.x == 0 && slot.width == neighbor.tile.width && slot.height == 800);
	tabs[1].csd = true;
	for (int i = 0; i < 4; i++) {
		seat_focus_window(&a, &tabs[i]);
		tiled_layout(&space, o.windowed);
		assert(!tabs[i].floating && tabs[i].tile_slot == LEFT_HALF);
		assert(tabs[i].tile.x == slot.x && tabs[i].tile.width == slot.width);
		assert(tabs[i].layout.y == COMPACT_TITLE+FRAME && seat_window(&b) == &neighbor);
	}
	// Switching tabs during fullscreen must release the old client and
	// preserve the tile in the same group, including the other seat's focus.
	unsigned stack_id = front->stack_id;
	front->fullscreen = true;
	seat_focus_window(&a, &tabs[1]);
	assert(front->exit_fullscreen && front->tab_hidden && front->stack_id == stack_id);
	assert(!tabs[1].fullscreen && tabs[1].stack_id == stack_id && tabs[1].tile.width == slot.width);
	assert(seat_window(&b) == &neighbor);
	front->fullscreen = front->exit_fullscreen = false;
	seat_focus_window(&a, front);
	set_snap(front, MAXIMIZE);
	minimize_window(front);
	for (int i = 0; i < 4; i++) {
		assert(tabs[i].minimized);
		assert(!!tabs[i].minimize_start == (&tabs[i] == front));
	}
	seat_focus_window(&a, &tabs[1]);
	assert(tabs[1].snap == MAXIMIZE && tabs[1].return_to_tile && tabs[1].reveal_start);
	assert(!front->reveal_start && !front->minimized);
	set_snap(&tabs[1], FREE);
	tiled_layout(&space, o.windowed);
	assert(tabs[1].tile.width == slot.width && !tabs[1].floating);
	minimize_window(&tabs[1]);
	tiled_layout(&space, o.windowed);
	assert(neighbor.tile.width == 1200);
	seat_focus_window(&a, &tabs[1]);
	tiled_layout(&space, o.windowed);
	assert(neighbor.tile.width == slot.width);
	binding_tabs(&a, (union Arg){0});
	arrange_tabs();
	assert(tabs[1].floating && !tabs[1].stack_id && tabs[1].layout.width == 400);
	assert(!tabs[2].tab_hidden && !tabs[2].floating && tabs[2].tile_slot == LEFT_HALF);
	stack_window(&tabs[1], &tabs[2]);
	assert(!tabs[1].floating && tabs[1].stack_id);
	unpair(&tabs[1]);
	wl_list_remove(&tabs[1].link);
	tiled_layout(&space, o.windowed);
	assert(!tabs[0].tab_hidden && tabs[0].tile.width == slot.width);
	toggle_tile(&tabs[0]);
	assert(tabs[0].floating && tabs[0].stack_id && tabs[0].layout.width == 400);
	assert(seat_window(&b) == &neighbor);
	g_list_free(a.recent);
	g_list_free(b.recent);
	wm.last_seat = NULL;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_init(&wm.outputs);
}

static void test_tabs(void) {
	struct Output o = {.windowed = {0, 0, 1200, 800}};
	struct Space space = {.output = &o};
	struct Seat seat = {.focused = &space};
	struct Window tabs[140] = {0};
	o.active = &space;
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.seats, &seat.link);
	wl_list_insert(&wm.outputs, &o.link);
	for (int i = 0; i < G_N_ELEMENTS(tabs); i++) {
		struct Window *w = &tabs[i];
		w->space = &space;
		w->floating = true;
		w->layout = (struct Rect){100+i,100,560,340};
		wl_list_insert(&wm.windows, &w->link);
		seat_focus_window(&seat, w);
		if (!i)
			continue;
		if (i == 1) {
			seat.pointer_x = 200;
			seat.pointer_y = 84;
			assert(tab_target(w, &seat) == &tabs[0]);
		}
		stack_window(w, &tabs[i-1]);
		assert(tabs[i-1].tab_hidden && w->stack_id && !w->tab_hidden && w->layout.x == 100);
	}
	for (int i = 0; i < G_N_ELEMENTS(tabs); i++) {
		binding_tabs(&seat, (union Arg){.i=1});
		assert(seat_window(&seat) == &tabs[i] && !tabs[i].tab_hidden);
	}
	binding_tabs(&seat, (union Arg){.i=-1});
	assert(seat_window(&seat) == &tabs[138]);
	start_pointer_op(&seat, &tabs[138], RIVER_WINDOW_V1_EDGES_RIGHT);
	tabs[138].layout.width += 50;
	move_pair(&seat, &tabs[138]);
	assert(tabs[0].layout.width == 610 && tabs[139].layout.width == 610);
	seat.op_window = NULL;
	seat.op_pending = false;
	binding_tabs(&seat, (union Arg){0});
	assert(!tabs[138].stack_id && !tabs[138].group && tabs[139].stack_id);
	int visible = 0;
	for (int i = 0; i < G_N_ELEMENTS(tabs); i++) {
		if (!tabs[i].tab_hidden)
			visible++;
	}
	assert(visible == 2);
	for (int i = 1; i < G_N_ELEMENTS(tabs); i++)
		unpair(&tabs[i]);
	assert(!tabs[0].stack_id && !tabs[0].tab_hidden && !tabs[0].group);
	wm.last_seat = NULL;
	g_list_free(seat.recent);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
}

static void test_launch_cursor(void) {
	struct Output left = {.real = {-1200,0,1200,800}}, right = {.real = {0,0,1200,800}};
	struct Space a = {.output = &left}, b = {.output = &right};
	struct Seat one = {.focused = &a, .pointer_x = -950, .pointer_y = 350};
	struct Seat two = {.focused = &b, .pointer_x = 820, .pointer_y = 400};
	one.pointer = two.pointer = (struct wl_pointer *)&one;
	left.active = &a;
	right.active = &b;
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.outputs, &left.link);
	wl_list_insert(&left.link, &right.link);
	wl_list_insert(&wm.seats, &one.link);
	wl_list_insert(&one.link, &two.link);
	struct Window w = {.layout = {0,0,380,300}}, p = {.layout = {0,0,380,300}};
	launch_origin(&one);
	one.pointer_x = -150;
	wm.last_seat = &two;
	place_window(&w);
	place_floating(&w, left.real);
	assert(w.space == &a && w.layout.x+190 == -950 && seat_window(&one) == &w);
	launch_origin(&two);
	place_window(&p);
	place_floating(&p, right.real);
	assert(p.space == &b && p.layout.x+190 == 820 && seat_window(&two) == &p);
	struct Window obstacle = {.space = &b, .layout = {450,32,280,764}};
	wl_list_insert(&wm.windows, &obstacle.link);
	place_floating(&p, right.real);
	assert(p.layout.x > 730 && !overlaps(p.layout, obstacle.layout));
	p.origin_x = 480;
	place_floating(&p, right.real);
	assert(p.layout.x+380 < 450 && !overlaps(p.layout, obstacle.layout));
	wm.last_seat = NULL;
	g_list_free(one.recent);
	g_list_free(two.recent);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.seats);
}

int main(void) {
	test_tabs();
	test_tab_drag();
	test_grouped_stacks();
	test_tab_layout();
	test_launch_cursor();
	test_modes();
	test_floating_placement();
	test_mosaic();
	test_previews();
	test_animation();
	test_keyconfig();
	test_panels();
	test_frame_clip();
	test_tab_hint();
	test_tab_base();
	test_decoration_cursors();
	test_gestures();
	test_navigation();
	test_dialog_placement();
	test_canvas_neighbors();
	test_canvas_placement();
	test_canvas_growth(1);
	test_canvas_growth(5);
	test_canvas_growth(10);
	test_map_zoom();
	test_launcher();
	test_workspace_cycle();
	test_workspace_count();
	test_dynamic_tiles();
	test_corner_tiles();
	test_mixed_focus();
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

	first.min_width = first.max_width = first.layout.width;
	first.min_height = first.max_height = first.layout.height;
	start_pointer_op(&b, &first, RIVER_WINDOW_V1_EDGES_RIGHT);
	assert(!b.op_pending && !b.op_window && seat_window(&b) == &second);
	set_snap(&first, MAXIMIZE);
	toggle_tile(&first);
	assert(first.snap == FREE && first.floating);
	// A fixed-size window can still move while another seat resizes.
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
