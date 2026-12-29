// SPDX-License-Identifier: GPL-3.0-or-later
#include "palette.h"

static char *directory(void) {
	return g_build_filename(g_get_user_state_dir(), "seatwave", "activities", NULL);
}

static const char *str(json_object *obj, const char *key) {
	return json_object_get_string(json_object_object_get(obj, key)) ?: "";
}

static int number(json_object *obj, const char *key) {
	return json_object_get_int(json_object_object_get(obj, key));
}

static void field(json_object *obj, const char *key, int value) {
	json_object_object_add(obj, key, json_object_new_int(value));
}

static void text_field(json_object *obj, const char *key, const char *value) {
	json_object_object_add(obj, key, json_object_new_string(value ?: ""));
}

static int workspace(struct Space *space) {
	struct Space *p;
	int i = 0;
	wl_list_for_each (p, &wm.spaces, link) {
		i++;
		if (p == space)
			return i;
	}
	return 1;
}

static char *activity_path(const char *name) {
	g_autofree char *dir = directory();
	g_autofree char *escaped = g_uri_escape_string(name, NULL, false);
	return g_strdup_printf("%s/%s.json", dir, escaped);
}

bool activity_save(const char *name) {
	if (wm.locked || !name || !*name || strlen(name) > 72)
		return false;
	g_autofree char *dir = directory();
	if (g_mkdir_with_parents(dir, 0700))
		return false;
	json_object *root = json_object_new_object();
	json_object *windows = json_object_new_array(), *outputs = json_object_new_object();
	text_field(root, "name", name);
	json_object_object_add(root, "windows", windows);
	json_object_object_add(root, "outputs", outputs);
	struct Output *o;
	wl_list_for_each (o, &wm.outputs, link) {
		if (!o->connector)
			continue;
		json_object *head = json_object_new_object(), *bars = json_object_new_array();
		json_object_object_add(outputs, o->connector, head);
		field(head, "x", o->real.x);
		field(head, "y", o->real.y);
		field(head, "workspace", workspace(o->active));
		json_object_object_add(head, "bars", bars);
		for (int i = 0; i < o->panel_count; i++)
			json_object_array_add(
			    bars, json_object_new_boolean(panel_flag(o->panels[i].config, "enabled", true)));
	}
	struct Window *w;
	wl_list_for_each_reverse (w, &wm.windows, link) {
		if (w->dialog || !w->space || w->layout.width < 1)
			continue;
		o = w->space->output;
		// Hidden tabs can still have the row they occupied before joining.
		struct Window *slot = w;
		if (scroll_mode && w->tab_hidden) {
			struct Window *peer;
			wl_list_for_each(peer, &wm.windows, link) {
				if (same_stack(peer, w) && !peer->tab_hidden) {
					slot = peer;
					break;
				}
			}
		}
		struct Rect r = slot->layout;
		json_object *item = json_object_new_object();
		json_object_array_add(windows, item);
		text_field(item, "app", w->app_id);
		text_field(item, "title", w->title);
		text_field(item, "output", o ? o->connector : NULL);
		field(item, "workspace", workspace(w->space));
		field(item, "id", window_id(w));
		field(item, "group", w->group);
		field(item, "stack", w->stack_id);
		field(item, "selected", w->stack_id && !w->tab_hidden);
		field(item, "x", r.x - (o ? o->windowed.x : 0));
		field(item, "y", r.y - (o ? o->windowed.y : 0));
		field(item, "restore_x", w->restore.x - (o ? o->windowed.x : 0));
		field(item, "restore_y", w->restore.y - (o ? o->windowed.y : 0));
		field(item, "restore_width", w->restore.width);
		field(item, "restore_height", w->restore.height);
		field(item, "width", r.width);
		field(item, "height", r.height);
		field(item, "snap", w->snap);
		field(item, "tiled", !w->floating);
		field(item, "minimized", w->minimized);
		field(item, "order", slot->strip_order);
		field(item, "row", slot->strip_row);
		field(item, "row_weight", slot->strip_weight);
		field(item, "split", w->space->tiled_splitratio * 1000);
		field(item, "bottom", w->space->bottom_split * 1000);
		field(item, "slot", w->tile_slot);
		field(item, "weight", w->tile_weight * 1000);
	}
	g_autofree char *path = activity_path(name);
	const char *data = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY);
	bool ok = g_file_set_contents_full(path, data, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
	json_object_put(root);
	return ok;
}

void checkpoint_outputs(void) {
	if (!wm.locked && !wl_list_empty(&wm.windows) && wl_list_length(&wm.outputs) > 1)
		activity_save("Before disconnect");
}

static void release_json(void *p) {
	json_object_put(p);
}

GPtrArray *activities(void) {
	GPtrArray *items = g_ptr_array_new_with_free_func(release_json);
	g_autofree char *dir = directory();
	g_autoptr(GDir) entries = g_dir_open(dir, 0, NULL);
	const char *file;
	while (entries && (file = g_dir_read_name(entries))) {
		if (!g_str_has_suffix(file, ".json"))
			continue;
		g_autofree char *path = g_build_filename(dir, file, NULL);
		json_object *root = json_object_from_file(path);
		json_object *windows = json_object_object_get(root, "windows");
		const char *name = str(root, "name");
		bool valid = *name && strlen(name) <= 72 && g_utf8_validate(name, -1, NULL) &&
		             json_object_is_type(windows, json_type_array) &&
		             json_object_is_type(json_object_object_get(root, "outputs"), json_type_object);
		for (int i = 0; valid && i < json_object_array_length(windows); i++)
			valid = json_object_is_type(json_object_array_get_idx(windows, i), json_type_object);
		if (valid)
			g_ptr_array_add(items, root);
		else
			json_object_put(root);
	}
	return items;
}

struct App *desktop_for(GPtrArray *apps, const char *id) {
	if (!id || !*id)
		return NULL;
	for (int i = 0; i < apps->len; i++) {
		struct App *app = apps->pdata[i];
		const char *file = g_app_info_get_id(app->info);
		if (!file)
			continue;
		g_autofree char *base = g_strdup(file);
		if (g_str_has_suffix(base, ".desktop"))
			base[strlen(base) - 8] = 0;
		if (!g_ascii_strcasecmp(base, id) || !g_ascii_strcasecmp(file, id))
			return app;
	}
	return NULL;
}

// Match clients once. IDs stored in the file only identify pairs within that file.
static json_object *pending;
static int64_t expires;
static uint64_t cutoff;

static void place(struct Window *w, json_object *item) {
	struct Output *o = NULL, *head;
	wl_list_for_each (head, &wm.outputs, link)
		if (!g_strcmp0(head->connector, str(item, "output")))
			o = head;
	struct Space *space = NULL, *p;
	int i = 0;
	wl_list_for_each (p, &wm.spaces, link)
		if (++i == number(item, "workspace"))
			space = p;
	if (o &&
	    (canvas_grid || static_spaces == 1 || (space && active_on_output(space) && space != o->active)))
		space = o->active;
	if (!space || (canvas_grid && !active_on_output(space)))
		space = o ? o->active : w->space;
	if (!o)
		o = space->output ?: active_on_output(w->space);
	if (!o && !wl_list_empty(&wm.outputs))
		o = wl_container_of(wm.outputs.next, o, link);
	if (!o)
		return;
	unpair(w);
	if (w->space != space || number(item, "minimized"))
		replace_window(w);
	w->space = space;
	if (!active_on_output(space))
		space->output = o;
	w->activity_anchor = o->windowed;
	w->activity_until = g_get_monotonic_time() + 3000000;
	w->minimized = number(item, "minimized");
	w->desktop_hidden = false;
	w->float_requested = false;
	w->exit_fullscreen = w->fullscreen || w->fake_fullscreen;
	w->layout =
	    (struct Rect){o->windowed.x + CLAMP(number(item, "x"), -10000000, 10000000),
	                  o->windowed.y + CLAMP(number(item, "y"), -10000000, 10000000),
	                  CLAMP(number(item, "width"), 1, 32768), CLAMP(number(item, "height"), 1, 32768)};
	w->restore = (struct Rect){o->windowed.x + CLAMP(number(item, "restore_x"), -10000000, 10000000),
	                           o->windowed.y + CLAMP(number(item, "restore_y"), -10000000, 10000000),
	                           CLAMP(number(item, "restore_width"), 0, 32768),
	                           CLAMP(number(item, "restore_height"), 0, 32768)};
	w->floating = canvas_grid || mosaic || scroll_mode || !number(item, "tiled");
	w->snap = canvas_grid || scroll_mode ? FREE : CLAMP(number(item, "snap"), FREE, BOTTOM_RIGHT);
	w->preferred = w->layout;
	w->mosaic_home = NULL;
	w->return_to_tile = false;
	if (scroll_mode) {
		w->strip_order = CLAMP(number(item, "order"), 0, 100000);
		w->strip_row = CLAMP(number(item, "row"), 0, 100000);
		w->strip_weight = CLAMP(number(item, "row_weight"), 0, 100000);
		w->strip_width = w->layout.width;
	}
	if (!w->floating) {
		w->tile_slot = CLAMP(number(item, "slot"), FREE, BOTTOM_RIGHT);
		w->tile_weight = MAX(0, number(item, "weight")) / 1000.;
		space->tiled_splitratio = CLAMP(number(item, "split"), 100, 900) / 1000.;
		space->bottom_split = CLAMP(number(item, "bottom"), 100, 900) / 1000.;
	}
	if (!space->focused && !w->minimized)
		space->focused = w;
	field(item, "live", window_id(w));
	if (canvas_grid || mosaic)
		return;
	// Older activities stored a stack in the group field with tabbed set.
	int stack = number(item, "tabbed") ? number(item, "group") : number(item, "stack");
	int group = number(item, "tabbed") ? 0 : number(item, "group");
	int pair = number(item, "pair");
	if (!stack && !group && !pair)
		return;
	struct Window *tab = NULL, *neighbor = NULL;
	for (int i = 0; i < json_object_array_length(pending); i++) {
		json_object *peer = json_object_array_get_idx(pending, i);
		struct Window *mate = find_window(number(peer, "live"));
		if (!mate || mate == w || mate->space != space)
			continue;
		int other = number(peer, "tabbed") ? number(peer, "group") : number(peer, "stack");
		if (stack && stack == other)
			tab = mate;
		else if ((group && group == number(peer, "group") && !number(peer, "tabbed")) ||
		         (pair && pair == number(peer, "id") && number(peer, "pair") == number(item, "id")))
			neighbor = mate;
	}
	if (tab) {
		join_stack(w, tab);
		w->tab_hidden = true;
		if (number(item, "selected"))
			select_tab(w);
	}
	if (!scroll_mode && neighbor && !w->group)
		join_group(w, neighbor);
}

void activity_pending(struct Window *w) {
	if (!pending)
		return;
	if (wm.locked || g_get_monotonic_time() >= expires) {
		g_clear_pointer(&pending, release_json);
		return;
	}
	// The panel service and wlr-randr report new work areas asynchronously.
	if (w->activity_until > g_get_monotonic_time() && active_on_output(w->space)) {
		struct Rect now = w->space->output->windowed;
		int dx = now.x - w->activity_anchor.x, dy = now.y - w->activity_anchor.y;
		w->layout.x += dx;
		w->layout.y += dy;
		w->restore.x += dx;
		w->restore.y += dy;
		w->activity_anchor = now;
	}
	if (w->dialog || !w->app_id || w->float_requested || window_id(w) <= cutoff)
		return;
	for (int i = 0; i < json_object_array_length(pending); i++) {
		json_object *item = json_object_array_get_idx(pending, i);
		if (number(item, "launch") && !number(item, "live") && !strcmp(str(item, "app"), w->app_id)) {
			place(w, item);
			break;
		}
	}
}

static void restore_workspaces(json_object *heads) {
	if (canvas_grid || mosaic || static_spaces <= 1)
		return;
	struct Output *o;
	wl_list_for_each (o, &wm.outputs, link) {
		if (!o->connector)
			continue;
		int index = number(json_object_object_get(heads, o->connector), "workspace");
		int i = 0;
		struct Space *space;
		wl_list_for_each (space, &wm.spaces, link) {
			if (++i != index || space == o->active)
				continue;
			struct Space *previous = o->active;
			struct Output *other = active_on_output(space);
			if (other) {
				other->active = previous;
				previous->output = other;
			}
			o->active = space;
			space->output = o;
			struct Seat *s;
			wl_list_for_each (s, &wm.seats, link) {
				if (s->focused == previous)
					s->focused = space;
				else if (other && s->focused == space)
					s->focused = previous;
				else
					continue;
				s->focused_window = s->focused->focused;
			}
			break;
		}
	}
}

bool activity_load(struct Seat *seat, json_object *root, GPtrArray *apps) {
	if (wm.locked || !seat || !root)
		return false;
	struct Seat *other;
	wl_list_for_each (other, &wm.seats, link)
		if (other->op_window || other->view.drag)
			return false;
	const char *name = str(root, "name");
	if (strcmp(name, "Before activity") && !activity_save("Before activity"))
		return false;
	g_clear_pointer(&pending, release_json);
	pending = json_object_get(json_object_object_get(root, "windows"));
	expires = g_get_monotonic_time() + 15000000;
	cutoff = 0;
	struct Window *w;
	wl_list_for_each (w, &wm.windows, link) {
		uint64_t id = window_id(w);
		cutoff = MAX(cutoff, id);
	}
	g_autoptr(GHashTable) used = g_hash_table_new(NULL, NULL);
	history_begin(seat);
	restore_workspaces(json_object_object_get(root, "outputs"));
	int n = json_object_array_length(pending);
	for (int i = 0; i < n; i++) {
		json_object *item = json_object_array_get_idx(pending, i);
		json_object_object_del(item, "live");
		json_object_object_del(item, "launch");
	}
	// Prefer exact title matches before consuming a same-app fallback.
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < n; i++) {
			json_object *item = json_object_array_get_idx(pending, i);
			if (number(item, "live") || !*str(item, "app"))
				continue;
			wl_list_for_each (w, &wm.windows, link) {
				if (w->dialog || g_hash_table_contains(used, w) ||
				    g_strcmp0(w->app_id, str(item, "app")) ||
				    (!pass && g_strcmp0(w->title, str(item, "title"))))
					continue;
				g_hash_table_add(used, w);
				place(w, item);
				break;
			}
			if (pass && !number(item, "live")) {
				struct App *app = desktop_for(apps, str(item, "app"));
				if (app) {
					field(item, "launch", 1);
					start_app(seat, app);
				}
			}
		}
	}
	for (int i = 0; i < n; i++) {
		w = find_window(number(json_object_array_get_idx(pending, i), "live"));
		if (w && (!w->floating || mosaic)) {
			wl_list_remove(&w->link);
			wl_list_insert(&wm.windows, &w->link);
		}
	}
	history_end(seat);
	g_autofree char *path = activity_path(name);
	binding_spawn(seat, (union Arg){.v = (char *[]){"seatwave-activity", path, NULL}});
	return true;
}
