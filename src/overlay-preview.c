/* A picture of the selected buffer beside the list: one window captured with
 * ext-image-copy-capture (toplevel source), scaled down once, refreshed with
 * the clock while the overlay is open. Nothing runs while it's hidden. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "overlay.h"

/* Toplevel list: identifier -> handle, so a buffer (list's 5th field) can be captured */

static void tl_closed(void *data, struct ext_foreign_toplevel_handle_v1 *handle) {
	struct overlay *o = data;
	for (size_t i = 0; i < o->n_toplevels; i++) {
		if (o->toplevels[i].handle == handle) {
			if (o->pv_handle == handle) {
				preview_stop(o);
			}
			ext_foreign_toplevel_handle_v1_destroy(handle);
			o->toplevels[i] = o->toplevels[--o->n_toplevels];
			return;
		}
	}
}

static void tl_done(void *data, struct ext_foreign_toplevel_handle_v1 *handle) {
}

static void tl_title(void *data, struct ext_foreign_toplevel_handle_v1 *handle, const char *t) {
}

static void tl_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *handle, const char *a) {
}

static void tl_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *handle,
		const char *identifier) {
	struct overlay *o = data;
	for (size_t i = 0; i < o->n_toplevels; i++) {
		if (o->toplevels[i].handle == handle) {
			snprintf(o->toplevels[i].identifier, sizeof(o->toplevels[i].identifier),
				"%s", identifier);
		}
	}
}

static const struct ext_foreign_toplevel_handle_v1_listener tl_listener = {
	.closed = tl_closed,
	.done = tl_done,
	.title = tl_title,
	.app_id = tl_app_id,
	.identifier = tl_identifier,
};

static void list_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *list,
		struct ext_foreign_toplevel_handle_v1 *handle) {
	struct overlay *o = data;
	o->toplevels = realloc(o->toplevels, (o->n_toplevels + 1) * sizeof(*o->toplevels));
	o->toplevels[o->n_toplevels++] = (struct ov_toplevel){ .handle = handle };
	ext_foreign_toplevel_handle_v1_add_listener(handle, &tl_listener, o);
}

static void list_finished(void *data, struct ext_foreign_toplevel_list_v1 *list) {
}

static const struct ext_foreign_toplevel_list_v1_listener list_listener = {
	.toplevel = list_toplevel,
	.finished = list_finished,
};

void preview_init(struct overlay *o) {
	if (o->toplevel_list) {
		ext_foreign_toplevel_list_v1_add_listener(o->toplevel_list, &list_listener, o);
	}
}

/* Capture */

static void pv_buffer_free(struct overlay *o) {
	if (o->pv_buffer) {
		wl_buffer_destroy(o->pv_buffer);
		munmap(o->pv_data, o->pv_size);
		o->pv_buffer = NULL;
		o->pv_data = NULL;
	}
}

static void frame_free(struct overlay *o) {
	if (o->pv_frame) {
		ext_image_copy_capture_frame_v1_destroy(o->pv_frame);
		o->pv_frame = NULL;
	}
}

/* The capture is the window's full size: keep a copy scaled to fit the box */
static void frame_keep(struct overlay *o) {
	int w = o->pv_w, h = o->pv_h;
	double s = (double)PREVIEW_MAX_W / w < (double)PREVIEW_MAX_H / h ?
		(double)PREVIEW_MAX_W / w : (double)PREVIEW_MAX_H / h;
	s = s > 1 ? 1 : s;
	int scale = o->scale > 0 ? o->scale : 1;
	int tw = w * s * scale, th = h * s * scale;
	if (tw < 1 || th < 1) {
		return;
	}
	cairo_format_t fmt = o->pv_format == WL_SHM_FORMAT_ARGB8888 ?
		CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24;
	cairo_surface_t *src = cairo_image_surface_create_for_data(o->pv_data, fmt, w, h, w * 4);
	cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tw, th);
	cairo_t *cr = cairo_create(dst);
	cairo_scale(cr, (double)tw / w, (double)th / h);
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(src);
	if (o->preview) {
		cairo_surface_destroy(o->preview);
	}
	o->preview = dst;
	o->preview_scale = scale;
	snprintf(o->preview_ident, sizeof(o->preview_ident), "%s", o->pv_ident);
}

static void f_transform(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t t) {
}

static void f_damage(void *data, struct ext_image_copy_capture_frame_v1 *f,
		int32_t x, int32_t y, int32_t w, int32_t h) {
}

static void f_presentation_time(void *data, struct ext_image_copy_capture_frame_v1 *f,
		uint32_t hi, uint32_t lo, uint32_t ns) {
}

static void f_ready(void *data, struct ext_image_copy_capture_frame_v1 *f) {
	struct overlay *o = data;
	frame_free(o);
	frame_keep(o);
	render(o);
}

static void f_failed(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason) {
	struct overlay *o = data;
	frame_free(o); /* new constraints come with a new done; capture then */
}

static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
	.transform = f_transform,
	.damage = f_damage,
	.presentation_time = f_presentation_time,
	.ready = f_ready,
	.failed = f_failed,
};

static void capture_frame(struct overlay *o) {
	if (!o->pv_session || o->pv_frame || !o->pv_ready || o->pv_w <= 0 || o->pv_h <= 0 ||
			o->pv_format == UINT32_MAX) {
		return;
	}
	size_t size = (size_t)o->pv_w * o->pv_h * 4;
	if (!o->pv_buffer || o->pv_size != size) {
		pv_buffer_free(o);
		int fd = memfd_create("akasha-preview", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, size) < 0) {
			if (fd >= 0) {
				close(fd);
			}
			return;
		}
		void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (data == MAP_FAILED) {
			close(fd);
			return;
		}
		struct wl_shm_pool *pool = wl_shm_create_pool(o->shm, fd, size);
		o->pv_buffer = wl_shm_pool_create_buffer(pool, 0, o->pv_w, o->pv_h, o->pv_w * 4,
			o->pv_format);
		wl_shm_pool_destroy(pool);
		close(fd);
		o->pv_data = data;
		o->pv_size = size;
	}
	o->pv_frame = ext_image_copy_capture_session_v1_create_frame(o->pv_session);
	ext_image_copy_capture_frame_v1_add_listener(o->pv_frame, &frame_listener, o);
	ext_image_copy_capture_frame_v1_attach_buffer(o->pv_frame, o->pv_buffer);
	ext_image_copy_capture_frame_v1_damage_buffer(o->pv_frame, 0, 0, o->pv_w, o->pv_h);
	ext_image_copy_capture_frame_v1_capture(o->pv_frame);
}

static void s_buffer_size(void *data, struct ext_image_copy_capture_session_v1 *s,
		uint32_t w, uint32_t h) {
	struct overlay *o = data;
	o->pv_w = w > 16384 ? 0 : w;
	o->pv_h = h > 16384 ? 0 : h;
	o->pv_format = UINT32_MAX;
	o->pv_ready = false;
}

static void s_shm_format(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t f) {
	struct overlay *o = data;
	if (f == WL_SHM_FORMAT_ARGB8888 ||
			(f == WL_SHM_FORMAT_XRGB8888 && o->pv_format == UINT32_MAX)) {
		o->pv_format = f;
	}
}

static void s_dmabuf_device(void *data, struct ext_image_copy_capture_session_v1 *s,
		struct wl_array *dev) {
}

static void s_dmabuf_format(void *data, struct ext_image_copy_capture_session_v1 *s,
		uint32_t f, struct wl_array *mods) {
}

static void s_done(void *data, struct ext_image_copy_capture_session_v1 *s) {
	struct overlay *o = data;
	o->pv_ready = true;
	capture_frame(o);
}

static void s_stopped(void *data, struct ext_image_copy_capture_session_v1 *s) {
	preview_stop(data); /* the window went */
}

static const struct ext_image_copy_capture_session_v1_listener session_listener = {
	.buffer_size = s_buffer_size,
	.shm_format = s_shm_format,
	.dmabuf_device = s_dmabuf_device,
	.dmabuf_format = s_dmabuf_format,
	.done = s_done,
	.stopped = s_stopped,
};

void preview_stop(struct overlay *o) {
	frame_free(o);
	if (o->pv_session) {
		ext_image_copy_capture_session_v1_destroy(o->pv_session);
		o->pv_session = NULL;
	}
	if (o->pv_source) {
		ext_image_capture_source_v1_destroy(o->pv_source);
		o->pv_source = NULL;
	}
	pv_buffer_free(o);
	o->pv_handle = NULL;
	o->pv_ident[0] = '\0';
	o->pv_ready = false;
}

/* Called before drawing: capture the window with this identifier ("" none) */
void preview_want(struct overlay *o, const char *identifier) {
	if (strcmp(identifier, o->pv_ident) == 0 && (o->pv_session || !*identifier)) {
		return;
	}
	preview_stop(o);
	if (strcmp(identifier, o->preview_ident) != 0 && o->preview) {
		cairo_surface_destroy(o->preview); /* never show another window's picture */
		o->preview = NULL;
		o->preview_ident[0] = '\0';
	}
	if (!*identifier || !o->source_mgr || !o->copy_mgr) {
		return;
	}
	for (size_t i = 0; i < o->n_toplevels; i++) {
		if (strcmp(o->toplevels[i].identifier, identifier) == 0) {
			o->pv_handle = o->toplevels[i].handle;
			break;
		}
	}
	if (!o->pv_handle) {
		return;
	}
	snprintf(o->pv_ident, sizeof(o->pv_ident), "%s", identifier);
	o->pv_source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(
		o->source_mgr, o->pv_handle);
	o->pv_session = ext_image_copy_capture_manager_v1_create_session(o->copy_mgr,
		o->pv_source, 0);
	ext_image_copy_capture_session_v1_add_listener(o->pv_session, &session_listener, o);
}

/* The clock tick: a fresh picture of the same window */
void preview_refresh(struct overlay *o) {
	capture_frame(o);
}

/* Overlay hidden: nothing kept, nothing running */
void preview_clear(struct overlay *o) {
	preview_stop(o);
	if (o->preview) {
		cairo_surface_destroy(o->preview);
		o->preview = NULL;
	}
	o->preview_ident[0] = '\0';
}

void preview_finish(struct overlay *o) {
	preview_clear(o);
	for (size_t i = 0; i < o->n_toplevels; i++) {
		ext_foreign_toplevel_handle_v1_destroy(o->toplevels[i].handle);
	}
	free(o->toplevels);
	o->toplevels = NULL;
	o->n_toplevels = 0;
}
