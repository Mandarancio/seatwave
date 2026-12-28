// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <glib/gstdio.h>
#include "palette.h"

static struct Output left = {.connector = "DP-1", .windowed = {0, 0, 1000, 700}};
static struct Output right = {.connector = "DP-2", .windowed = {1000, 0, 900, 700}};
static struct Space a = {.output = &left}, b = {.output = &right};
static struct Window x = {
    .space = &a, .app_id = "app", .title = "Design", .floating = true, .layout = {100, 100, 300, 300}};
static struct Window y = {
    .space = &b, .app_id = "app", .title = "Tools", .floating = true, .layout = {1200, 100, 300, 300}};
static struct Seat one = {.focused = &a, .focused_window = &x, .name = "one"};
static struct Seat two = {.focused = &b, .focused_window = &y, .name = "two"};

static void test_search(void) {
	double value;
	assert(calculate("= 2*(12-3)/4", &value) && value == 4.5);
	assert(calculate("2 + -5*2", &value) && value == -8);
	assert(!calculate("1/0", &value));
	assert(!calculate("3; exit", &value));
	assert(!calculate("2*(3+1", &value));
	assert(fuzzy_rank("Résumé", "réS") == 10);
	assert(fuzzy_rank("Power and battery", "pwer") > fuzzy_rank("Power", "power"));
	assert(fuzzy_rank("abcdef", "fed") < 0);
	assert(activity_save("Studio"));
	checkpoint_outputs();
	struct Palette *first = palette_new(), *second = palette_new();
	assert(first->activities->len == 2);
	g_autoptr(GPtrArray) apps = g_ptr_array_new();
	g_strlcpy(one.view.query, "Studio", 128);
	g_strlcpy(two.view.query, "pwer", 128);
	palette_update(first, &one, apps);
	palette_update(second, &two, apps);
	struct Result *result = first->rows->pdata[0];
	assert(result->kind == RESULT_LOAD && result->detail);
	assert(!strcmp(result->name, "Restore activity Studio"));
	result = second->rows->pdata[0];
	assert(result->kind == RESULT_SETTING && !strcmp(result->value, "--power"));
	assert(!strcmp(one.view.query, "Studio"));
	palette_free(first);
	palette_free(second);
}

static void test_undo(void) {
	history_begin(&one);
	x.layout.x += 60;
	y.layout.width += 20;
	history_end(&one);
	binding_undo(&one, (union Arg){0});
	assert(x.layout.x == 100 && y.layout.width == 300);
	history_begin(&one);
	x.layout.x += 60;
	history_end(&one);
	history_begin(&two);
	x.layout.x += 80;
	history_end(&two);
	binding_undo(&one, (union Arg){0});
	assert(x.layout.x == 240);
	binding_undo(&two, (union Arg){0});
	assert(x.layout.x == 160);
	history_begin(&one);
	assert(overview_move(&one, &x, 2));
	history_end(&one);
	assert(x.space == &b);
	binding_undo(&one, (union Arg){0});
	assert(x.space == &a && x.layout.x == 160 && seat_window(&two) == &y);
	seat_focus_window(&one, &x);
	history_begin(&one);
	set_snap(&x, MAXIMIZE);
	history_end(&one);
	binding_undo(&one, (union Arg){0});
	assert(x.floating && x.snap == FREE);
	history_begin(&two);
	y.layout.y += 15;
	history_end(&two);
	wl_list_remove(&y.link);
	binding_undo(&two, (union Arg){0});
	assert(y.layout.y == 115);
	wl_list_insert(&x.link, &y.link);
}

static void test_cameras(void) {
	canvas_grid = 10;
	assert(camera_link(&one, NULL));
	assert(camera_link(&two, NULL));
	assert(!camera_allowed(&one, &right));
	assert(!camera_link(&two, &left));
	assert(!handoff(&one, &two));
	canvas_pan(&a, 30, 0);
	assert(x.layout.x == 130 && y.layout.x == 1200);
	one.receive_windows = true;
	assert(camera_link(&two, &left));
	canvas_pan(&a, 30, 0);
	assert(x.layout.x == 100 && y.layout.x == 1170);
	assert(!camera_link(&one, &right));
	two.receive_windows = true;
	wm.locked = true;
	assert(!handoff(&one, &two));
	assert(!activity_save("Locked"));
	wm.locked = false;
	assert(handoff(&one, &two));
	assert(x.space == &b && seat_window(&two) == &x && !seat_window(&one));
	binding_undo(&one, (union Arg){0});
	assert(x.space == &a && x.layout.x == 100);
	camera_release(&one);
	assert(!right.follow && !left.pilot && !one.receive_windows);
	camera_release(&two);
	canvas_grid = 0;
}

int main(void) {
	g_autofree char *dir = g_dir_make_tmp("mpx-workflow-XXXXXX", NULL);
	assert(dir && g_setenv("XDG_STATE_HOME", dir, true) && g_setenv("HOME", dir, true));
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.spaces);
	wl_list_init(&wm.windows);
	wl_list_init(&wm.seats);
	wl_list_insert(&wm.outputs, &left.link);
	wl_list_insert(&left.link, &right.link);
	wl_list_insert(&wm.spaces, &a.link);
	wl_list_insert(&a.link, &b.link);
	wl_list_insert(&wm.windows, &x.link);
	wl_list_insert(&x.link, &y.link);
	wl_list_insert(&wm.seats, &one.link);
	wl_list_insert(&one.link, &two.link);
	left.active = &a;
	right.active = &b;
	a.focused = &x;
	b.focused = &y;
	static_spaces = 2;
	test_search();
	test_undo();
	test_cameras();
	history_clear(&one);
	history_clear(&two);
	g_list_free(one.recent);
	g_list_free(two.recent);
	g_autofree char *base = g_build_filename(dir, "mpx-river", NULL);
	g_autofree char *folder = g_build_filename(base, "activities", NULL);
	g_autofree char *studio = g_build_filename(folder, "Studio.json", NULL);
	g_autofree char *checkpoint = g_build_filename(folder, "Before%20disconnect.json", NULL);
	assert(!g_remove(studio) && !g_remove(checkpoint));
	assert(!g_rmdir(folder) && !g_rmdir(base) && !g_rmdir(dir));
}
