// SPDX-License-Identifier: GPL-3.0-or-later
#include "catalog.h"

// Prefer specific freedesktop categories to generic Utility/System tags.
enum Category app_category(const char *categories) {
	static const struct { const char *tag; enum Category category; } tags[] = {
		{"Development", DEVELOPMENT}, {"Game", GAMES}, {"Graphics", GRAPHICS},
		{"AudioVideo", MEDIA}, {"Audio", MEDIA}, {"Video", MEDIA},
		{"Office", OFFICE}, {"Network", INTERNET}, {"Education", EDUCATION},
		{"Science", EDUCATION}, {"Settings", SYSTEM_TOOLS}, {"System", SYSTEM_TOOLS},
		{"Utility", UTILITIES}
	};
	g_auto(GStrv) fields = g_strsplit(categories ? categories : "", ";", -1);
	for (size_t i = 0; i < G_N_ELEMENTS(tags); i++)
		if (g_strv_contains((const char *const *)fields, tags[i].tag))
			return tags[i].category;
	return OTHER;
}

struct App *app_new(GAppInfo *info) {
	struct App *app = g_new0(struct App, 1);
	GDesktopAppInfo *desktop = G_DESKTOP_APP_INFO(info);
	app->info = g_object_ref(info);
	app->category = app_category(g_desktop_app_info_get_categories(desktop));
	app->name = g_utf8_casefold(g_app_info_get_display_name(info), -1);
	const char *const *keywords = g_desktop_app_info_get_keywords(desktop);
	g_autofree char *words = keywords ? g_strjoinv(" ", (char **)keywords) : NULL;
	const char *generic = g_desktop_app_info_get_generic_name(desktop);
	const char *exec = g_app_info_get_executable(info);
	g_autofree char *binary = exec ? g_path_get_basename(exec) : NULL;
	g_autofree char *text = g_strjoin(" ", app->name, generic ? generic : "",
	                                  words ? words : "", binary ? binary : "", NULL);
	app->terms = g_utf8_casefold(text, -1);
	return app;
}

void app_free(void *data) {
	struct App *app = data;
	g_object_unref(app->info);
	g_free(app->name);
	g_free(app->terms);
	g_free(app);
}

// Lower ranks appear first, retaining alphabetical order within each rank.
int app_rank(const struct App *app, const char *query) {
	if (g_str_has_prefix(app->name, query))
		return 0;
	if (strstr(app->name, query))
		return 1;
	return strstr(app->terms, query) ? 2 : -1;
}
