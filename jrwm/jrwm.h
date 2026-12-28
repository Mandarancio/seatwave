// jrwm.h -- Header file for JrWM.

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

#ifndef JRWM_H
#define JRWM_H

#include <stdbool.h>
#include <linux/input-event-codes.h>

#include <river-layer-shell-v1.h>
#include <river-window-management-v1.h>
#include <river-xkb-bindings-v1.h>


// Utility macros

#ifndef MAX
#define MAX(A, B) ((A) > (B) ? (A) : (B))
#define MIN(A, B) ((A) < (B) ? (A) : (B))
#endif


// Types

struct Rect {
	int32_t x, y, width, height;
};

enum Snap { FREE, LEFT_HALF, RIGHT_HALF, MAXIMIZE, BOTTOM_HALF,
            TOP_LEFT, TOP_RIGHT, BOTTOM_LEFT, BOTTOM_RIGHT };
enum { FRAME = 4, TITLE = 28, PANEL = 44 };
struct Surface;
enum Snap snap_at(struct Rect, int x, int y);
struct Rect snap_bounds(struct Rect, enum Snap);
struct Rect snap_rect(struct Rect, enum Snap, bool csd);
struct Rect resize_rect(struct Rect, uint32_t edges, int dx, int dy);

// A Space represents a collection of Windows on an Output with a layout.
// Space is the "clearing-house" type for the WM; there MUST be at least one
// Space for everything else to point at, and there SHOULD be at least one Space
// per Output.
struct Space {
	struct wl_list link;    // WindowManager.spaces
	struct Output *output;  // May be null
	struct Window *focused; // May be null

	float tiled_splitratio, bottom_split;
	int tiled_max_depth;

	void (*layout)(struct Space *space, struct Rect bounds);
	void *layout_state;     // May be null, even if layout is not
};

struct Panel {
	struct Surface *surface;
	struct json_object *config;
	int y, height, draw_height, page;
	bool top, compact;
};

// An Output is like an actual physical display.
struct Output {
	struct wl_list link;    // WindowManager.outputs
	struct river_output_v1 *obj;
	struct river_layer_shell_output_v1 *ls;

	struct Rect real, available, windowed;
	struct wl_output *display;
	char *connector;
	struct Panel *panels;
	int panel_count, menu_panel, menu_x;
	double canvas_scale, anchor_x, anchor_y, residual_x, residual_y;
	int64_t canvas_x, canvas_y, zoom_time;
	struct Rect viewport;
	int base_width;
	bool zoom_reflow;
	int64_t warp_after;
	double ui_scale;
	int64_t cover_until, cover_stamp;
	struct Surface *cover;
	struct Seat *zoom_seat;
	int64_t pan_id;
	int pan_x, pan_y;
	struct Surface *menu, *unzoom, *tip;
	int app_page;
	int category, selection, columns, page_size;
	char query[128];
	struct Seat *menu_seat;
	bool menu_open, confirm_exit;
	struct Window *menu_window;

	int64_t workspace_start;
	int workspace_direction, workspace_offset;
	struct Space *active;   // Non-null
};

// A Window is a rectangle under management.
struct Window {
	struct wl_list link;    // WindowManager.windows
	struct river_window_v1 *obj;
	struct river_node_v1 *node;

	char *title, *app_id;
	struct Surface *frame[4];
	bool csd; // Client owns the header and its controls.
	struct Rect restore;
	struct Rect tile; // Outer rectangle, independent of client size increments
	double tile_weight;
	enum Snap tile_slot; // Placement survives reflow and temporary maximization
	int tile_group;
	enum Snap snap;
	bool minimized, desktop_hidden, raise;
	bool maximized;  // The window has been inform_maximized
	bool fullscreen; // The window is fullscreen
	bool fake_fullscreen; // The window acts as if fullscreen
	bool return_to_tile; // Maximized from the tiled layout
	bool floating; // The window is floating
	bool float_requested;     // New floating window awaiting its dimensions

	// Deferred tasks for the manage sequence
	bool set_capabilities;  // window_v1.set_capabilities
	bool close;             // window_v1.close
	bool enter_fullscreen;  // window_v1.inform_fullscreen
	bool exit_fullscreen;   // window_v1.inform_not_fullscreen
	bool enter_fake_fullscreen;

	int64_t reveal_start;
	bool transition_clipped;

	// Information for the render sequence
	struct Rect layout;

	struct Space *space;    // Non-null
	struct Window *canvas_anchor;
	int zoom_dx, zoom_dy;
	struct Space *home;
	struct Rect home_layout, home_restore;
	enum Snap home_snap;
	bool home_floating, home_return;
};

enum ViewMode { VIEW_NONE, VIEW_OVERVIEW, VIEW_CANVAS };

struct Navigation {
	enum ViewMode mode;
	struct Surface *surface;
	struct Window *drag;
	bool pressed, moved;
	int start_x, start_y, origin_x, origin_y;
	int selection, columns, page_size;
	double scale, x, y; // Map centre in layout coordinates
	char query[128];
};

// A Seat is a collection of input devices.
struct Seat {
	struct wl_list link;    // WindowManager.seats
	struct river_seat_v1 *obj;
	struct river_layer_shell_seat_v1 *ls;
	struct wl_list xkb_bindings;  // XkbBinding

	bool keyboard;
	struct wl_seat *input;
	char *name;  // Wayland seat name for clipboard selection
	struct wl_pointer *pointer;
	struct wl_cursor_theme *cursor_theme;
	struct wl_surface *cursor_surface;
	struct wl_cursor *cursor;
	uint32_t enter_serial;
	struct wl_keyboard *keys;
	struct xkb_state *key_state;
	struct Surface *hover, *preview, *scroll_surface;
	bool canvas_meta;
	double pending_zoom;
	int64_t zoom_reset;
	int x, y;
	uint32_t last_click;
	struct Window *last_title;
	struct _GList *recent;
	struct Surface *switcher;
	struct Navigation view;
	struct Window *switch_target;
	struct Window *desktop_focus; // Focus before Show desktop
	bool op_release, dragged;
	int64_t edge_next;
	bool reveal_focus;
	bool warp;              // Warp pointer to focused window
	bool moved;             // The pointer has moved since last manage
	struct Window *entered; // This window has been entered

	bool ls_focused;        // Layer shell surface has focus
	struct Space *focused;  // Non-null
	int index;             // Stable seat name suffix, or -1 for default
	bool cursor_set;        // Cursor theme has been sent to the compositor
	struct Window *focused_window; // Per-seat keyboard focus; may be null

	// Interactive pointer operation state (river_seat_v1 op API)
	struct Window *op_window;  // Window being moved/resized; may be null
	int32_t op_dx, op_dy;      // Cumulative pointer delta since op start
	int32_t op_start_x, op_start_y;      // Window layout origin at op start
	int32_t op_start_w, op_start_h;      // Window size at op start
	struct Rect op_tile;
	uint32_t op_edges;         // RIVER_WINDOW_V1_EDGES_* for resize, else 0
	bool op_pending;           // op_start_pointer request deferred to manage
	bool op_started;           // op_start_pointer has been sent

	// Mod+drag pointer bindings (river_pointer_binding_v1). A binding press
	// starts an interactive move/resize on the window under the pointer.
	struct river_pointer_binding_v1 *move_binding;   // super + BTN_LEFT
	struct river_pointer_binding_v1 *resize_binding; // super + BTN_RIGHT
	bool pb_enable_pending;       // enable deferred to the manage sequence

	int32_t pointer_x, pointer_y; // Last pointer position (global coords)
};


// Args and Binddefs are used to configure XkbBindings
union Arg {
	char **v;
	int32_t i;
	float f;
};

struct Binddef {
	int32_t mod, key;
	void (*dispatch)(struct Seat *, union Arg);
	union Arg arg;
	const char *action;
};

struct WindowManager {
	bool locked;
	struct Seat *last_seat;
	struct wl_list outputs; // Output
	struct wl_list windows; // Window
	struct wl_list seats;   // Seat
	struct wl_list spaces;  // Space
};


// jrwm.c

extern struct WindowManager wm;

extern struct river_window_manager_v1 *window_manager_v1;
extern struct river_xkb_bindings_v1 *xkb_bindings_v1;
extern struct river_layer_shell_v1 *layer_shell_v1;

extern bool idle_space(struct Space *);
extern bool busy_space(struct Space *);
extern bool any_space(struct Space *);
extern struct Output *active_on_output(struct Space *);
extern struct Space *create_space(void);
void reconcile_workspaces(void);


// desktop.c
int frame_edges(int edge, bool csd, int width, int height, int x, int y);
const char *frame_cursor(int edges, bool button);
void desktop_global(struct wl_registry *, uint32_t, const char *, uint32_t);
bool desktop_ready(void);
bool desktop_focus_menu(struct Seat *);
void record_focus(struct Seat *, struct Window *);
extern int canvas_grid;
bool canvas_window(struct Window *);
int canvas_snap(int);
bool canvas_edge_pan(struct Seat *, int64_t now);
void canvas_pan(struct Space *, int, int);
void canvas_reveal(struct Window *);
void canvas_place(struct Window *, struct Window *);
void canvas_sync(int previous_grid);
void canvas_focus(struct Seat *, int edge);
void canvas_reflow(struct Output *);
void canvas_viewport(struct Output *);
void canvas_publish(void);
char *canvas_frame_path(struct Output *);
void canvas_reset_zoom(struct Seat *);
double canvas_scroll_factor(double);
bool canvas_zoom_live(struct Seat *, double factor);
void canvas_zoom(struct Navigation *, double, int, int);
void canvas_fit(struct Seat *);
void canvas_arrange(struct Seat *);
bool canvas_offscreen(struct Window *);
void binding_pan(struct Seat *, union Arg);
void binding_view(struct Seat *, union Arg);
void focus_from_overview(struct Seat *, struct Window *);
void binding_launcher(struct Seat *, union Arg);
void binding_switch(struct Seat *, union Arg);
void finish_switch(struct Seat *, bool);
int panel_watch(void);
void panel_read(void);
struct json_object *panel_status(void);
bool panel_flag(struct json_object *obj, const char *name, bool fallback);
void desktop_resize_panels(struct Output *, int);
void panel_layout(struct Output *);
void panel_output(struct Output *, struct wl_registry *, uint32_t);
void desktop_seat(struct Seat *, uint32_t);
void desktop_remove_seat(struct Seat *);
void desktop_remove_output(struct Output *);
void desktop_remove_window(struct Window *);
void desktop_render(void);
void render_frame(struct Window *);
void toggle_tile(struct Window *);
void set_snap(struct Window *, enum Snap);
void minimize_window(struct Window *);
void manage_pointer_op(struct Seat *);
struct Output *pointer_output(struct Seat *);


// layout.c

// Layout functions
extern void tiled_layout(struct Space *, struct Rect);
extern void monocle_layout(struct Space *, struct Rect);

// Called on creation of objects to manage internal pointers
extern void place_output(struct Output *);
extern void place_window(struct Window *);
extern void float_window(struct Window *);
extern void place_seat(struct Seat *);

// Called on deletion of objects
extern void replace_output(struct Output *);
extern void replace_window(struct Window *);

// Called during the manage sequence
extern void manage_window_deferred(struct Window *);
extern void manage_space(struct Space *);
extern void manage_seat_focus(struct Seat *);
struct Window *seat_window(struct Seat *seat);
void seat_focus_window(struct Seat *seat, struct Window *window);

// Interactive pointer operations (move/resize via the river_seat_v1 op API)
extern void start_pointer_op(struct Seat *seat, struct Window *window, uint32_t edges);
extern void update_pointer_op(struct Seat *seat, int32_t dx, int32_t dy);
extern void finish_pointer_op(struct Seat *seat);

// Called during the render sequence
extern void render_space(struct Space *);



// animation.c. Negative timestamps start a transition on its first visible frame.
void animation_configure(bool enabled, int speed);
int64_t animation_frame(void);
void schedule_frame(void);
double animation_remaining(int64_t elapsed_us);
double animation_step(int64_t *start);
int animation_timeout(void);
void animation_tick(void);

// gestures.c
enum GestureAction { GESTURE_NONE, GESTURE_NEXT, GESTURE_PREV, GESTURE_SHOW, GESTURE_RESTORE,
                     GESTURE_OVERVIEW, GESTURE_CANVAS };
struct Gesture {
	int fingers, swipe, pinch;
	bool is_pinch;
	enum GestureAction left, right, up, down, inward, outward;
	double dx, dy, scale;
};
double pinch_zoom(struct Gesture *, double scale);
enum GestureAction gesture_action(struct Gesture);
bool apply_gesture(struct Seat *, enum GestureAction);
void set_desktop_visible(struct Output *, bool);
int init_gestures(void);
void dispatch_gestures(void);

// keyconfig.c
void print_defaults(void);
bool read_keyconfig(const char *path, bool apply);
int watch_keyconfig(void);
void reload_keyconfig(int fd);
extern struct Binddef *active_binds;

// bindings.c

// Binding functions which may be called from Binddefs
extern void binding_spawn(struct Seat *, union Arg);
extern void binding_exit(struct Seat *, union Arg);
extern void binding_close(struct Seat *, union Arg);

extern void binding_toggle_fake_fullscreen(struct Seat *, union Arg);
extern void binding_toggle_fullscreen(struct Seat *, union Arg);
extern void binding_toggle_monocle(struct Seat *, union Arg);
extern void binding_snap(struct Seat *, union Arg);
extern void binding_toggle_floating(struct Seat *, union Arg);

extern void binding_change_split_ratio(struct Seat *, union Arg);
extern void binding_change_main_depth(struct Seat *, union Arg);

extern void binding_focus_tile(struct Seat *, union Arg);
extern void binding_focus_next(struct Seat *, union Arg);
extern void binding_focus_prev(struct Seat *, union Arg);
extern void binding_move_next(struct Seat *, union Arg);
extern void binding_move_prev(struct Seat *, union Arg);

// Bindings for relative movement around spaces
// A "busy" space is one with any windows.  An "idle" space is one which has no
// windows and is not active on any output.
void cycle_workspace(struct Seat *, int direction);
extern void binding_activate_next_space(struct Seat *, union Arg);
extern void binding_activate_prev_space(struct Seat *, union Arg);
extern void binding_activate_next_busy_space(struct Seat *, union Arg);
extern void binding_activate_prev_busy_space(struct Seat *, union Arg);
extern void binding_activate_next_idle_space(struct Seat *, union Arg);
extern void binding_activate_prev_idle_space(struct Seat *, union Arg);

extern void binding_move_to_next_space(struct Seat *, union Arg);
extern void binding_move_to_prev_space(struct Seat *, union Arg);
extern void binding_move_to_next_idle_space(struct Seat *, union Arg);

// Bindings for statically-numbered spaces
extern void binding_activate_space(struct Seat *, union Arg);
extern void binding_move_to_space(struct Seat *, union Arg);

// Functions used to manage bindings
extern void init_xkb_bindings(struct Seat *);
extern void manage_xkb_bindings(struct Seat *);
extern void remove_xkb_bindings(struct Seat *);
extern void lock_xkb_bindings(struct Seat *);
extern void unlock_xkb_bindings(struct Seat *);

// Mod+drag pointer bindings (river_pointer_binding_v1)
extern void init_pointer_bindings(struct Seat *);
extern void destroy_pointer_bindings(struct Seat *);
extern void manage_pointer_bindings(struct Seat *);


// config.c

extern int static_spaces;
extern void (*default_layout)(struct Space *, struct Rect);
extern bool default_floating;  // New windows are floating by default (config)

extern uint32_t focused_color[4];
// One colour per seat, in seat order (red, green, blue, amber)
extern uint32_t seat_colors[][4];
extern const int seat_color_count;

extern int monocle_borderpx;

extern int tiled_borderpx;
extern int tiled_margin;
extern int tiled_output_padding;
extern int tiled_main_size;
extern float tiled_splitratio;

extern bool focus_follows_pointer;
extern bool pointer_follows_focus;

extern struct Binddef binds[];


#endif
