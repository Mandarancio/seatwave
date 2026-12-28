// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <gio/gdesktopappinfo.h>

enum Category {
	ALL_APPS, INTERNET, OFFICE, GRAPHICS, MEDIA, GAMES, DEVELOPMENT,
	EDUCATION, SYSTEM_TOOLS, UTILITIES, OTHER, CATEGORY_COUNT
};

struct App {
	GAppInfo *info;
	enum Category category;
	char *name, *terms;
};

enum Category app_category(const char *categories);
struct App *app_new(GAppInfo *info);
void app_free(void *data);
int app_rank(const struct App *app, const char *query);
GArray *app_matches(GPtrArray *apps, enum Category category, const char *query);
