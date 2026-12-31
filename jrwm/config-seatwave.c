// config.c -- Static configuration for JrWM

// JrWM is free software: you can redistribute it and/or modify it under the
// terms of the GNU General Public License as published by the Free Software
// Foundation, either version 3 of the License, or (at your option) any later
// version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
// FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with
// this program. If not, see <https://www.gnu.org/licenses/>.
//
// Copyright 2026 Isaac Freund, 2026 Jack Conger.  All rights reserved.

#include <xkbcommon/xkbcommon.h>

#include "jrwm.h"

// Space management

// Workspace count until the desktop publishes its preferences.
int static_spaces = 9;

// The default layout for a newly-created Space
void (*default_layout)(struct Space *, struct Rect) = tiled_layout;

// New windows are floating (stacking) by default. Set to false to tile
// windows like a classic tiling WM. Per-window toggle: binding_toggle_floating.
bool default_floating = true;


// "Aesthetics", insofar as they exist: Colors and borders

#define	COLOR(hex)	{ ((hex >> 24) & 0xFF) * (UINT32_MAX / 255), \
			  ((hex >> 16) & 0xFF) * (UINT32_MAX / 255), \
			  ((hex >>  8) & 0xFF) * (UINT32_MAX / 255), \
			  ( hex        & 0xFF) * (UINT32_MAX / 255) }

uint32_t focused_color[4] = COLOR(0x77aa99ff);
uint32_t seat_colors[][4] = {
	COLOR(0xe5484dff), COLOR(0x46a758ff), COLOR(0x3ca4ffff), COLOR(0xf5a325ff),
	COLOR(0xc084fcff), COLOR(0x20c7c7ff),
};
const int seat_color_count = 6;


int monocle_borderpx = 0;
int tiled_borderpx   = 2;


// Tiled layout config

int tiled_margin         =  4;	// Space between windows
int tiled_output_padding =  0;	// Space around windows
int tiled_main_size      =  1;	// Default amount of windows on "main" stack
float tiled_splitratio   =  0.50;


// Pointer behavior

bool focus_follows_pointer = false;
bool pointer_follows_focus = true;


// Keybinds and spawns

static char *spawn_foot[] = {"ghostty", NULL};
static char *spawn_rofi[] = {"fuzzel", NULL};

static void desktop_action(struct Seat *seat, union Arg arg) {
	struct Output *o = seat->focused ? active_on_output(seat->focused) : NULL;
	if (o)
		set_desktop_visible(o, arg.i);
}

static char *volume_up[] = {"pactl", "set-sink-volume", "@DEFAULT_SINK@", "+5%", NULL};
static char *volume_down[] = {"pactl", "set-sink-volume", "@DEFAULT_SINK@", "-5%", NULL};
static char *mute_sound[] = {"pactl", "set-sink-mute", "@DEFAULT_SINK@", "toggle", NULL};
static char *mute_mic[] = {"pactl", "set-source-mute", "@DEFAULT_SOURCE@", "toggle", NULL};

// Keep media controls out of the application launch placement history.
static void audio(struct Seat *seat, union Arg arg) {
	binding_spawn(seat, arg);
}

static void brightness(struct Seat *seat, union Arg arg) {
	char *command[] = {"brightnessctl", "-q", "-c", "backlight", "-n", "set",
	                   arg.i > 0 ? "+5%" : "5%-", NULL};
	binding_spawn(seat, (union Arg){.v = command});
}

static void screenshot(struct Seat *seat, union Arg arg) {
	char *command[] = {"seatwave-screenshot", arg.i ? "region" : "full", seat->name, NULL};
	binding_spawn(seat, (union Arg){.v = command});
}

#define alt	RIVER_SEAT_V1_MODIFIERS_MOD1
#define ctrl	RIVER_SEAT_V1_MODIFIERS_CTRL
#define super	RIVER_SEAT_V1_MODIFIERS_MOD4
#define shift	RIVER_SEAT_V1_MODIFIERS_SHIFT
#define none	RIVER_SEAT_V1_MODIFIERS_NONE

// The key codes of the form XKB_KEY_* are declared in xkbcommon.h
// The binding functions are declared in jrwm.h and defined in bindings.c
struct Binddef binds[] = {
	{super, XKB_KEY_p, binding_view, {.i = VIEW_PALETTE}, "palette"},
	{super|ctrl, XKB_KEY_z, binding_undo, {0}, "undo-layout"},
	{super, XKB_KEY_w, binding_view, {.i = VIEW_OVERVIEW}, "overview"},
	{super, XKB_KEY_z, binding_view, {.i = VIEW_CANVAS}, "canvas"},
	{super, XKB_KEY_equal, binding_canvas_zoom, {.i = 1}, "canvas-zoom-in"},
	{super, XKB_KEY_plus, binding_canvas_zoom, {.i = 1}, "canvas-zoom-in"},
	{super, XKB_KEY_minus, binding_canvas_zoom, {.i = -1}, "canvas-zoom-out"},
	{super, XKB_KEY_0, binding_canvas_zoom, {.i = 0}, "canvas-zoom-reset"},
	{super|ctrl, XKB_KEY_Left, binding_pan, {.i = RIVER_WINDOW_V1_EDGES_LEFT}, "pan-left"},
	{super|ctrl, XKB_KEY_Right, binding_pan, {.i = RIVER_WINDOW_V1_EDGES_RIGHT}, "pan-right"},
	{super|ctrl, XKB_KEY_Up, binding_pan, {.i = RIVER_WINDOW_V1_EDGES_TOP}, "pan-up"},
	{super|ctrl, XKB_KEY_Down, binding_pan, {.i = RIVER_WINDOW_V1_EDGES_BOTTOM}, "pan-down"},
	{super,       XKB_KEY_a, binding_launcher, {0}, "launcher"},
	{alt,         XKB_KEY_Tab, binding_switch, {.i = 1}, "switch-next"},
	{alt|shift,   XKB_KEY_Tab, binding_switch, {.i = -1}, "switch-previous"},
	{super|ctrl,  XKB_KEY_d, desktop_action, {.i = 1}, "show-desktop"},
	{super|shift, XKB_KEY_d, desktop_action, {.i = 0}, "hide-desktop"},
	{super,       XKB_KEY_q, binding_close,                  {0}, "close"},
	{super|shift, XKB_KEY_q, binding_close,                  {0}, "close"},
	{super|shift, XKB_KEY_e, binding_exit,                   {0}, "logout"},
	{super,       XKB_KEY_m, binding_snap,             {.i = MAXIMIZE}, "maximize"},
	{super,       XKB_KEY_Up,    binding_focus_tile, {.i = RIVER_WINDOW_V1_EDGES_TOP}, "focus-up"},
	{super,       XKB_KEY_Down,  binding_focus_tile, {.i = RIVER_WINDOW_V1_EDGES_BOTTOM}, "focus-down"},
	{super,       XKB_KEY_Left,  binding_focus_tile, {.i = RIVER_WINDOW_V1_EDGES_LEFT}, "focus-left"},
	{super,       XKB_KEY_Right, binding_focus_tile, {.i = RIVER_WINDOW_V1_EDGES_RIGHT}, "focus-right"},
	{super|shift, XKB_KEY_Up,    binding_snap, {.i = MAXIMIZE}, "maximize"},
	{super|shift, XKB_KEY_Down,  binding_snap, {.i = BOTTOM_HALF}, "tile-bottom"},
	{super|shift, XKB_KEY_Left,  binding_snap, {.i = LEFT_HALF}, "tile-left"},
	{super|shift, XKB_KEY_Right, binding_snap, {.i = RIGHT_HALF}, "tile-right"},
	{super,       XKB_KEY_f, binding_toggle_fullscreen,      {0}, "fullscreen"},
	{super|shift, XKB_KEY_f, binding_toggle_fullscreen,      {0}, "fullscreen"},
	{super|ctrl,  XKB_KEY_m, binding_toggle_monocle,         {0}, "monocle"},
	{super|shift, XKB_KEY_m, binding_toggle_fake_fullscreen, {0}, "toggle-fake-fullscreen"},
	{super|ctrl,  XKB_KEY_g, binding_tabs, {0}, "toggle-tab"},
	{super,       XKB_KEY_Tab, binding_tabs, {.i = 1}, "tab-next"},
	{super|shift, XKB_KEY_Tab, binding_tabs, {.i = -1}, "tab-previous"},
	{super|shift, XKB_KEY_g, binding_pair,                  {.i = 1}, "pause-group"},
	{super,       XKB_KEY_g, binding_pair,                  {0}, "toggle-group"},
	{super,       XKB_KEY_t, binding_toggle_floating,       {0}, "toggle-tile"},
	{super,       XKB_KEY_space, binding_toggle_floating,   {0}, "toggle-tile"},

	// Bindings for window movement
	{super,       XKB_KEY_j, binding_focus_next, {0}, "focus-next"},
	{super|shift, XKB_KEY_j, binding_move_next,  {0}, "move-next"},
	{super,       XKB_KEY_k, binding_focus_prev, {0}, "focus-previous"},
	{super|shift, XKB_KEY_k, binding_move_prev,  {0}, "move-previous"},

	// Bindings for modifying the tiling layout behavior
	{super|alt,   XKB_KEY_h, binding_change_split_ratio, {.f = -0.1}, "shrink-main"},
	{super|alt,   XKB_KEY_l, binding_change_split_ratio, {.f =  0.1}, "grow-main"},
	{super|alt,   XKB_KEY_i, binding_change_main_depth,  {.i = +1}, "more-main"},
	{super|alt,   XKB_KEY_d, binding_change_main_depth,  {.i = -1}, "fewer-main"},

	// Bindings for relative motion between spaces
	{super,       XKB_KEY_h, binding_activate_prev_busy_space, {0}, "previous-used-workspace"},
	{super,       XKB_KEY_l, binding_activate_next_busy_space, {0}, "next-used-workspace"},
	{super|ctrl,   XKB_KEY_h, binding_activate_prev_space,      {0}, "previous-workspace"},
	{super|ctrl,   XKB_KEY_l, binding_activate_next_space,      {0}, "next-workspace"},
	{super,       XKB_KEY_o, binding_activate_next_idle_space, {0}, "next-empty-workspace"},
	{super|ctrl,  XKB_KEY_o, binding_activate_prev_idle_space, {0}, "previous-empty-workspace"},

	// Bindings to refer to spaces by number; best used with static_spaces = 9
	{super,       XKB_KEY_1, binding_activate_space, {.i = 1}, "workspace 1"},
	{super|shift, XKB_KEY_1, binding_move_to_space,  {.i = 1}, "move-to-workspace 1"},
	{super,       XKB_KEY_2, binding_activate_space, {.i = 2}, "workspace 2"},
	{super|shift, XKB_KEY_2, binding_move_to_space,  {.i = 2}, "move-to-workspace 2"},
	{super,       XKB_KEY_3, binding_activate_space, {.i = 3}, "workspace 3"},
	{super|shift, XKB_KEY_3, binding_move_to_space,  {.i = 3}, "move-to-workspace 3"},
	{super,       XKB_KEY_4, binding_activate_space, {.i = 4}, "workspace 4"},
	{super|shift, XKB_KEY_4, binding_move_to_space,  {.i = 4}, "move-to-workspace 4"},
	{super,       XKB_KEY_5, binding_activate_space, {.i = 5}, "workspace 5"},
	{super|shift, XKB_KEY_5, binding_move_to_space,  {.i = 5}, "move-to-workspace 5"},
	{super,       XKB_KEY_6, binding_activate_space, {.i = 6}, "workspace 6"},
	{super|shift, XKB_KEY_6, binding_move_to_space,  {.i = 6}, "move-to-workspace 6"},
	{super,       XKB_KEY_7, binding_activate_space, {.i = 7}, "workspace 7"},
	{super|shift, XKB_KEY_7, binding_move_to_space,  {.i = 7}, "move-to-workspace 7"},
	{super,       XKB_KEY_8, binding_activate_space, {.i = 8}, "workspace 8"},
	{super|shift, XKB_KEY_8, binding_move_to_space,  {.i = 8}, "move-to-workspace 8"},
	{super,       XKB_KEY_9, binding_activate_space, {.i = 9}, "workspace 9"},
	{super|shift, XKB_KEY_9, binding_move_to_space,  {.i = 9}, "move-to-workspace 9"},

#define spawn_binding(mod, key, argv)	{mod, key, binding_spawn, {.v = argv}}

	{none, XKB_KEY_XF86AudioRaiseVolume, audio, {.v = volume_up}, "volume-up"},
	{none, XKB_KEY_XF86AudioLowerVolume, audio, {.v = volume_down}, "volume-down"},
	{none, XKB_KEY_XF86AudioMute, audio, {.v = mute_sound}, "toggle-mute"},
	{none, XKB_KEY_XF86AudioMicMute, audio, {.v = mute_mic}, "toggle-mic-mute"},
	{none, XKB_KEY_XF86MonBrightnessUp, brightness, {.i = 1}, "brightness-up"},
	{none, XKB_KEY_XF86MonBrightnessDown, brightness, {.i = -1}, "brightness-down"},
	{none,        XKB_KEY_Print, screenshot, {0}, "screenshot"},
	{shift,       XKB_KEY_Print, screenshot, {.i = 1}, "screenshot-region"},
	{super|shift, XKB_KEY_s,     screenshot, {.i = 1}, "screenshot-region"},
	spawn_binding(super, XKB_KEY_Return, spawn_foot),
	spawn_binding(super, XKB_KEY_d,      spawn_rofi),

#undef spawn_binding

	{0, 0, NULL, {0}}
};

#undef alt
#undef ctrl
#undef super
#undef shift
#undef none
