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
enum { FRAME = 4, COMPACT_TITLE = 28, ADWAITA_TITLE = 34, PANEL = 44 };
extern int titlebar_height; // Client offset also includes the top FRAME.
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
	uint64_t uid;
	struct wl_list link;    // WindowManager.spaces
	struct Output *output;  // May be null
	struct Window *focused; // May be null

	int strip_offset;
	int shift_x, shift_y, from_x, from_y;
	int spring_x, spring_y;
	int64_t shift_start;
	struct Rect packed_bounds;
	int packed_count;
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
	int panel_count, menu_panel, menu_x, menu_y;
	int64_t canvas_x, canvas_y;
	struct Rect viewport;
	double ui_scale;
	int zoom_step, zoom_base_width;
	struct Seat *pilot;
	struct Output *follow;
	int64_t pan_id;
	int pan_x, pan_y;
	struct Surface *menu, *unzoom, *tip, *dismiss;
	int app_page;
	int category, selection, columns, page_size;
	char query[128];
	struct Seat *menu_seat;
	bool menu_open, power_menu;
	int power_confirm;
	struct Window *menu_window;

	struct Seat *swipe_seat;
	int swipe_x, swipe_y, swipe_origin_x, swipe_origin_y;
	int64_t settle_start;
	uint64_t slide_active, slide_peer;
	int peer_x, peer_y;
	struct Space *active;   // Non-null
};

// A Window is a rectangle under management.
struct Window {
	uint64_t uid, revision;
	struct Rect activity_anchor;
	bool has_origin, origin_pending;
	int origin_x, origin_y;
	int64_t activity_until;
	struct wl_list link;    // WindowManager.windows
	struct river_window_v1 *obj;
	struct river_node_v1 *node;

	char *title, *app_id;
	char identifier[33];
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

	int64_t reveal_start, minimize_start, move_start;
	struct Surface *minimize_surface;
	struct Rect task_button, source, previous, move_from, painted;
	bool transition_clipped;

	// Information for the render sequence
	struct Rect layout;

	struct Space *space;    // Non-null
	unsigned group, stack_id; // Magnetic group and tab stack are independent.
	struct Rect pair_home, group_start;
	struct Rect tab_rect; // Active tab relative to the client origin
	bool pair_paused, tab_hidden;
	int strip_width, strip_order, strip_row, strip_weight;
	bool strip_saved;
	struct Window *canvas_anchor;
	struct Rect canvas_restore; // Position relative to the expanded window.
	struct Rect preferred, manual_layout;
	enum Snap manual_snap;
	bool manual_floating, manual_return;
	int min_width, min_height, max_width, max_height;
	int client_width, client_height;
	int64_t scale_change_until;
	bool dialog, detached, packed, center_pending;
	uint64_t parent_id;
	struct Space *mosaic_home;
	struct Space *home;
	struct Rect home_layout, home_restore;
	enum Snap home_snap;
	bool home_floating, home_return;
};

enum ViewMode { VIEW_NONE, VIEW_OVERVIEW, VIEW_CANVAS, VIEW_PALETTE };

struct Navigation {
	enum ViewMode mode;
	struct Surface *surface;
	struct Window *drag;
	bool pressed, moved, enlarged;
	int64_t transition;
	int start_x, start_y, origin_x, origin_y;
	int selection, columns, page_size, drag_space;
	double scale, x, y; // Map centre in layout coordinates
	char query[128];
};

// A Seat is a collection of input devices.
struct Seat {
	struct _GList *undo, *favorites;
	struct Edit *edit;
	char *closed_app;
	bool receive_windows;
	struct Output *camera;
	struct wl_list link;    // WindowManager.seats
	struct river_seat_v1 *obj;
	struct river_layer_shell_seat_v1 *ls;
	struct wl_list xkb_bindings;  // XkbBinding

	bool keyboard, offline;
	struct wl_seat *input;
	char *name;  // Wayland seat name for clipboard selection
	struct wl_pointer *pointer;
	struct wl_cursor_theme *cursor_theme;
	struct wl_surface *cursor_surface;
	struct wl_cursor *cursor;
	uint32_t enter_serial;
	struct wl_keyboard *keys;
	struct xkb_state *key_state;
	struct Surface *hover, *preview;
	double pending_zoom;
	int64_t launch_time;
	struct Rect launch_source;
	int x, y;
	uint32_t last_click;
	struct Window *last_title;
	struct _GList *recent;
	struct Surface *switcher;
	struct Navigation view;
	struct Window *switch_target;
	struct Window *desktop_focus; // Focus before Show desktop
	bool op_release, dragged;
	int64_t edge_time;
	double edge_x, edge_y;
	bool reveal_focus;
	bool warp;              // Warp pointer to focused window
	bool moved;             // The pointer has moved since last manage
	struct Window *entered; // This window has been entered

	bool ls_focused, reclaim_focus;        // Layer shell surface has focus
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
	bool aligned;
	uint32_t op_edges;         // RIVER_WINDOW_V1_EDGES_* for resize, else 0
	bool op_title;
	bool op_workspace; // Ctrl held at the start of a title drag
	bool detach_tab_target;
	struct Window *op_detach; // Ctrl-pressed tab, until the drag threshold
	bool op_pending;           // op_start_pointer request deferred to manage
	bool op_started;           // op_start_pointer has been sent

	// Mod+drag pointer bindings (river_pointer_binding_v1). A binding press
	// starts an interactive move/resize on the window under the pointer.
	struct river_pointer_binding_v1 *move_binding;   // super + BTN_LEFT
	struct river_pointer_binding_v1 *resize_binding; // super + BTN_RIGHT
	struct river_pointer_binding_v1 *detach_binding;
	struct Window *detach_target;
	bool detach_enabled;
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


// history.c and activities.c
uint64_t window_id(struct Window *);
struct Window *find_window(uint64_t);
void history_begin(struct Seat *);
void history_end(struct Seat *);
void history_clear(struct Seat *);
void binding_undo(struct Seat *, union Arg);
void checkpoint_outputs(void);
void activity_pending(struct Window *);
void camera_release(struct Seat *);
bool camera_link(struct Seat *, struct Output *);
bool handoff(struct Seat *, struct Seat *);
bool camera_allowed(struct Seat *, struct Output *);

// desktop.c
struct _cairo;
void frame_clip(struct _cairo *, int width, int height, int title, int shadow, int edge, int backing);
void draw_tab_base(struct _cairo *, struct Rect, unsigned accent);
struct Rect launcher_rect(struct Output *, int width, int height);
struct Rect tab_hint_rect(struct Window *, struct Rect);
int tab_height(struct Window *, bool active, int available);
struct Window *hovered_tab(struct Seat *);
struct Window *hovered_title(struct Seat *);
int edge_workspace(struct Seat *, struct Output *);
void detach_tab(struct Window *tab, struct Window *front);
bool tab_contains(struct Window *, int, int);
unsigned tab_accent(void);
bool adwaita_controls(void);
bool fixed_size(const struct Window *);
uint32_t allowed_edges(const struct Window *, uint32_t edges);
struct Rect constrain_size(const struct Window *, struct Rect, uint32_t edges);
int frame_edges(int edge, bool csd, int width, int height, int x, int y);
const char *frame_cursor(int edges, bool button);
// preview.c
double preview_scale(int width, int height, int max_width, int max_height);
void preview_global(struct wl_registry *, uint32_t, const char *);
struct _cairo_surface *preview_update(struct _cairo_surface *, void *, int, int, uint32_t);
struct _cairo_surface *preview_get(const char *, struct wl_shm *);
void preview_end(void);
int preview_timeout(int timeout);
void preview_tick(void);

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
void canvas_settle(struct Window *);
void canvas_swipe(struct Space *, int, int);
void canvas_place(struct Window *, struct Window *);
void canvas_sync(int previous_grid);
bool canvas_held(struct Window *);
void canvas_resize(struct Window *, struct Rect);
bool is_maximized(struct Window *);
void canvas_maximize(struct Window *, bool);
void canvas_move(struct Window *, int, int);
void canvas_drop(struct Window *);
void canvas_viewport(struct Output *);
void canvas_publish(void);
bool canvas_pinch_map(struct Seat *, double factor);
void canvas_zoom(struct Navigation *, double, int, int);
void canvas_fit(struct Seat *);
void canvas_arrange(struct Seat *);
bool canvas_offscreen(struct Window *);
void binding_canvas_zoom(struct Seat *, union Arg);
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
void window_menu(struct Window *, struct Seat *, int x, int y);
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
void placement_origin(struct Window *, struct Seat *);
extern void place_window(struct Window *);
extern void float_window(struct Window *);
void set_dialog_parent(struct Window *, struct Window *);
void center_dialog(struct Window *);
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
bool effect(const char *);
void shift_view(struct Space *, int, int);
void step_view(struct Space *);
void animate_position(struct Window *, int *, int *);
void animation_configure(bool enabled, int speed);
int64_t animation_frame(void);
void schedule_frame(void);
struct Rect overview_rect(struct Rect card, struct Rect window, struct Rect bounds, double progress);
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
	double previous_dx, previous_dy;
};
double pinch_zoom(struct Gesture *, double scale);
enum GestureAction gesture_action(struct Gesture);
void swipe_motion(struct Seat *, struct Gesture, bool end, bool cancel);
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
void launch_origin(struct Seat *);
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
uint64_t space_id(struct Space *);
struct Space *workspace_neighbor(struct Space *, int);
void reset_slide(struct Output *);
void step_slide(struct Output *);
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
bool overview_reorder(int, int);
bool overview_move(struct Seat *, struct Window *, int);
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
extern bool mosaic;
extern bool scroll_mode;
extern int magnet_distance;
void pause_pair(struct Window *);
void toggle_pair(struct Window *);
void binding_pair(struct Seat *, union Arg);
void unpair(struct Window *);
struct Window *tab_neighbor(struct Window *, int);
struct Window *tab_target(struct Window *, struct Seat *);
void arrange_tabs(void);
void select_tab(struct Window *);
void stack_window(struct Window *, struct Window *);
void binding_tabs(struct Seat *, union Arg);
void leave_group(struct Window *);
void join_stack(struct Window *, struct Window *);
bool same_stack(struct Window *, struct Window *);
void join_group(struct Window *, struct Window *);
bool same_group(struct Window *, struct Window *);
void restore_group(struct Window *);
struct Window *magnet(struct Window *, bool);
struct Window *pair_target(struct Window *, bool);
void move_pair(struct Seat *, struct Window *);
void scroll_insert(struct Window *, struct Window *);
void scroll_leave(void);
bool in_strip(struct Window *);
void scroll_layout(struct Space *, struct Rect);
struct Window *scroll_neighbor(struct Window *, int);
void scroll_toggle(struct Window *);
void scroll_resize(struct Seat *, struct Rect);
struct Rect scroll_drop(struct Window *, int x, int y, bool apply);
void mosaic_leave(void);
void mosaic_manage(void);
void place_floating(struct Window *, struct Rect);
void mosaic_drop(struct Window *, int x, int y);
void mosaic_closed(struct Window *);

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
