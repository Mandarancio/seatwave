// SPDX-License-Identifier: GPL-3.0-or-later
#include <glib.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>
#include "jrwm.h"

#define CONFIG "jrwm.conf"

struct Binddef *active_binds = binds;
static char *config_path;
static GArray *current;

static const struct {
	const char *name;
	int mask;
} modifiers[] = {
	{"Meta", RIVER_SEAT_V1_MODIFIERS_MOD4},
	{"Ctrl", RIVER_SEAT_V1_MODIFIERS_CTRL},
	{"Alt", RIVER_SEAT_V1_MODIFIERS_MOD1},
	{"Shift", RIVER_SEAT_V1_MODIFIERS_SHIFT},
};

// Generate the editable template from the compiled shortcuts.
void print_defaults(void) {
	puts("# Seatwave window manager. Save to apply to all seats.\n"
	     "# Use Meta, Ctrl, Alt, Shift and an XKB key name. Remove a line to unbind.\n"
	     "# Launch a program with exec followed by its name and arguments.\n"
	     "# Meta+Escape = exec seatwave-lock\n");
	printf("tile-gap = %d\ndefault-floating = %s\nfocus-follows-pointer = %s\npointer-follows-focus = %s\n\n",
	       tiled_margin, default_floating ? "true" : "false", focus_follows_pointer ? "true" : "false",
	       pointer_follows_focus ? "true" : "false");
	for (struct Binddef *b = binds; b->dispatch; b++) {
		char key[128];
		if (xkb_keysym_get_name(b->key, key, sizeof key) < 0)
			continue;
		if (strlen(key) == 1)
			key[0] = g_ascii_toupper(key[0]);
		for (size_t i = 0; i < G_N_ELEMENTS(modifiers); i++)
			if (b->mod & modifiers[i].mask)
				printf("%s+", modifiers[i].name);
		if (b->dispatch == binding_spawn) {
			printf("%s = exec", key);
			for (char **arg = b->arg.v; *arg; arg++) {
				g_autofree char *quoted = g_shell_quote(*arg);
				printf(" %s", quoted);
			}
			puts("");
		} else {
			printf("%s = %s\n", key, b->action);
		}
	}
}

static bool shortcut(char *text, struct Binddef *b) {
	g_auto(GStrv) parts = g_strsplit(text, "+", -1);
	for (int i = 0; parts[i]; i++) {
		char *part = g_strstrip(parts[i]);
		if (!parts[i+1]) {
			b->key = xkb_keysym_from_name(part, XKB_KEYSYM_CASE_INSENSITIVE);
			return b->key != XKB_KEY_NoSymbol;
		}
		int mask = 0;
		for (size_t j = 0; j < G_N_ELEMENTS(modifiers); j++)
			if (!g_ascii_strcasecmp(part, modifiers[j].name))
				mask = modifiers[j].mask;
		if (!mask || (mask & b->mod))
			return false;
		b->mod |= mask;
	}
	return false;
}

static void clear_binding(void *data) {
	struct Binddef *b = data;
	if (b->dispatch == binding_spawn)
		g_strfreev(b->arg.v);
}

static const char *add_binding(GArray *list, char *key, char *action) {
	struct Binddef b = {0};
	if (!shortcut(key, &b))
		return "Unknown key or invalid modifiers";
	for (unsigned i = 0; i < list->len; i++) {
		struct Binddef other = g_array_index(list, struct Binddef, i);
		if (b.key == other.key && b.mod == other.mod)
			return "Duplicate shortcut";
	}
	if (g_str_has_prefix(action, "exec ")) {
		if (!g_shell_parse_argv(action+5, NULL, &b.arg.v, NULL))
			return "Expected a program with valid quoting";
		if (!*b.arg.v[0]) {
			g_strfreev(b.arg.v);
			return "Empty program name";
		}
		b.dispatch = binding_spawn;
	} else {
		for (struct Binddef *def = binds; def->dispatch; def++) {
			if (def->action && !strcmp(def->action, action)) {
				b.action = def->action;
				b.dispatch = def->dispatch;
				b.arg = def->arg;
				break;
			}
		}
		if (!b.dispatch)
			return "Unknown action";
	}
	g_array_append_val(list, b);
	return NULL;
}

// Validate the whole file before replacing any live binding or setting.
bool read_keyconfig(const char *path, bool apply) {
	g_autofree char *text = NULL;
	g_autoptr(GError) error = NULL;
	if (!g_file_get_contents(path, &text, NULL, &error)) {
		fprintf(stderr, "%s\n", error->message);
		return false;
	}
	g_autoptr(GArray) list = g_array_new(TRUE, TRUE, sizeof(struct Binddef));
	g_array_set_clear_func(list, clear_binding);
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	int gap = tiled_margin;
	bool warp = pointer_follows_focus;
	bool floating = default_floating, follows = focus_follows_pointer;
	for (int i = 0; lines[i]; i++) {
		char *key = g_strstrip(lines[i]);
		if (!*key || *key == '#')
			continue;
		char *value = strchr(key, '=');
		if (!value) {
			fprintf(stderr, "Line %d: Expected shortcut = action\n", i+1);
			return false;
		}
		*value++ = 0;
		g_strstrip(key);
		g_strstrip(value);
		const char *problem = NULL;
		if (!strcmp(key, "tile-gap")) {
			guint64 n;
			if (g_ascii_string_to_unsigned(value, 10, 0, 64, &n, NULL))
				gap = n;
			else
				problem = "Tile gap must be between 0 and 64";
		} else if (!strcmp(key, "default-floating") || !strcmp(key, "focus-follows-pointer") ||
		           !strcmp(key, "pointer-follows-focus")) {
			if (strcmp(value, "true") && strcmp(value, "false"))
				problem = "Expected true or false";
			else if (!strcmp(key, "default-floating"))
				floating = !strcmp(value, "true");
			else if (!strcmp(key, "pointer-follows-focus"))
				warp = !strcmp(value, "true");
			else
				follows = !strcmp(value, "true");
		} else {
			problem = add_binding(list, key, value);
		}
		if (problem) {
			fprintf(stderr, "Line %d: %s (%s)\n", i+1, problem, key);
			return false;
		}
	}
	if (!list->len) {
		fprintf(stderr, "Keep at least one shortcut.\n");
		return false;
	}
	if (!apply)
		return true;
	tiled_margin = gap;
	default_floating = floating;
	focus_follows_pointer = follows;
	pointer_follows_focus = warp;
	active_binds = (struct Binddef *)list->data;
	struct Seat *seat;
	wl_list_for_each(seat, &wm.seats, link) {
		remove_xkb_bindings(seat);
		init_xkb_bindings(seat);
	}
	g_clear_pointer(&current, g_array_unref);
	current = g_steal_pointer(&list);
	return true;
}

int watch_keyconfig(void) {
	g_autofree char *dir = g_build_filename(g_get_user_config_dir(), "river", NULL);
	config_path = g_build_filename(dir, CONFIG, NULL);
	g_mkdir_with_parents(dir, 0700);
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd >= 0 && inotify_add_watch(fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO) < 0) {
		close(fd);
		fd = -1;
	}
	if (g_file_test(config_path, G_FILE_TEST_EXISTS))
		read_keyconfig(config_path, true);
	return fd;
}

void reload_keyconfig(int fd) {
	_Alignas(struct inotify_event) char buffer[4096];
	bool changed = false;
	ssize_t n;
	while ((n = read(fd, buffer, sizeof buffer)) > 0) {
		for (char *p = buffer; p < buffer+n;) {
			struct inotify_event *event = (struct inotify_event *)p;
			if (event->len && !strcmp(event->name, CONFIG))
				changed = true;
			p += sizeof *event + event->len;
		}
	}
	if (changed && read_keyconfig(config_path, true))
		river_window_manager_v1_manage_dirty(window_manager_v1);
}
