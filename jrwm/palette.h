// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <glib.h>
#include <json-c/json.h>
#include "jrwm.h"
#include "catalog.h"

enum ResultKind {
	RESULT_WINDOW,
	RESULT_APP,
	RESULT_SETTING,
	RESULT_ACTION,
	RESULT_FILE,
	RESULT_NUMBER,
	RESULT_SAVE,
	RESULT_LOAD,
	RESULT_REOPEN,
	RESULT_SEND,
	RESULT_FOLLOW
};

struct Result {
	enum ResultKind kind;
	char *name, *value, *key, *detail;
	int score;
	uint64_t id;
};

struct Palette {
	GPtrArray *rows, *files, *activities;
	struct Result *confirm;
	char built[128], message[128];
	bool ready;
};

int fuzzy_rank(const char *, const char *);
bool calculate(const char *, double *);
struct Palette *palette_new(void);
void palette_free(struct Palette *);
void palette_update(struct Palette *, struct Seat *, GPtrArray *);
bool palette_run(struct Seat *, struct Result *, GPtrArray *);
const char *result_type(enum ResultKind);

GPtrArray *activities(void);
bool activity_save(const char *);
bool activity_load(struct Seat *, json_object *, GPtrArray *);
struct App *desktop_for(GPtrArray *, const char *);
void start_app(struct Seat *, struct App *);
