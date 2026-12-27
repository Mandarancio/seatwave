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
	app_free(app);
}
