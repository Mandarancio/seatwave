// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include <cairo.h>
#include <glib.h>
#include <sys/mman.h>
#include <unistd.h>
#include "jrwm.h"
#include "ext-foreign-toplevel-list-v1.h"
#include "ext-image-capture-source-v1.h"
#include "ext-image-copy-capture-v1.h"

static struct ext_foreign_toplevel_image_capture_source_manager_v1 *sources;
static struct ext_image_copy_capture_manager_v1 *capture;
static GList *previews;
static size_t allocated;

// Match by River's unique identifier, never by title or application ID.
// A single capture can serve multiple seats looking at the same card.
struct Preview {
	struct ext_foreign_toplevel_handle_v1 *handle;
	char id[33];
	bool visible, failed;
	struct wl_shm *shm;
	struct ext_image_copy_capture_session_v1 *session;
	struct ext_image_copy_capture_frame_v1 *frame;
	struct wl_buffer *buffer;
	uint32_t width, height, format, transform;
	uint32_t offered_width, offered_height, offered_format;
	size_t bytes;
	void *pixels;
	cairo_surface_t *image;
	int64_t next;
};

static void release_capture(struct Preview *p) {
	if (p->frame)
		ext_image_copy_capture_frame_v1_destroy(p->frame);
	if (p->session)
		ext_image_copy_capture_session_v1_destroy(p->session);
	if (p->buffer) {
		wl_buffer_destroy(p->buffer);
		munmap(p->pixels, p->bytes);
		allocated -= p->bytes;
	}
	p->frame = NULL;
	p->session = NULL;
	p->buffer = NULL;
	p->next = 0;
	g_clear_pointer(&p->image, cairo_surface_destroy);
}

static void stop(struct Preview *p) {
	release_capture(p);
	p->failed = true;
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static void transform(void *data, struct ext_image_copy_capture_frame_v1 *frame, uint32_t value) {
	struct Preview *p = data;
	p->transform = value;
}

static void damage(void *data, struct ext_image_copy_capture_frame_v1 *frame,
                   int32_t x, int32_t y, int32_t width, int32_t height) {}
static void presented(void *data, struct ext_image_copy_capture_frame_v1 *frame,
                      uint32_t high, uint32_t low, uint32_t ns) {}

double preview_scale(int width, int height, int max_width, int max_height) {
	if (width <= 0 || height <= 0 || max_width <= 0 || max_height <= 0)
		return 0;
	return MIN((double)max_width/width, (double)max_height/height);
}

static bool supported(uint32_t value) {
	return value == WL_SHM_FORMAT_ARGB8888 || value == WL_SHM_FORMAT_XRGB8888 ||
	       value == WL_SHM_FORMAT_ABGR8888 || value == WL_SHM_FORMAT_XBGR8888;
}

// Reuse the thumbnail while the capture session's buffer dimensions are fixed.
cairo_surface_t *preview_update(cairo_surface_t *image, void *pixels, int width, int height, uint32_t value) {
	if (!supported(value))
		return NULL;
	// Copy only the card-sized image. River can then write the next frame
	// without racing the overview renderer.
	bool alpha = value == WL_SHM_FORMAT_ARGB8888 || value == WL_SHM_FORMAT_ABGR8888;
	cairo_format_t format = alpha ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24;
	cairo_surface_t *src = cairo_image_surface_create_for_data(pixels, format, width, height, 4*width);
	double scale = MIN(1., preview_scale(width, height, 600, 330));
	if (!image)
		image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, (int)(width*scale)),
		                                      MAX(1, (int)(height*scale)));
	cairo_t *cr = cairo_create(image);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_scale(cr, scale, scale);
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(src);
	// GLES often supplies XBGR. Swap red and blue after downsampling so the
	// full-resolution capture stays read-only and the conversion is bounded.
	if (value == WL_SHM_FORMAT_XBGR8888 || value == WL_SHM_FORMAT_ABGR8888) {
		cairo_surface_flush(image);
		unsigned char *data = cairo_image_surface_get_data(image);
		int stride = cairo_image_surface_get_stride(image);
		int w = cairo_image_surface_get_width(image);
		for (int y = 0; y < cairo_image_surface_get_height(image); y++) {
			uint32_t *row = (uint32_t *)(data + y*stride);
			for (int x = 0; x < w; x++) {
				uint32_t pixel = row[x];
				row[x] = (pixel & 0xff00ff00) | ((pixel & 0xff) << 16) | ((pixel >> 16) & 0xff);
			}
		}
		cairo_surface_mark_dirty(image);
	}
	return image;
}

static void ready(void *data, struct ext_image_copy_capture_frame_v1 *frame) {
	struct Preview *p = data;
	ext_image_copy_capture_frame_v1_destroy(frame);
	p->frame = NULL;
	if (wm.locked || p->transform != WL_OUTPUT_TRANSFORM_NORMAL) {
		stop(p);
		return;
	}
	p->image = preview_update(p->image, p->pixels, p->width, p->height, p->format);
	p->next = g_get_monotonic_time()+200000;
	river_window_manager_v1_manage_dirty(window_manager_v1);
}

static void failed(void *data, struct ext_image_copy_capture_frame_v1 *frame, uint32_t reason) {
	stop(data);
}

static void request_frame(struct Preview *p) {
	static const struct ext_image_copy_capture_frame_v1_listener events = {
		.transform = transform, .damage = damage, .presentation_time = presented,
		.ready = ready, .failed = failed,
	};
	p->next = 0;
	p->frame = ext_image_copy_capture_session_v1_create_frame(p->session);
	ext_image_copy_capture_frame_v1_add_listener(p->frame, &events, p);
	ext_image_copy_capture_frame_v1_attach_buffer(p->frame, p->buffer);
	ext_image_copy_capture_frame_v1_damage_buffer(p->frame, 0, 0, p->width, p->height);
	ext_image_copy_capture_frame_v1_capture(p->frame);
}

static void size(void *data, struct ext_image_copy_capture_session_v1 *session, uint32_t width, uint32_t height) {
	struct Preview *p = data;
	p->offered_width = width;
	p->offered_height = height;
}

static void format(void *data, struct ext_image_copy_capture_session_v1 *session, uint32_t value) {
	struct Preview *p = data;
	if (supported(value))
		p->offered_format = value;
}

static void device(void *data, struct ext_image_copy_capture_session_v1 *session, struct wl_array *id) {}
static void modifiers(void *data, struct ext_image_copy_capture_session_v1 *session,
                      uint32_t format, struct wl_array *mods) {}
static void stopped(void *data, struct ext_image_copy_capture_session_v1 *session) {
	stop(data);
}

static void constraints(void *data, struct ext_image_copy_capture_session_v1 *session) {
	struct Preview *p = data;
	if (p->buffer) {
		// New constraints after a client resize. Restart on the next render.
		release_capture(p);
		river_window_manager_v1_manage_dirty(window_manager_v1);
		return;
	}
	// Keep the previous frame dimensions valid until the new batch is complete.
	p->width = p->offered_width;
	p->height = p->offered_height;
	p->format = p->offered_format;
	if (!p->width || !p->height || p->width > 16384 || p->height > 16384 ||
	    p->format == UINT32_MAX || 4ULL*p->width*p->height + allocated > 128*1024*1024) {
		stop(p);
		return;
	}
	p->bytes = 4*p->width*p->height;
	int fd = memfd_create("jrwm-overview", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, p->bytes) < 0) {
		if (fd >= 0)
			close(fd);
		stop(p);
		return;
	}
	p->pixels = mmap(NULL, p->bytes, PROT_READ, MAP_SHARED, fd, 0);
	if (p->pixels == MAP_FAILED) {
		close(fd);
		stop(p);
		return;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(p->shm, fd, p->bytes);
	close(fd);
	p->buffer = wl_shm_pool_create_buffer(pool, 0, p->width, p->height, 4*p->width, p->format);
	wl_shm_pool_destroy(pool);
	allocated += p->bytes;
	request_frame(p);
}

cairo_surface_t *preview_get(const char *id, struct wl_shm *shm) {
	static const struct ext_image_copy_capture_session_v1_listener events = {
		.buffer_size = size, .shm_format = format, .dmabuf_device = device,
		.dmabuf_format = modifiers, .done = constraints, .stopped = stopped,
	};
	if (wm.locked || !*id || !capture || !sources || !shm)
		return NULL;
	for (GList *link = previews; link; link = link->next) {
		struct Preview *p = link->data;
		if (strcmp(p->id, id))
			continue;
		p->visible = true;
		if (!p->session && !p->failed) {
			p->shm = shm;
			p->offered_format = UINT32_MAX;
			struct ext_image_capture_source_v1 *source =
			    ext_foreign_toplevel_image_capture_source_manager_v1_create_source(sources, p->handle);
			p->session = ext_image_copy_capture_manager_v1_create_session(capture, source, 0);
			ext_image_capture_source_v1_destroy(source);
			ext_image_copy_capture_session_v1_add_listener(p->session, &events, p);
		}
		return p->image;
	}
	return NULL;
}

// Sweep after all seats render, including page changes, filtering and lock.
void preview_end(void) {
	for (GList *link = previews; link; link = link->next) {
		struct Preview *p = link->data;
		if (!p->visible || wm.locked) {
			release_capture(p);
			p->failed = false;
		}
		p->visible = false;
	}
}

int preview_timeout(int timeout) {
	int64_t now = g_get_monotonic_time();
	for (GList *link = previews; link; link = link->next) {
		struct Preview *p = link->data;
		if (p->next) {
			int ms = MAX(0, (p->next-now+999)/1000);
			timeout = timeout < 0 ? ms : MIN(ms, timeout);
		}
	}
	return timeout;
}

void preview_tick(void) {
	int64_t now = g_get_monotonic_time();
	for (GList *link = previews; link; link = link->next) {
		struct Preview *p = link->data;
		if (p->next && p->next <= now && !wm.locked)
			request_frame(p);
	}
}

static void closed(void *data, struct ext_foreign_toplevel_handle_v1 *handle) {
	struct Preview *p = data;
	release_capture(p);
	previews = g_list_remove(previews, p);
	ext_foreign_toplevel_handle_v1_destroy(handle);
	g_free(p);
}

static void identifier(void *data, struct ext_foreign_toplevel_handle_v1 *handle, const char *id) {
	struct Preview *p = data;
	g_strlcpy(p->id, id, sizeof p->id);
	if (window_manager_v1)
		river_window_manager_v1_manage_dirty(window_manager_v1);
}

static void done(void *data, struct ext_foreign_toplevel_handle_v1 *handle) {}
static void ignore(void *data, struct ext_foreign_toplevel_handle_v1 *handle, const char *text) {}

static void toplevel(void *data, struct ext_foreign_toplevel_list_v1 *list,
                     struct ext_foreign_toplevel_handle_v1 *handle) {
	static const struct ext_foreign_toplevel_handle_v1_listener events = {
		.closed = closed, .done = done, .title = ignore, .app_id = ignore, .identifier = identifier,
	};
	struct Preview *p = g_new0(struct Preview, 1);
	p->handle = handle;
	previews = g_list_prepend(previews, p);
	ext_foreign_toplevel_handle_v1_add_listener(handle, &events, p);
}

static void finished(void *data, struct ext_foreign_toplevel_list_v1 *list) {
	ext_foreign_toplevel_list_v1_destroy(list);
}

void preview_global(struct wl_registry *registry, uint32_t id, const char *name) {
	static const struct ext_foreign_toplevel_list_v1_listener events = {
		.toplevel = toplevel, .finished = finished,
	};
	if (!strcmp(name, ext_foreign_toplevel_list_v1_interface.name)) {
		struct ext_foreign_toplevel_list_v1 *list = wl_registry_bind(registry, id, &ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(list, &events, NULL);
	} else if (!strcmp(name, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name))
		sources = wl_registry_bind(registry, id, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
	else if (!strcmp(name, ext_image_copy_capture_manager_v1_interface.name))
		capture = wl_registry_bind(registry, id, &ext_image_copy_capture_manager_v1_interface, 1);
}
