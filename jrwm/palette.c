// SPDX-License-Identifier: GPL-3.0-or-later
#include <math.h>
#include "palette.h"

const char *result_type(enum ResultKind kind) {
	static const char *names[] = {"Window", "App",        "Settings",      "Action",
	                              "File",   "Calculator", "Save activity", "Activity",
	                              "Reopen", "Handoff",    "Follow"};
	return names[kind];
}

// Case-fold before walking codepoints. Exact names outrank substrings,
// which outrank ordered initials and other non-contiguous matches.
int fuzzy_rank(const char *text, const char *query) {
	if (!*query)
		return 60;
	g_autofree char *a = g_utf8_casefold(text, -1);
	g_autofree char *q = g_utf8_casefold(query, -1);
	if (!strcmp(a, q))
		return 0;
	if (g_str_has_prefix(a, q))
		return 10;
	if (strstr(a, q))
		return 20;
	const char *p = a;
	int gap = 0;
	for (const char *c = q; *c; c = g_utf8_next_char(c)) {
		if (g_unichar_isspace(g_utf8_get_char(c)))
			continue;
		while (*p && g_utf8_get_char(p) != g_utf8_get_char(c)) {
			p = g_utf8_next_char(p);
			gap++;
		}
		if (!*p)
			return -1;
		p = g_utf8_next_char(p);
	}
	return 40 + MIN(40, gap);
}

// Arithmetic only. No shell, scripting language or function calls.
static void spaces(const char **p) {
	while (g_ascii_isspace(**p))
		(*p)++;
}

static double expression(const char **p, int precedence, int depth) {
	if (depth > 32)
		return NAN;
	spaces(p);
	double x;
	if (**p == '(') {
		(*p)++;
		x = expression(p, 0, depth + 1);
		spaces(p);
		if (**p != ')')
			return NAN;
		(*p)++;
	} else if (**p == '-' || **p == '+') {
		char op = *(*p)++;
		x = expression(p, 3, depth + 1) * (op == '-' ? -1 : 1);
	} else {
		char *end;
		x = g_ascii_strtod(*p, &end);
		if (end == *p)
			return NAN;
		*p = end;
	}
	while (isfinite(x)) {
		spaces(p);
		char op = **p;
		int level = op == '+' || op == '-' ? 1 : op == '*' || op == '/' ? 2 : 0;
		if (level <= precedence)
			break;
		(*p)++;
		double y = expression(p, level, depth + 1);
		if (!isfinite(y) || (op == '/' && !y))
			return NAN;
		x = op == '+' ? x + y : op == '-' ? x - y : op == '*' ? x * y : x / y;
	}
	return x;
}

bool calculate(const char *q, double *value) {
	if (*q == '=')
		q++;
	*value = expression(&q, 0, 0);
	return isfinite(*value) && !*q;
}

static void result_free(void *data) {
	struct Result *r = data;
	g_free(r->name);
	g_free(r->value);
	g_free(r->key);
	g_free(r->detail);
	g_free(r);
}

struct Palette *palette_new(void) {
	struct Palette *p = g_new0(struct Palette, 1);
	p->rows = g_ptr_array_new_with_free_func(result_free);
	p->activities = activities();
	p->files = g_ptr_array_new_with_free_func(g_free);
	// A bounded, non-recursive set. Never walk an entire home tree on input.
	const char *dirs[] = {g_get_home_dir(), g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS),
	                      g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD),
	                      g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP)};
	for (int i = 0; i < G_N_ELEMENTS(dirs); i++) {
		if (!dirs[i] || (i && !strcmp(dirs[i], dirs[0])))
			continue;
		g_autoptr(GDir) dir = g_dir_open(dirs[i], 0, NULL);
		const char *file;
		for (int n = 0; dir && n < 256 && (file = g_dir_read_name(dir)); n++)
			if (*file != '.' && g_utf8_validate(file, -1, NULL))
				g_ptr_array_add(p->files, g_build_filename(dirs[i], file, NULL));
	}
	return p;
}

void palette_free(struct Palette *p) {
	g_ptr_array_unref(p->files);
	g_ptr_array_unref(p->rows);
	g_ptr_array_unref(p->activities);
	g_free(p);
}

static int compare(const void *a, const void *b) {
	const struct Result *x = *(struct Result *const *)a, *y = *(struct Result *const *)b;
	if (x->score != y->score)
		return x->score - y->score;
	if (x->kind != y->kind)
		return x->kind - y->kind;
	return g_utf8_collate(x->name, y->name);
}

static void add(struct Palette *p, struct Seat *s, enum ResultKind kind, const char *name, const char *value,
                uint64_t id, const char *detail, int rank) {
	if (rank < 0)
		return;
	struct Result *r = g_new0(struct Result, 1);
	r->kind = kind;
	r->name = g_strdup(name);
	r->value = g_strdup(value);
	r->id = id;
	r->detail = g_strdup(detail);
	r->key = g_strdup_printf("%d:%s:%s", kind, name, value ?: "");
	r->score = rank;
	GList *recent = g_list_find_custom(s->favorites, r->key, (GCompareFunc)g_strcmp0);
	if (recent && rank != 0)
		r->score -= (*p->built ? 6 : 45) - MIN(5, g_list_position(s->favorites, recent));
	g_ptr_array_add(p->rows, r);
}

enum ActionId {
	UNDO,
	OVERVIEW,
	MAXIMIZE_WINDOW,
	TILE_WINDOW,
	PAIR_WINDOWS,
	LOCK_SESSION,
	SCREENSHOT,
	ZOOM_IN,
	ZOOM_OUT,
	ZOOM_RESET,
	CLAIM,
	RELEASE,
	SHARE,
	STOP_SHARE,
	UNFOLLOW
};

void palette_update(struct Palette *p, struct Seat *s, GPtrArray *apps) {
	const char *q = s->view.query;
	if (p->ready && !strcmp(p->built, q))
		return;
	p->message[0] = 0;
	p->ready = true;
	p->confirm = NULL;
	g_strlcpy(p->built, q, sizeof p->built);
	g_ptr_array_set_size(p->rows, 0);
	double result;
	if (calculate(q, &result)) {
		char number[G_ASCII_DTOSTR_BUF_SIZE];
		g_ascii_formatd(number, sizeof number, "%.12g", result);
		add(p, s, RESULT_NUMBER, number, NULL, 0, NULL, 0);
	}
	if (!g_ascii_strncasecmp(q, "save ", 5) && q[5] && strlen(q + 5) <= 72) {
		g_autofree char *name = g_strdup(q + 5);
		g_strstrip(name);
		if (*name && strcmp(name, "Before activity") && strcmp(name, "Before disconnect"))
			add(p, s, RESULT_SAVE, name, NULL, 0,
			    "Save window titles and layout locally. Replaces an activity with this name.", 0);
	}
	struct Window *w;
	wl_list_for_each (w, &wm.windows, link) {
		const char *title = w->title ?: w->app_id ?: "Window";
		int score = fuzzy_rank(title, q);
		if (score < 0 && w->app_id)
			score = fuzzy_rank(w->app_id, q);
		add(p, s, RESULT_WINDOW, title, w->app_id, window_id(w), NULL, score);
	}
	g_autofree char *fold = g_utf8_casefold(q, -1);
	for (int i = 0; i < apps->len; i++) {
		struct App *app = apps->pdata[i];
		const char *name = g_app_info_get_display_name(app->info);
		int score = fuzzy_rank(name, q);
		if (app_rank(app, fold) == 2 && (score < 0 || score > 30))
			score = 30;
		add(p, s, RESULT_APP, name, g_app_info_get_id(app->info), i, NULL, score);
	}
	static const char *settings[][2] = {{"Appearance", "--desktop"},      {"Panels", "--panel"},
	                                    {"Shortcuts", "--shortcuts"},     {"Seats", "--seats"},
	                                    {"Touchpad", "--touchpad"},       {"Displays", "--displays"},
	                                    {"Power and battery", "--power"}, {"Window modes", "--canvas"},
	                                    {"Edit config", "--config"}};
	for (int i = 0; i < G_N_ELEMENTS(settings); i++)
		add(p, s, RESULT_SETTING, settings[i][0], settings[i][1], 0, NULL,
		    fuzzy_rank(settings[i][0], q));
	static const char *actions[] = {"Undo layout change",
	                                "Show window overview",
	                                "Maximize or restore window",
	                                "Tile or float window",
	                                "Group or ungroup windows",
	                                "Lock session",
	                                "Take screenshot",
	                                "Zoom in on Canvas",
	                                "Zoom out on Canvas",
	                                "Reset Canvas zoom",
	                                "Claim Canvas display",
	                                "Release Canvas display",
	                                "Allow handoff and followers",
	                                "Stop sharing Canvas",
	                                "Stop following"};
	for (int i = 0; i < G_N_ELEMENTS(actions); i++) {
		if ((i == UNDO && !s->undo) || (i >= ZOOM_IN && !canvas_grid) || (i == CLAIM && s->camera) ||
		    (i > CLAIM && !s->camera) || (i == UNFOLLOW && !s->camera->follow) ||
		    (i == SHARE && s->receive_windows) || (i == STOP_SHARE && !s->receive_windows) ||
		    (i == PAIR_WINDOWS && (mosaic || scroll_mode)) ||
		    (i == TILE_WINDOW && canvas_grid))
			continue;
		const char *detail =
		    i == LOCK_SESSION ? "Lock the entire session for everyone?"
		    : i == SHARE      ? "Other seats may send windows here and follow your panning."
		    : i == CLAIM      ? "Reserve Canvas keyboard navigation on this display for this seat?"
		    : i == SCREENSHOT
		        ? "Capture all displays, including other seats, and copy to your clipboard?"
		        : NULL;
		const char *name = i == TILE_WINDOW && scroll_mode ? "Join or leave split column" : actions[i];
		add(p, s, RESULT_ACTION, name, NULL, i, detail, fuzzy_rank(name, q));
	}
	if (s->closed_app) {
		struct App *app = desktop_for(apps, s->closed_app);
		if (app) {
			g_autofree char *name =
			    g_strdup_printf("Reopen %s", g_app_info_get_display_name(app->info));
			add(p, s, RESULT_REOPEN, name, s->closed_app, 0,
			    "Launch the app again. Unsaved contents cannot be restored.",
			    fuzzy_rank(name, q));
		}
	}
	if (*q)
		for (int i = 0; i < p->files->len; i++) {
			const char *path = p->files->pdata[i];
			g_autofree char *name = g_path_get_basename(path);
			add(p, s, RESULT_FILE, name, path, 0, NULL, fuzzy_rank(name, q));
		}
	for (int i = 0; i < p->activities->len; i++) {
		json_object *root = p->activities->pdata[i];
		const char *name = json_object_get_string(json_object_object_get(root, "name"));
		json_object *wins = json_object_object_get(root, "windows");
		json_object *heads = json_object_object_get(root, "outputs");
		g_autofree char *label = g_strdup_printf("Restore activity %s", name);
		g_autoptr(GString) summary = g_string_new(NULL);
		size_t count = json_object_array_length(wins);
		int displays = json_object_object_length(heads);
		g_string_append_printf(summary,
		                       "All seats · %zu window%s · %d display%s · panel visibility\n", count,
		                       count == 1 ? "" : "s", displays, displays == 1 ? "" : "s");
		for (int j = 0; j < MIN(5, json_object_array_length(wins)); j++) {
			json_object *item = json_object_array_get_idx(wins, j);
			const char *app = json_object_get_string(json_object_object_get(item, "app"));
			const char *display = json_object_get_string(json_object_object_get(item, "output"));
			int available = 0;
			for (int k = 0; k < j; k++)
				if (!g_strcmp0(app, json_object_get_string(json_object_object_get(
				                        json_object_array_get_idx(wins, k), "app"))))
					available--;
			wl_list_for_each (w, &wm.windows, link)
				if (!w->dialog && app && !g_strcmp0(app, w->app_id))
					available++;
			bool open = available > 0;
			const char *state = open ? "Open" : desktop_for(apps, app) ? "Launch" : "Unavailable";
			g_string_append_printf(
			    summary, "%s    ·    Workspace %d    ·    %s    ·    %s\n", display ?: "",
			    json_object_get_int(json_object_object_get(item, "workspace")), app ?: "", state);
		}
		if (count > 5)
			g_string_append_printf(summary, "… and %zu more windows\n", count - 5);
		g_string_append(
		    summary, "Reuse matching windows and launch missing apps. Documents are not restored.");
		int rank = fuzzy_rank(name, q);
		add(p, s, RESULT_LOAD, label, name, i, summary->str, rank < 0 ? fuzzy_rank(label, q) : rank);
	}
	struct Seat *peer;
	wl_list_for_each (peer, &wm.seats, link) {
		if (!canvas_grid || !s->camera || !peer->camera || !peer->receive_windows || !peer->name ||
		    peer == s)
			continue;
		g_autofree char *send = g_strdup_printf("Send window to %s", peer->name);
		g_autofree char *follow = g_strdup_printf("Follow %s on Canvas", peer->name);
		add(p, s, RESULT_SEND, send, peer->name, 0,
		    "Move the focused window and give the receiving seat focus?", fuzzy_rank(send, q));
		if (!peer->camera->follow)
			add(p, s, RESULT_FOLLOW, follow, peer->name, 0,
			    "Link this display to the other seat’s Canvas pan movements?",
			    fuzzy_rank(follow, q));
	}
	g_ptr_array_sort(p->rows, compare);
}

bool palette_run(struct Seat *s, struct Result *r, GPtrArray *apps) {
	if (wm.locked)
		return false;
	struct Window *w;
	struct Seat *peer;
	struct App *app;
	switch (r->kind) {
	case RESULT_WINDOW:
		w = find_window(r->id);
		if (!w)
			return false;
		focus_from_overview(s, w);
		break;
	case RESULT_APP:
		start_app(s, apps->pdata[r->id]);
		break;
	case RESULT_REOPEN:
		app = desktop_for(apps, r->value);
		if (!app)
			return false;
		start_app(s, app);
		break;
	case RESULT_SETTING:
		binding_spawn(s, (union Arg){.v = (char *[]){"seatwave-settings", r->value, NULL}});
		break;
	case RESULT_FILE:
		binding_spawn(s, (union Arg){.v = (char *[]){"gio", "open", r->value, NULL}});
		break;
	case RESULT_SEND:
	case RESULT_FOLLOW:
		wl_list_for_each (peer, &wm.seats, link)
			if (!g_strcmp0(peer->name, r->value) && peer->camera && peer->receive_windows)
				return r->kind == RESULT_SEND ? handoff(s, peer)
				                              : camera_link(s, peer->camera);
		return false;
	case RESULT_ACTION:
		if (r->id == MAXIMIZE_WINDOW || r->id == TILE_WINDOW || r->id == PAIR_WINDOWS)
			history_begin(s);
		switch (r->id) {
		case UNDO:
			binding_undo(s, (union Arg){0});
			break;
		case OVERVIEW:
			binding_view(s, (union Arg){.i = VIEW_OVERVIEW});
			break;
		case MAXIMIZE_WINDOW:
			binding_snap(s, (union Arg){.i = MAXIMIZE});
			break;
		case TILE_WINDOW:
			binding_toggle_floating(s, (union Arg){0});
			break;
		case PAIR_WINDOWS:
			binding_pair(s, (union Arg){0});
			break;
		case LOCK_SESSION:
			binding_spawn(s, (union Arg){.v = (char *[]){"seatwave-lock", NULL}});
			break;
		case SCREENSHOT:
			binding_spawn(s,
			              (union Arg){.v = (char *[]){"seatwave-screenshot", "full", s->name, NULL}});
			break;
		case ZOOM_IN:
		case ZOOM_OUT:
		case ZOOM_RESET:
			binding_canvas_zoom(s, (union Arg){.i = r->id == ZOOM_IN ? 1 : r->id == ZOOM_OUT ? -1 : 0});
			break;
		case CLAIM:
		case UNFOLLOW:
			return camera_link(s, NULL);
		case RELEASE:
			camera_release(s);
			break;
		case SHARE:
			s->receive_windows = true;
			break;
		case STOP_SHARE:
			s->receive_windows = false;
			struct Output *o;
			wl_list_for_each (o, &wm.outputs, link)
				if (o->follow == s->camera)
					o->follow = NULL;
			break;
		}
		history_end(s);
		break;
	default:
		return false;
	}
	return true;
}
