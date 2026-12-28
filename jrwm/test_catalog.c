// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include "catalog.h"

int main(void) {
	assert(app_category("Utility;Network;") == INTERNET);
	assert(app_category("AudioVideo;Player;") == MEDIA);
	assert(app_category("X-Game;") == OTHER);
	assert(app_category(NULL) == OTHER);

	g_autoptr(GKeyFile) entry = g_key_file_new();
	g_key_file_load_from_data(entry, "[Desktop Entry]\nType=Application\nName=Édit Text\n"
	                          "Keywords=writing;notes;\nGenericName=Editor\n"
	                          "Categories=Utility;\nExec=/bin/true\n", -1, 0, NULL);
	g_autoptr(GDesktopAppInfo) info = g_desktop_app_info_new_from_keyfile(entry);
	assert(info);
	struct App *app = app_new(G_APP_INFO(info));
	assert(app->category == UTILITIES);
	assert(app_rank(app, "") == 0);
	assert(app_rank(app, "édi") == 0);
	assert(app_rank(app, "text") == 1);
	assert(app_rank(app, "notes") == 2);
	assert(app_rank(app, "editor") == 2);
	assert(app_rank(app, "true") == 2);
	assert(app_rank(app, "unrelated") == -1);
	struct App partial = {.name = "my text", .terms = "", .category = OFFICE};
	struct App prefix = {.name = "text editor", .terms = "", .category = OFFICE};
	g_autoptr(GPtrArray) apps = g_ptr_array_new();
	g_ptr_array_add(apps, app);
	g_ptr_array_add(apps, &partial);
	g_ptr_array_add(apps, &prefix);
	g_autoptr(GArray) results = app_matches(apps, ALL_APPS, " TeXT ");
	assert(results->len == 3 && g_array_index(results, int, 0) == 2);
	assert(g_array_index(results, int, 1) == 0 && g_array_index(results, int, 2) == 1);
	g_autoptr(GArray) filtered = app_matches(apps, UTILITIES, "notes");
	assert(filtered->len == 1 && g_array_index(filtered, int, 0) == 0);
	app_free(app);
}
