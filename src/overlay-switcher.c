/*
 * The MOD+Tab popup: a small box in the middle of the screen listing the
 * buffers, most recently used first, with akasha's selection highlighted.
 * akasha decides everything (switcher.c) and keeps the keyboard; this only
 * draws what the `switcher NAME` events say, until `switcher-end`.
 */
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "overlay.h"

#define SW_ROWS_MAX 10
/* they grow with the font (overlay font ... SIZE) */
#define SW_ROW_H ((int)lround(52 * theme_scale))
#define SW_PAD 12
#define SW_WIDTH ((int)lround(560 * theme_scale))

static void lines_free(struct overlay *o) {
	for (size_t i = 0; i < o->n_sw; i++) {
		free(o->sw_lines[i]);
	}
	free(o->sw_lines);
	o->sw_lines = NULL;
	o->n_sw = 0;
}

/* field i (0: name, 1: state, 2: title) of a `list` line, into buf */
static const char *field(const char *line, int i, char *buf, size_t size) {
	for (; i > 0 && line; i--) {
		line = strchr(line, '\t');
		line = line ? line + 1 : NULL;
	}
	if (!line) {
		return "";
	}
	snprintf(buf, size, "%.*s", (int)strcspn(line, "\t"), line);
	return buf;
}

static size_t selected_index(struct overlay *o) {
	char name[256];
	for (size_t i = 0; i < o->n_sw; i++) {
		if (strcmp(field(o->sw_lines[i], 0, name, sizeof(name)), o->sw_sel) == 0) {
			return i;
		}
	}
	return 0;
}

static int rows_shown(struct overlay *o) {
	return o->n_sw < SW_ROWS_MAX ? (int)o->n_sw : SW_ROWS_MAX;
}

static void switcher_render(struct overlay *o) {
	if (!o->sw_surface || o->sw_width == 0) {
		return;
	}
	int scale = o->sw_scale > 0 ? o->sw_scale : 1;
	struct buffer *b = get_buffer(o, o->sw_buffers, o->sw_width * scale, o->sw_height * scale);
	if (!b) {
		return;
	}
	cairo_t *cr = cairo_create(b->cairo);
	cairo_scale(cr, scale, scale);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	set_color(cr, color_bg);
	rounded_rect(cr, 0, 0, o->sw_width, o->sw_height, 12);
	cairo_fill(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	size_t sel = selected_index(o);
	int rows = rows_shown(o);
	/* the selection stays in sight, a row of context below it when there's one */
	size_t first = 0;
	if (sel + 2 > (size_t)rows) {
		first = sel + 2 - rows;
		if (first + rows > o->n_sw) {
			first = o->n_sw - rows;
		}
	}
	char trace[1024] = "";
	size_t tlen = 0;
	int y = SW_PAD;
	for (size_t i = first; i < o->n_sw && i < first + rows; i++) {
		char name[256], state[32], title[256];
		field(o->sw_lines[i], 0, name, sizeof(name));
		field(o->sw_lines[i], 1, state, sizeof(state));
		field(o->sw_lines[i], 2, title, sizeof(title));
		/* "new" and "visible" (in another pane) say so; hidden and current don't */
		const char *tag = strcmp(state, "new") == 0 || strcmp(state, "visible") == 0 ? state : NULL;
		char app_id[256];
		field(o->sw_lines[i], 3, app_id, sizeof(app_id));
		draw_buffer_row(cr, name, title, tag, i == sel, SW_PAD, y, o->sw_width - 2 * SW_PAD,
			SW_ROW_H, buffer_icon(o, app_id, ICON_SIZE, scale), ICON_SIZE);
		y += SW_ROW_H;
		if (tlen < sizeof(trace)) {
			tlen += snprintf(trace + tlen, sizeof(trace) - tlen, "%s%s%s%s", tlen ? " " : "",
				i == sel ? "[" : "", name, i == sel ? "]" : "");
		}
	}
	cairo_destroy(cr);
	cairo_surface_flush(b->cairo);
	wl_surface_set_buffer_scale(o->sw_surface, scale);
	wl_surface_attach(o->sw_surface, b->wl, 0, 0);
	wl_surface_damage_buffer(o->sw_surface, 0, 0, b->width, b->height);
	wl_surface_commit(o->sw_surface);
	b->busy = true;
	if (getenv("AKASHA_OVERLAY_TRACE")) {
		fprintf(stderr, "akasha-overlay: switcher: %s\n", trace);
	}
}

static void handle_configure(void *data, struct zwlr_layer_surface_v1 *surface,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct overlay *o = data;
	zwlr_layer_surface_v1_ack_configure(surface, serial);
	o->sw_width = width;
	o->sw_height = height;
	switcher_render(o);
}

static void handle_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
	switcher_hide(data);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = handle_configure,
	.closed = handle_closed,
};

static void handle_enter(void *data, struct wl_surface *surface, struct wl_output *output) {
}

static void handle_leave(void *data, struct wl_surface *surface, struct wl_output *output) {
}

static void handle_preferred_scale(void *data, struct wl_surface *surface, int32_t scale) {
	struct overlay *o = data;
	if (scale != o->sw_scale) {
		o->sw_scale = scale;
		switcher_render(o);
	}
}

static void handle_preferred_transform(void *data, struct wl_surface *surface, uint32_t t) {
}

static const struct wl_surface_listener surface_listener = {
	.enter = handle_enter,
	.leave = handle_leave,
	.preferred_buffer_scale = handle_preferred_scale,
	.preferred_buffer_transform = handle_preferred_transform,
};

/* The size follows the number of buffers; the compositor centres it */
static void switcher_resize(struct overlay *o) {
	int height = rows_shown(o) * SW_ROW_H + 2 * SW_PAD;
	if (o->sw_layer && height == o->sw_height) {
		switcher_render(o);
		return;
	}
	zwlr_layer_surface_v1_set_size(o->sw_layer, SW_WIDTH, height);
	wl_surface_commit(o->sw_surface);
}

/* The buffers again (one opened or closed while it's up) */
void switcher_refresh(struct overlay *o) {
	if (!o->sw_surface) {
		return;
	}
	lines_free(o);
	ipc_request(o, "list", &o->sw_lines, &o->n_sw);
	if (o->n_sw == 0) {
		switcher_hide(o);
		return;
	}
	switcher_resize(o);
}

/* `switcher NAME`: up if it isn't, NAME selected */
void switcher_show(struct overlay *o, const char *selected) {
	snprintf(o->sw_sel, sizeof(o->sw_sel), "%s", selected);
	if (o->sw_surface) {
		switcher_render(o);
		return;
	}
	hide(o); /* the big overlay makes way */
	apps_load(o); /* their icons */
	lines_free(o);
	ipc_request(o, "list", &o->sw_lines, &o->n_sw);
	if (o->n_sw == 0) {
		return;
	}
	o->sw_width = o->sw_height = 0;
	o->sw_surface = wl_compositor_create_surface(o->compositor);
	wl_surface_add_listener(o->sw_surface, &surface_listener, o);
	o->sw_layer = zwlr_layer_shell_v1_get_layer_surface(o->layer_shell, o->sw_surface,
		NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "akasha-switcher");
	zwlr_layer_surface_v1_add_listener(o->sw_layer, &layer_listener, o);
	switcher_resize(o);
}

void switcher_hide(struct overlay *o) {
	if (!o->sw_surface) {
		return;
	}
	zwlr_layer_surface_v1_destroy(o->sw_layer);
	wl_surface_destroy(o->sw_surface);
	o->sw_layer = NULL;
	o->sw_surface = NULL;
	for (size_t i = 0; i < LENGTH(o->sw_buffers); i++) {
		buffer_destroy(&o->sw_buffers[i]);
	}
	lines_free(o);
	if (!o->visible) {
		icons_release();
	}
}
