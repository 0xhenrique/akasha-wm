/*
 * akasha-test-capture [APP_ID]: lists toplevels (ext-foreign-toplevel-list) as
 * "toplevel APP_ID IDENTIFIER TITLE", then, given APP_ID, captures that window
 * (ext-image-copy-capture with a toplevel source) and prints
 * "captured W H AARRGGBB" with the pixel at its centre, or "failed REASON".
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"

struct toplevel {
	struct ext_foreign_toplevel_handle_v1 *handle;
	char app_id[128], identifier[128], title[128];
	bool done;
};

static struct wl_shm *shm;
static struct ext_foreign_toplevel_list_v1 *list;
static struct ext_foreign_toplevel_image_capture_source_manager_v1 *source_mgr;
static struct ext_image_copy_capture_manager_v1 *copy_mgr;
static struct toplevel toplevels[32];
static int n_toplevels;

static int width, height;
static uint32_t format = UINT32_MAX;
static bool session_done, stopped, frame_ready, frame_failed;
static uint32_t fail_reason;

static void tl_closed(void *d, struct ext_foreign_toplevel_handle_v1 *h) {
}

static void tl_done(void *d, struct ext_foreign_toplevel_handle_v1 *h) {
	((struct toplevel *)d)->done = true;
}

static void tl_title(void *d, struct ext_foreign_toplevel_handle_v1 *h, const char *s) {
	snprintf(((struct toplevel *)d)->title, 128, "%s", s);
}

static void tl_app_id(void *d, struct ext_foreign_toplevel_handle_v1 *h, const char *s) {
	snprintf(((struct toplevel *)d)->app_id, 128, "%s", s);
}

static void tl_identifier(void *d, struct ext_foreign_toplevel_handle_v1 *h, const char *s) {
	snprintf(((struct toplevel *)d)->identifier, 128, "%s", s);
}

static const struct ext_foreign_toplevel_handle_v1_listener tl_listener = {
	tl_closed, tl_done, tl_title, tl_app_id, tl_identifier,
};

static void list_toplevel(void *d, struct ext_foreign_toplevel_list_v1 *l,
		struct ext_foreign_toplevel_handle_v1 *h) {
	if (n_toplevels == 32) {
		return;
	}
	struct toplevel *t = &toplevels[n_toplevels++];
	t->handle = h;
	ext_foreign_toplevel_handle_v1_add_listener(h, &tl_listener, t);
}

static void list_finished(void *d, struct ext_foreign_toplevel_list_v1 *l) {
}

static const struct ext_foreign_toplevel_list_v1_listener list_listener = {
	list_toplevel, list_finished,
};

static void s_buffer_size(void *d, struct ext_image_copy_capture_session_v1 *s,
		uint32_t w, uint32_t h) {
	width = w;
	height = h;
}

static void s_shm_format(void *d, struct ext_image_copy_capture_session_v1 *s, uint32_t f) {
	if (format == UINT32_MAX && (f == WL_SHM_FORMAT_ARGB8888 || f == WL_SHM_FORMAT_XRGB8888)) {
		format = f;
	}
}

static void s_dmabuf_device(void *d, struct ext_image_copy_capture_session_v1 *s,
		struct wl_array *dev) {
}

static void s_dmabuf_format(void *d, struct ext_image_copy_capture_session_v1 *s,
		uint32_t f, struct wl_array *mods) {
}

static void s_done(void *d, struct ext_image_copy_capture_session_v1 *s) {
	session_done = true;
}

static void s_stopped(void *d, struct ext_image_copy_capture_session_v1 *s) {
	stopped = true;
}

static const struct ext_image_copy_capture_session_v1_listener session_listener = {
	s_buffer_size, s_shm_format, s_dmabuf_device, s_dmabuf_format, s_done, s_stopped,
};

static void f_transform(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t t) {
}

static void f_damage(void *d, struct ext_image_copy_capture_frame_v1 *f,
		int32_t x, int32_t y, int32_t w, int32_t h) {
}

static void f_presentation_time(void *d, struct ext_image_copy_capture_frame_v1 *f,
		uint32_t hi, uint32_t lo, uint32_t ns) {
}

static void f_ready(void *d, struct ext_image_copy_capture_frame_v1 *f) {
	frame_ready = true;
}

static void f_failed(void *d, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason) {
	frame_failed = true;
	fail_reason = reason;
}

static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
	f_transform, f_damage, f_presentation_time, f_ready, f_failed,
};

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, ext_foreign_toplevel_list_v1_interface.name) == 0) {
		list = wl_registry_bind(r, name, &ext_foreign_toplevel_list_v1_interface, 1);
	} else if (strcmp(iface,
			ext_foreign_toplevel_image_capture_source_manager_v1_interface.name) == 0) {
		source_mgr = wl_registry_bind(r, name,
			&ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
	} else if (strcmp(iface, ext_image_copy_capture_manager_v1_interface.name) == 0) {
		copy_mgr = wl_registry_bind(r, name, &ext_image_copy_capture_manager_v1_interface, 1);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

static int capture(struct wl_display *display, struct toplevel *t) {
	struct ext_image_capture_source_v1 *source =
		ext_foreign_toplevel_image_capture_source_manager_v1_create_source(source_mgr, t->handle);
	struct ext_image_copy_capture_session_v1 *session =
		ext_image_copy_capture_manager_v1_create_session(copy_mgr, source, 0);
	ext_image_copy_capture_session_v1_add_listener(session, &session_listener, NULL);
	while (!session_done && !stopped && wl_display_dispatch(display) >= 0) {
	}
	if (stopped || width <= 0 || height <= 0 || format == UINT32_MAX) {
		printf("failed session (stopped %d, %dx%d)\n", stopped, width, height);
		return 1;
	}
	int stride = width * 4, size = stride * height;
	int fd = memfd_create("capture", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) {
		return 1;
	}
	uint32_t *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride, format);
	wl_shm_pool_destroy(pool);
	close(fd);

	struct ext_image_copy_capture_frame_v1 *frame =
		ext_image_copy_capture_session_v1_create_frame(session);
	ext_image_copy_capture_frame_v1_add_listener(frame, &frame_listener, NULL);
	ext_image_copy_capture_frame_v1_attach_buffer(frame, buffer);
	ext_image_copy_capture_frame_v1_damage_buffer(frame, 0, 0, width, height);
	ext_image_copy_capture_frame_v1_capture(frame);
	while (!frame_ready && !frame_failed && wl_display_dispatch(display) >= 0) {
	}
	if (frame_failed) {
		printf("failed frame %u\n", fail_reason);
		return 1;
	}
	uint32_t px = data[(height / 2) * width + width / 2];
	if (format == WL_SHM_FORMAT_XRGB8888) {
		px |= 0xff000000;
	}
	printf("captured %d %d %08x\n", width, height, px);
	ext_image_copy_capture_frame_v1_destroy(frame);
	ext_image_copy_capture_session_v1_destroy(session);
	ext_image_capture_source_v1_destroy(source);
	wl_buffer_destroy(buffer);
	munmap(data, size);
	return 0;
}

int main(int argc, char *argv[]) {
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!shm || !list || !source_mgr || !copy_mgr) {
		printf("failed globals\n");
		return 1;
	}
	ext_foreign_toplevel_list_v1_add_listener(list, &list_listener, NULL);
	wl_display_roundtrip(display);
	wl_display_roundtrip(display);
	struct toplevel *target = NULL;
	for (int i = 0; i < n_toplevels; i++) {
		struct toplevel *t = &toplevels[i];
		printf("toplevel %s %s %s\n", t->app_id, t->identifier, t->title);
		if (argc > 1 && strcmp(t->app_id, argv[1]) == 0 && !target) {
			target = t;
		}
	}
	int ret = 0;
	if (argc > 1) {
		ret = target ? capture(display, target) : (printf("failed no %s\n", argv[1]), 1);
	}
	fflush(stdout);
	for (int i = 0; i < n_toplevels; i++) {
		ext_foreign_toplevel_handle_v1_destroy(toplevels[i].handle);
	}
	ext_foreign_toplevel_list_v1_destroy(list);
	ext_foreign_toplevel_image_capture_source_manager_v1_destroy(source_mgr);
	ext_image_copy_capture_manager_v1_destroy(copy_mgr);
	wl_shm_destroy(shm);
	wl_registry_destroy(registry);
	wl_display_disconnect(display);
	return ret;
}
