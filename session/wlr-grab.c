#define _GNU_SOURCE
// wlr-grab [output_name] [out.ppm]
// Captures one frame via wlr-screencopy-unstable-v1 (shm buffer),
// writes PPM to out.ppm (default: stdout after header).
// Prints "W H stride fmt" to stderr.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/mman.h>
#include <wayland-client.h>
#include "wlr-screencopy-unstable-v1-client-protocol.h"

static struct wl_display *display;
static struct wl_shm *shm;
static struct zwlr_screencopy_manager_v1 *manager;
static struct wl_output *outputs[16];
static char out_names[16][64];
static int n_outputs = 0;

static struct zwlr_screencopy_frame_v1 *frame;
static unsigned fw, fh, fstride, ffmt;
static uint32_t *pixels; // byte stride == fstride (verified on wlroots 0.20)
static int done; // 1 = ready, 2 = failed

static void frame_buffer(void *data, struct zwlr_screencopy_frame_v1 *f,
		uint32_t format, uint32_t width, uint32_t height, uint32_t stride) {
	fprintf(stderr, "buffer fmt=%x %ux%u stride=%u\n", format, width, height, stride);
	fw = width; fh = height; fstride = stride; ffmt = format;
}

static void frame_ready(void *data, struct zwlr_screencopy_frame_v1 *f,
		uint32_t hi, uint32_t lo, uint32_t nsec) {
	done = 1;
}

static void frame_failed(void *data, struct zwlr_screencopy_frame_v1 *f) {
	fprintf(stderr, "screencopy failed\n");
	done = 2;
}

static void frame_buffer_done(void *data, struct zwlr_screencopy_frame_v1 *f) {}

static void frame_flags(void *data, struct zwlr_screencopy_frame_v1 *f, uint32_t flags) {}

static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
	.buffer = frame_buffer,
	.flags = frame_flags,
	.ready = frame_ready,
	.failed = frame_failed,
	.buffer_done = frame_buffer_done,
};

// Per-output name, stored by index passed as listener data.
static void output_geometry(void *data, struct wl_output *o,
		int32_t x, int32_t y, int32_t phys_w, int32_t phys_h,
		int32_t subpixel, const char *make, const char *model,
		int32_t transform) {}
static void output_mode(void *data, struct wl_output *o,
		uint32_t flags, int32_t w, int32_t h, int32_t refresh) {}
static void output_done(void *data, struct wl_output *o) {}
static void output_scale(void *data, struct wl_output *o, int32_t factor) {}
static void output_name(void *data, struct wl_output *o, const char *name) {
	int idx = (int)(intptr_t)data;
	if (idx >= 0 && idx < 16)
		snprintf(out_names[idx], 64, "%s", name);
}
static void output_description(void *data, struct wl_output *o, const char *d) {}
static const struct wl_output_listener output_listener = {
	.geometry = output_geometry, .mode = output_mode, .done = output_done,
	.scale = output_scale, .name = output_name, .description = output_description,
};

static void registry_global(void *data, struct wl_registry *reg,
		uint32_t name, const char *interface, uint32_t version) {
	if (strcmp(interface, zwlr_screencopy_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(reg, name,
				&zwlr_screencopy_manager_v1_interface, 1);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_output_interface.name) == 0) {
		if (n_outputs >= 16) return;
		struct wl_output *o = wl_registry_bind(reg, name, &wl_output_interface, 4);
		outputs[n_outputs] = o;
		wl_output_add_listener(o, &output_listener, (void *)(intptr_t)n_outputs);
		n_outputs++;
	}
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {
	.global = registry_global, .global_remove = registry_global_remove,
};

int main(int argc, char **argv) {
	char target_name[64] = "";
	if (argc > 1) snprintf(target_name, sizeof target_name, "%s", argv[1]);
	const char *outpath = (argc > 2) ? argv[2] : NULL;

	display = wl_display_connect(NULL);
	if (!display) { fprintf(stderr, "no display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(display);
	wl_registry_add_listener(reg, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!manager || !shm) { fprintf(stderr, "missing mgr/shm\n"); return 1; }
	// second roundtrip so output_name arrives
	wl_display_roundtrip(display);

	// Select the target: match by name if requested, else first output.
	struct wl_output *target = NULL;
	if (target_name[0]) {
		for (int i = 0; i < n_outputs; i++)
			if (strcmp(out_names[i], target_name) == 0) { target = outputs[i]; break; }
		if (!target) { fprintf(stderr, "output '%s' not found\n", target_name); return 1; }
	} else if (n_outputs > 0) {
		target = outputs[0];
	}
	if (!target) { fprintf(stderr, "no outputs\n"); return 1; }
	frame = zwlr_screencopy_manager_v1_capture_output(manager, 1, target);
	if (!frame) { fprintf(stderr, "capture failed\n"); return 1; }
	zwlr_screencopy_frame_v1_add_listener(frame, &frame_listener, NULL);
	wl_display_roundtrip(display);
	if (!fw) { fprintf(stderr, "no buffer event\n"); return 1; }

	size_t size = (size_t)fstride * fh;
	pixels = calloc(1, size);
	int fd = memfd_create("grab", 0);
	if (ftruncate(fd, size) < 0) { perror("ftruncate"); return 1; }
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) { perror("mmap"); return 1; }
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	// wlroots 0.20 compares the buffer's byte stride against its own
	// shm_stride, so pass the protocol byte stride (verified: 7680 for
	// 1920-wide XBGR8888 works; wl_shm only requires stride >= width).
	struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, fw, fh, fstride,
			WL_SHM_FORMAT_XBGR8888);
	wl_shm_pool_destroy(pool);

	zwlr_screencopy_frame_v1_copy(frame, buf);
	while (!done) {
		if (wl_display_dispatch(display) == -1) { fprintf(stderr, "dispatch err\n"); return 1; }
	}
	if (done == 2) return 1;

	FILE *out = stdout;
	if (outpath) {
		out = fopen(outpath, "wb");
		if (!out) { perror("fopen"); return 1; }
	}
	fprintf(out, "P6\n%u %u\n255\n", fw, fh);
	// Wayland shm formats are little-endian pixel values:
	// XBGR8888 = 0x34323158 -> memory B,G,R,X; XRGB8888 = 0x34325247 -> memory R,G,B,X.
	int swap_rb = (ffmt == 0x34323158);
	for (size_t i = 0; i < size; i += 4) {
		unsigned char px[4];
		memcpy(px, (char*)map + i, 4);
		unsigned char rgb[3];
		if (swap_rb) { rgb[0] = px[2]; rgb[1] = px[1]; rgb[2] = px[0]; }
		else        { rgb[0] = px[0]; rgb[1] = px[1]; rgb[2] = px[2]; }
		fwrite(rgb, 1, 3, out);
	}
	if (outpath) fclose(out);
	fprintf(stderr, "W %u H %u stride %u fmt %x\n", fw, fh, fstride, ffmt);
	wl_buffer_destroy(buf);
	return 0;
}