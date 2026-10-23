#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <pango/pangocairo.h>
#include "overlay.h"

static const char *font_prompt = "Sans 28";
static const char *font_list = "Sans 16";
static const char *font_small = "Sans 11";
static const double color_bg[4] = { 0.05, 0.05, 0.07, 0.94 };
static const double color_fg[4] = { 0.90, 0.90, 0.92, 1.0 };
static const double color_dim[4] = { 0.55, 0.55, 0.60, 1.0 };
static const double color_sel[4] = { 0.22, 0.42, 0.80, 0.90 };
static const double color_panel[4] = { 1.0, 1.0, 1.0, 0.04 };

/* IPC */

static int ipc_connect(const char *path) {
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	if (strlen(path) >= sizeof(addr.sun_path)) {
		return -1;
	}
	strcpy(addr.sun_path, path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		fd = -1;
	}
	return fd;
}

/* Blocking request on a new connection, then data lines go to *lines if given. */
bool ipc_request(struct overlay *o, const char *cmd, char ***lines, size_t *n) {
	int fd = ipc_connect(o->socket_path);
	if (fd < 0) {
		return false;
	}
	FILE *f = fdopen(fd, "r+");
	fprintf(f, "%s\n", cmd);
	fflush(f);
	bool ok = false;
	char line[4096];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = '\0';
		if (strcmp(line, "ok") == 0) {
			ok = true;
			break;
		}
		if (strncmp(line, "error", 5) == 0) {
			fprintf(stderr, "akasha-overlay: %s: %s\n", cmd,
				line[5] == '\t' ? line + 6 : line);
			break;
		}
		if (lines) {
			*lines = realloc(*lines, (*n + 1) * sizeof(char *));
			(*lines)[(*n)++] = strdup(line);
		}
	}
	fclose(f);
	return ok;
}

/* Matching */

static int match_score(const char *name, const char *q) {
	if (!*q) {
		return 0;
	}
	const char *sub = strcasestr(name, q);
	if (sub) {
		return sub - name;
	}
	int score = 1000, last = -1;
	size_t i = 0;
	for (const char *c = q; *c; c++) {
		while (name[i] && tolower((unsigned char)name[i]) != tolower((unsigned char)*c)) {
			i++;
		}
		if (!name[i]) {
			return -1;
		}
		if (last >= 0) {
			score += i - last - 1;
		}
		last = i++;
	}
	return score;
}

static void update_matches(struct overlay *o) {
	/* M-x: the first word names the action, the rest is its argument */
	char word[sizeof(o->query)];
	snprintf(word, sizeof(word), "%.*s", (int)strcspn(o->query, " "), o->query);
	const char *q = o->commands ? word : o->query;
	free(o->matches);
	o->matches = calloc(o->n_names + 1, sizeof(size_t));
	int *scores = calloc(o->n_names + 1, sizeof(int));
	o->n_matches = 0;
	for (size_t i = 0; i < o->n_names; i++) {
		/* Titles match too, ranked after any name match */
		int s = match_score(o->names[i], q);
		int ts = o->titles[i][0] ? match_score(o->titles[i], q) : -1;
		if (s < 0 && ts >= 0) {
			s = 500 + ts;
		}
		if (s < 0) {
			continue;
		}
		/* Insertion sort, stable: ties keep most-recently-used order */
		size_t j = o->n_matches++;
		while (j > 0 && scores[j - 1] > s) {
			o->matches[j] = o->matches[j - 1];
			scores[j] = scores[j - 1];
			j--;
		}
		o->matches[j] = i;
		scores[j] = s;
	}
	free(scores);
	/* With no query, preselect the previous buffer: tap, Enter toggles. */
	o->selected = (!o->query[0] && o->n_matches > 1 && !o->commands) ? 1 : 0;
	apps_match(o);
}

/* The list: buffer matches, app matches, then "Run: query" while typing */
static size_t row_count(struct overlay *o) {
	bool run = o->query[0] && !o->commands && !o->other && !o->renaming;
	return o->n_matches + o->n_app_matches + run;
}

/* ibuffer-style: marks by buffer name, so they survive the list changing */

static long mark_find(struct overlay *o, const char *name) {
	for (size_t i = 0; i < o->n_marks; i++) {
		if (strcmp(o->marks[i], name) == 0) {
			return i;
		}
	}
	return -1;
}

static void mark_drop(struct overlay *o, size_t i) {
	free(o->marks[i]);
	o->marks[i] = o->marks[--o->n_marks];
}

static void marks_clear(struct overlay *o) {
	while (o->n_marks > 0) {
		mark_drop(o, o->n_marks - 1);
	}
	free(o->marks);
	o->marks = NULL;
}

static void mark_toggle(struct overlay *o, const char *name) {
	long i = mark_find(o, name);
	if (i >= 0) {
		mark_drop(o, i);
		return;
	}
	o->marks = realloc(o->marks, (o->n_marks + 1) * sizeof(*o->marks));
	o->marks[o->n_marks++] = strdup(name);
}

/* Buffers that went away lose their marks */
static void marks_prune(struct overlay *o) {
	for (size_t i = o->n_marks; i-- > 0;) {
		bool found = false;
		for (size_t j = 0; j < o->n_names && !found; j++) {
			found = strcmp(o->names[j], o->marks[i]) == 0;
		}
		if (!found) {
			mark_drop(o, i);
		}
	}
}

/* C-k / C-S-k: close (or kill!) the marked buffers, else the selected one */
static void close_buffers(struct overlay *o, bool force) {
	const char *verb = force ? "kill!" : "close";
	char cmd[600];
	if (o->n_marks == 0 && o->n_matches > 0) {
		snprintf(cmd, sizeof(cmd), "%s %s", verb, o->names[o->matches[o->selected]]);
		ipc_request(o, cmd, NULL, NULL);
	}
	for (size_t i = 0; i < o->n_marks; i++) {
		snprintf(cmd, sizeof(cmd), "%s %s", verb, o->marks[i]);
		ipc_request(o, cmd, NULL, NULL);
	}
	marks_clear(o);
}

static void refresh_names(struct overlay *o) {
	for (size_t i = 0; i < o->n_names; i++) {
		free(o->names[i]);
	}
	free(o->names);
	free(o->states);
	o->names = NULL;
	o->n_names = 0;
	ipc_request(o, o->commands ? "actions" : "list", &o->names, &o->n_names);
	free(o->titles);
	free(o->app_ids);
	o->states = calloc(o->n_names + 1, sizeof(char *));
	o->titles = calloc(o->n_names + 1, sizeof(char *));
	o->app_ids = calloc(o->n_names + 1, sizeof(char *));
	for (size_t i = 0; i < o->n_names; i++) {
		/* name<TAB>state<TAB>title<TAB>app id, or for M-x name<TAB>keys */
		o->states[i] = "hidden";
		o->titles[i] = "";
		o->app_ids[i] = "";
		char *tab = strchr(o->names[i], '\t');
		if (tab) {
			*tab = '\0';
			o->states[i] = tab + 1;
			char *tab2 = strchr(tab + 1, '\t');
			if (tab2) {
				*tab2 = '\0';
				o->titles[i] = tab2 + 1;
				char *tab3 = strchr(tab2 + 1, '\t');
				if (tab3) {
					*tab3 = '\0';
					o->app_ids[i] = tab3 + 1;
					tab3 = strchr(tab3 + 1, '\t');
					if (tab3) {
						*tab3 = '\0'; /* later fields */
					}
				}
			}
		}
	}
	if (!o->commands) {
		marks_prune(o);
	}
	update_matches(o);
}

/* Drawing */

static void buffer_destroy(struct buffer *b) {
	if (b->wl) {
		cairo_surface_destroy(b->cairo);
		wl_buffer_destroy(b->wl);
		munmap(b->data, b->size);
	}
	memset(b, 0, sizeof(*b));
}

static void handle_buffer_release(void *data, struct wl_buffer *wl_buffer) {
	struct buffer *b = data;
	b->busy = false;
}

static const struct wl_buffer_listener buffer_listener = {
	.release = handle_buffer_release,
};

static struct buffer *get_buffer(struct overlay *o, struct buffer *buffers, int width, int height) {
	struct buffer *b = NULL;
	for (size_t i = 0; i < 2; i++) {
		if (!buffers[i].busy) {
			b = &buffers[i];
			break;
		}
	}
	if (!b) {
		return NULL;
	}
	if (b->wl && b->width == width && b->height == height) {
		return b;
	}
	buffer_destroy(b);

	int stride = width * 4;
	size_t size = (size_t)stride * height;
	int fd = memfd_create("akasha-overlay", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) {
		if (fd >= 0) {
			close(fd);
		}
		return NULL;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(o->shm, fd, size);
	b->wl = wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->wl, &buffer_listener, b);
	b->data = data;
	b->size = size;
	b->width = width;
	b->height = height;
	b->cairo = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32,
		width, height, stride);
	return b;
}

static void set_color(cairo_t *cr, const double c[4]) {
	cairo_set_source_rgba(cr, c[0], c[1], c[2], c[3]);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
	cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
	cairo_close_path(cr);
}

/* Draws text with its top-left at (x, y), ellipsized to max_w if > 0. */
static void draw_text(cairo_t *cr, const char *font, const char *text,
		const double color[4], double x, double y, int max_w, int *w, int *h) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc = pango_font_description_from_string(font);
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	pango_layout_set_text(layout, text, -1);
	if (max_w > 0) {
		pango_layout_set_width(layout, max_w * PANGO_SCALE);
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	}
	int tw, th;
	pango_layout_get_pixel_size(layout, &tw, &th);
	if (color) {
		set_color(cr, color);
		cairo_move_to(cr, x, y);
		pango_cairo_show_layout(cr, layout);
	}
	g_object_unref(layout);
	if (w) {
		*w = tw;
	}
	if (h) {
		*h = th;
	}
}

static void draw_row(cairo_t *cr, const char *text, const char *tag, bool selected,
		int x, int y, int w, int h) {
	int pad = 14, th, tw = 0;
	if (selected) {
		set_color(cr, color_sel);
		rounded_rect(cr, x, y, w, h, 6);
		cairo_fill(cr);
	}
	if (tag) {
		draw_text(cr, font_small, tag, NULL, 0, 0, 0, &tw, &th);
		draw_text(cr, font_small, tag, selected ? color_fg : color_dim,
			x + w - pad - tw, y + (h - th) / 2, 0, NULL, NULL);
		tw += pad;
	}
	draw_text(cr, font_list, text, NULL, 0, 0, w - 2 * pad - tw, NULL, &th);
	draw_text(cr, font_list, text, color_fg, x + pad, y + (h - th) / 2,
		w - 2 * pad - tw, NULL, NULL);
}

/* Buffer row: name, with the window title below */
static void draw_buffer_row(cairo_t *cr, const char *name, const char *title, const char *tag,
		bool selected, int x, int y, int w, int h) {
	if (!title || !*title) {
		draw_row(cr, name, tag, selected, x, y, w, h);
		return;
	}
	int pad = 14, nh, th, tw = 0;
	if (selected) {
		set_color(cr, color_sel);
		rounded_rect(cr, x, y, w, h, 6);
		cairo_fill(cr);
	}
	if (tag) {
		draw_text(cr, font_small, tag, NULL, 0, 0, 0, &tw, &th);
		draw_text(cr, font_small, tag, selected ? color_fg : color_dim,
			x + w - pad - tw, y + (h - th) / 2, 0, NULL, NULL);
		tw += pad;
	}
	int text_w = w - 2 * pad - tw;
	draw_text(cr, font_list, name, NULL, 0, 0, text_w, NULL, &nh);
	draw_text(cr, font_small, title, NULL, 0, 0, text_w, NULL, &th);
	int top = y + (h - nh - th) / 2;
	draw_text(cr, font_list, name, color_fg, x + pad, top, text_w, NULL, NULL);
	draw_text(cr, font_small, title, selected ? color_fg : color_dim, x + pad, top + nh,
		text_w, NULL, NULL);
}

void render(struct overlay *o) {
	if (!o->visible || o->width == 0) {
		return;
	}
	int scale = o->scale > 0 ? o->scale : 1;
	struct buffer *b = get_buffer(o, o->buffers, o->width * scale, o->height * scale);
	if (!b) {
		return;
	}
	cairo_t *cr = cairo_create(b->cairo);
	cairo_scale(cr, scale, scale);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	set_color(cr, color_bg);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	int w = o->width, h = o->height;
	int margin = 64, gap = 48, row_h = 40, tw, th;
	bool with_shelf = o->n_shelf > 0 || o->dnd_over;
	int shelf_w = with_shelf ? (w - 2 * margin - gap < 760 ? (w - 2 * margin - gap) * 2 / 5 : 380) : 0;
	int col_w = w - 2 * margin - (with_shelf ? shelf_w + gap : 0);
	if (col_w > 820) {
		col_w = 820;
	}
	int total = col_w + (with_shelf ? gap + shelf_w : 0);
	int x0 = (w - total) / 2;
	int sx = x0 + col_w + gap;
	int top = h / 6;
	int y = top;

	/* the status line: slots in config order, left and right */
	char left[2048], right[2048];
	slots_text(o, false, left, sizeof(left));
	slots_text(o, true, right, sizeof(right));
	tw = 0;
	if (right[0]) {
		draw_text(cr, font_list, right, NULL, 0, 0, w - 2 * margin, &tw, &th);
		draw_text(cr, font_list, right, color_dim, w - margin - tw, margin / 2,
			w - 2 * margin, NULL, NULL);
	}
	if (left[0] && w - 2 * margin - (tw ? tw + margin : 0) > 0) {
		draw_text(cr, font_list, left, color_dim, margin, margin / 2,
			w - 2 * margin - (tw ? tw + margin : 0), NULL, NULL);
	}

	if (o->renaming) {
		char label[300];
		snprintf(label, sizeof(label), "Rename %s to", o->rename_target);
		draw_text(cr, font_small, label, color_dim, x0, y - 22, col_w, NULL, NULL);
	}
	if (o->query[0]) {
		draw_text(cr, font_prompt, o->query, color_fg, x0, y, col_w, &tw, &th);
	} else {
		draw_text(cr, font_prompt, o->renaming ? "(automatic name)" :
			o->commands ? "M-x" : o->other ? "Buffer for the other pane…" : "Switch to buffer…",
			color_dim, x0, y, col_w, NULL, &th);
		tw = 0;
	}
	if (o->column == 0) {
		set_color(cr, color_fg);
		cairo_rectangle(cr, x0 + tw + 2, y + 4, 2, th - 8);
		cairo_fill(cr);
	}
	y += th + 12;
	set_color(cr, color_dim);
	cairo_rectangle(cr, x0, y, col_w, 1);
	cairo_fill(cr);
	y += 24;
	int list_top = y;

	int buf_row_h = 52;
	int max_rows = (h - y - margin) / buf_row_h;
	if (max_rows < 1) {
		max_rows = 1;
	}
	o->n_buffer_rects = 0;
	size_t rows = row_count(o);
	if (rows == 0) {
		draw_row(cr, o->commands ? "No such command" : "No buffers. Type a command to run it.",
			NULL, false, x0, y, col_w, row_h);
	}
	size_t first = o->selected >= (size_t)max_rows ? o->selected - max_rows + 1 : 0;
	for (size_t i = first; i < rows && i < first + max_rows; i++) {
		bool sel = i == o->selected && o->column == 0;
		if (i < o->n_matches) {
			size_t idx = o->matches[i];
			const char *tag = o->commands ? (o->states[idx][0] ? o->states[idx] : NULL) :
				strcmp(o->states[idx], "hidden") ? o->states[idx] : NULL;
			char shown[300];
			snprintf(shown, sizeof(shown), "%s%s", !o->commands && mark_find(o, o->names[idx]) >= 0 ?
				"● " : "", o->names[idx]);
			draw_buffer_row(cr, shown, o->titles[idx], tag, sel, x0, y, col_w, buf_row_h);
		} else if (i < o->n_matches + o->n_app_matches) {
			size_t a = o->app_matches[i - o->n_matches];
			draw_buffer_row(cr, o->apps[a].name, o->apps[a].comment,
				app_running(o, a) ? "app, running" : "app", sel, x0, y, col_w, buf_row_h);
		} else {
			char line[300];
			snprintf(line, sizeof(line), "Run: %s", o->query);
			draw_row(cr, line, NULL, sel, x0, y + (buf_row_h - row_h) / 2, col_w, row_h);
		}
		if (o->n_buffer_rects < ROWS_MAX) {
			o->buffer_rects[o->n_buffer_rects++] = (struct rect){ x0, y, col_w, buf_row_h, i };
		}
		y += buf_row_h;
	}

	o->n_shelf_rects = 0;
	o->shelf_panel = o->scroll_track = (struct rect){ 0 };
	if (with_shelf) {
		int sy = top;
		/* the search replaces the title while typing */
		bool searching = o->column == 1 && o->shelf_query[0];
		int qw = 0;
		draw_text(cr, font_prompt, searching ? o->shelf_query : "Shelf",
			searching ? color_fg : color_dim, sx, sy, shelf_w, &qw, &th);
		if (o->column == 1) {
			set_color(cr, color_fg);
			cairo_rectangle(cr, sx + (searching ? qw : 0) + 2, sy + 4, 2, th - 8);
			cairo_fill(cr);
		}
		sy += th + 12;
		set_color(cr, color_dim);
		cairo_rectangle(cr, sx, sy, shelf_w, 1);
		cairo_fill(cr);
		sy = list_top;
		int panel_h = h - sy - margin;
		panel_h = panel_h < row_h ? row_h : panel_h;
		set_color(cr, o->dnd_over ? color_sel : color_panel);
		rounded_rect(cr, sx - 6, sy - 6, shelf_w + 12, panel_h + 12, 10);
		cairo_fill(cr);
		if (o->dnd_over) {
			draw_text(cr, font_list, "Drop to shelve", NULL, 0, 0, 0, &tw, &th);
			draw_text(cr, font_list, "Drop to shelve", color_fg,
				sx + (shelf_w - tw) / 2, sy + panel_h - th - 12, 0, NULL, NULL);
		}
		int shelf_rows = panel_h / row_h - (o->dnd_over ? 1 : 0);
		shelf_rows = shelf_rows < 1 ? 1 : shelf_rows;
		size_t view[SHELF_MAX], n_view = shelf_view(o, view);
		if (n_view == 0 && o->n_shelf > 0) {
			draw_row(cr, "No match", NULL, false, sx, sy, shelf_w, row_h);
		}
		/* the keys keep the selection in sight; the wheel and the bar don't */
		size_t max_top = n_view > (size_t)shelf_rows ? n_view - shelf_rows : 0;
		if (o->shelf_follow) {
			if (o->shelf_sel < o->shelf_top) {
				o->shelf_top = o->shelf_sel;
			} else if (o->shelf_sel >= o->shelf_top + shelf_rows) {
				o->shelf_top = o->shelf_sel - shelf_rows + 1;
			}
		}
		o->shelf_top = o->shelf_top > max_top ? max_top : o->shelf_top;
		o->shelf_rows = shelf_rows;
		o->shelf_panel = (struct rect){ sx - 6, list_top - 6, shelf_w + 12, panel_h + 12, 0 };
		/* a scrollbar when not everything fits */
		bool bar = max_top > 0;
		int row_w = bar ? shelf_w - SCROLLBAR_W - 6 : shelf_w;
		o->scroll_track = (struct rect){ 0 };
		if (bar) {
			int track_h = shelf_rows * row_h;
			int thumb_h = track_h * shelf_rows / (int)n_view;
			thumb_h = thumb_h < 24 ? 24 : thumb_h;
			int thumb_y = list_top + (int)((track_h - thumb_h) * o->shelf_top / max_top);
			int bx = sx + shelf_w - SCROLLBAR_W;
			o->scroll_track = (struct rect){ bx - 4, list_top, SCROLLBAR_W + 8, track_h, 0 };
			o->scroll_thumb = (struct rect){ bx - 4, thumb_y, SCROLLBAR_W + 8, thumb_h, 0 };
			set_color(cr, color_panel);
			rounded_rect(cr, bx, list_top, SCROLLBAR_W, track_h, SCROLLBAR_W / 2.0);
			cairo_fill(cr);
			set_color(cr, o->scroll_drag ? color_fg : color_dim);
			rounded_rect(cr, bx, thumb_y, SCROLLBAR_W, thumb_h, SCROLLBAR_W / 2.0);
			cairo_fill(cr);
		}
		size_t sfirst = o->shelf_top;
		for (size_t i = sfirst; i < n_view && (int)(i - sfirst) < shelf_rows; i++) {
			draw_row(cr, o->shelf[view[i]].label, NULL, o->column == 1 && i == o->shelf_sel,
				sx, sy, row_w, row_h);
			o->shelf_rects[o->n_shelf_rects++] = (struct rect){ sx, sy, row_w, row_h, view[i] };
			sy += row_h;
		}
	}

	cairo_destroy(cr);
	cairo_surface_flush(b->cairo);
	wl_surface_set_buffer_scale(o->surface, scale);
	wl_surface_attach(o->surface, b->wl, 0, 0);
	wl_surface_damage_buffer(o->surface, 0, 0, b->width, b->height);
	wl_surface_commit(o->surface);
	b->busy = true;
}

/* Visibility */

static void handle_layer_configure(void *data, struct zwlr_layer_surface_v1 *surface,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct overlay *o = data;
	zwlr_layer_surface_v1_ack_configure(surface, serial);
	o->width = width;
	o->height = height;
	render(o);
}

static void handle_layer_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
	hide(data);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = handle_layer_configure,
	.closed = handle_layer_closed,
};

static void handle_surface_enter(void *data, struct wl_surface *surface, struct wl_output *output) {
}

static void handle_surface_leave(void *data, struct wl_surface *surface, struct wl_output *output) {
}

static void handle_preferred_scale(void *data, struct wl_surface *surface, int32_t scale) {
	struct overlay *o = data;
	if (scale != o->scale) {
		o->scale = scale;
		render(o);
	}
}

static void handle_preferred_transform(void *data, struct wl_surface *surface, uint32_t t) {
}

static const struct wl_surface_listener surface_listener = {
	.enter = handle_surface_enter,
	.leave = handle_surface_leave,
	.preferred_buffer_scale = handle_preferred_scale,
	.preferred_buffer_transform = handle_preferred_transform,
};

static void clock_arm(struct overlay *o, bool on) {
	struct itimerspec spec = { 0 };
	if (on) {
		/* CPU use is measured between ticks: the first sample has none, so it is
		 * left out until a quick first tick */
		o->status.have_cpu = false;
		slots_refresh(o);
		spec.it_value.tv_nsec = 250 * 1000000L;
		spec.it_interval.tv_sec = 2;
	}
	timerfd_settime(o->clock_fd, 0, &spec, NULL);
}

static void show(struct overlay *o, bool commands, bool other) {
	if (o->visible) {
		return;
	}
	o->query[0] = '\0';
	o->column = 0;
	o->shelf_sel = 0;
	o->shelf_top = 0;
	o->shelf_follow = true;
	o->shelf_query[0] = '\0';
	o->renaming = false;
	o->commands = commands;
	o->other = other;
	marks_clear(o);
	if (!commands) {
		apps_load(o);
	}
	refresh_names(o);
	o->surface = wl_compositor_create_surface(o->compositor);
	wl_surface_add_listener(o->surface, &surface_listener, o);
	o->layer_surface = zwlr_layer_shell_v1_get_layer_surface(o->layer_shell,
		o->surface, NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "akasha-overlay");
	zwlr_layer_surface_v1_set_anchor(o->layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(o->layer_surface, 0, 0);
	zwlr_layer_surface_v1_set_exclusive_zone(o->layer_surface, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(o->layer_surface,
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
	zwlr_layer_surface_v1_add_listener(o->layer_surface, &layer_listener, o);
	wl_surface_commit(o->surface);
	o->visible = true;
	o->width = o->height = 0;
	clock_arm(o, true);
}

static void stop_repeat(struct overlay *o) {
	struct itimerspec off = { 0 };
	timerfd_settime(o->repeat_fd, 0, &off, NULL);
	o->repeat_key = 0;
}

void hide(struct overlay *o) {
	if (!o->visible) {
		return;
	}
	stop_repeat(o);
	marks_clear(o);
	clock_arm(o, false);
	zwlr_layer_surface_v1_destroy(o->layer_surface);
	wl_surface_destroy(o->surface);
	o->layer_surface = NULL;
	o->surface = NULL;
	o->visible = false;
	o->pressed = false;
	o->scroll_drag = false;
	o->dnd_over = false;
	/* don't keep fullscreen buffers while hidden */
	for (size_t i = 0; i < LENGTH(o->buffers); i++) {
		buffer_destroy(&o->buffers[i]);
	}
}


/* which-key: after a moment, a strip at the bottom with the keys that can follow */

#define HINT_DELAY_MS 500
#define HINT_COL_W 300
#define HINT_ROW_H 26
#define HINT_PAD 16

static int hint_height(struct overlay *o, int width) {
	int cols = (width - 2 * HINT_PAD) / HINT_COL_W;
	cols = cols < 1 ? 1 : cols;
	int rows = ((int)o->n_hint + cols - 1) / cols;
	return 2 * HINT_PAD + 28 + rows * HINT_ROW_H;
}

static void hint_render(struct overlay *o) {
	if (!o->hint_layer || o->hint_w == 0) {
		return;
	}
	int scale = o->hint_scale > 0 ? o->hint_scale : 1;
	struct buffer *b = get_buffer(o, o->hint_buffers, o->hint_w * scale, o->hint_h * scale);
	if (!b) {
		return;
	}
	cairo_t *cr = cairo_create(b->cairo);
	cairo_scale(cr, scale, scale);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	set_color(cr, color_bg);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	char title[300];
	/* "Super+x-" when keys can follow, a prompt as it is */
	snprintf(title, sizeof(title), "%s%s", o->hint_prefix, o->n_hint ? "-" : "");
	draw_text(cr, font_small, title, color_dim, HINT_PAD, HINT_PAD, o->hint_w - 2 * HINT_PAD,
		NULL, NULL);
	int cols = (o->hint_w - 2 * HINT_PAD) / HINT_COL_W;
	cols = cols < 1 ? 1 : cols;
	int rows = ((int)o->n_hint + cols - 1) / cols;
	for (size_t i = 0; i < o->n_hint; i++) {
		int x = HINT_PAD + (int)(i / rows) * HINT_COL_W, y = HINT_PAD + 28 + (int)(i % rows) * HINT_ROW_H;
		int kw;
		draw_text(cr, font_small, o->hint_keys[i], color_fg, x, y, 110, &kw, NULL);
		bool prefix = strcmp(o->hint_labels[i], "+prefix") == 0;
		draw_text(cr, font_small, o->hint_labels[i], prefix ? color_sel : color_dim,
			x + (kw < 100 ? 100 : kw + 10), y, HINT_COL_W - 120, NULL, NULL);
	}
	cairo_destroy(cr);
	cairo_surface_flush(b->cairo);
	wl_surface_set_buffer_scale(o->hint_surface, scale);
	wl_surface_attach(o->hint_surface, b->wl, 0, 0);
	wl_surface_damage_buffer(o->hint_surface, 0, 0, b->width, b->height);
	wl_surface_commit(o->hint_surface);
	b->busy = true;
}

static void handle_hint_configure(void *data, struct zwlr_layer_surface_v1 *surface,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct overlay *o = data;
	zwlr_layer_surface_v1_ack_configure(surface, serial);
	o->hint_w = width;
	o->hint_h = height;
	int want = hint_height(o, width);
	if ((int)height != want) {
		zwlr_layer_surface_v1_set_size(surface, 0, want);
		wl_surface_commit(o->hint_surface);
		return;
	}
	hint_render(o);
}

static void hint_hide(struct overlay *o);

static void handle_hint_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
	hint_hide(data);
}

static const struct zwlr_layer_surface_v1_listener hint_layer_listener = {
	.configure = handle_hint_configure,
	.closed = handle_hint_closed,
};

static void handle_hint_scale(void *data, struct wl_surface *surface, int32_t scale) {
	struct overlay *o = data;
	if (scale != o->hint_scale) {
		o->hint_scale = scale;
		hint_render(o);
	}
}

static const struct wl_surface_listener hint_surface_listener = {
	.enter = handle_surface_enter,
	.leave = handle_surface_leave,
	.preferred_buffer_scale = handle_hint_scale,
	.preferred_buffer_transform = handle_preferred_transform,
};

static void hint_show(struct overlay *o) {
	if (o->hint_layer) {
		return;
	}
	o->hint_surface = wl_compositor_create_surface(o->compositor);
	wl_surface_add_listener(o->hint_surface, &hint_surface_listener, o);
	/* the pointer goes through it */
	struct wl_region *empty = wl_compositor_create_region(o->compositor);
	wl_surface_set_input_region(o->hint_surface, empty);
	wl_region_destroy(empty);
	o->hint_layer = zwlr_layer_shell_v1_get_layer_surface(o->layer_shell, o->hint_surface,
		NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "akasha-hint");
	zwlr_layer_surface_v1_set_anchor(o->hint_layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(o->hint_layer, 0, hint_height(o, 1280));
	zwlr_layer_surface_v1_set_exclusive_zone(o->hint_layer, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(o->hint_layer,
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	zwlr_layer_surface_v1_add_listener(o->hint_layer, &hint_layer_listener, o);
	o->hint_w = o->hint_h = 0;
	wl_surface_commit(o->hint_surface);
}

static void hint_hide(struct overlay *o) {
	struct itimerspec off = { 0 };
	timerfd_settime(o->hint_fd, 0, &off, NULL);
	if (!o->hint_layer) {
		return;
	}
	zwlr_layer_surface_v1_destroy(o->hint_layer);
	wl_surface_destroy(o->hint_surface);
	o->hint_layer = NULL;
	o->hint_surface = NULL;
	for (size_t i = 0; i < LENGTH(o->hint_buffers); i++) {
		buffer_destroy(&o->hint_buffers[i]);
	}
}

/* "chord<TAB>PREFIX<TAB>KEY<TAB>LABEL..." from akasha */
static void hint_update(struct overlay *o, const char *line) {
	char copy[4096];
	snprintf(copy, sizeof(copy), "%s", line);
	char *save, *field = strtok_r(copy, "\t", &save); /* "chord" */
	field = strtok_r(NULL, "\t", &save);
	snprintf(o->hint_prefix, sizeof(o->hint_prefix), "%s", field ? field : "");
	o->n_hint = 0;
	char *key;
	while (o->n_hint < HINT_MAX && (key = strtok_r(NULL, "\t", &save))) {
		char *label = strtok_r(NULL, "\t", &save);
		snprintf(o->hint_keys[o->n_hint], sizeof(o->hint_keys[0]), "%s", key);
		snprintf(o->hint_labels[o->n_hint], sizeof(o->hint_labels[0]), "%s", label ? label : "");
		o->n_hint++;
	}
	if (o->hint_layer) {
		/* a longer sequence: same strip, new keys, maybe another height */
		int want = hint_height(o, o->hint_w);
		if (o->hint_w && want != o->hint_h) {
			zwlr_layer_surface_v1_set_size(o->hint_layer, 0, want);
			wl_surface_commit(o->hint_surface);
		} else {
			hint_render(o);
		}
		return;
	}
	struct itimerspec spec = { .it_value = { .tv_nsec = HINT_DELAY_MS * 1000000L } };
	timerfd_settime(o->hint_fd, 0, &spec, NULL);
}
/* M-x: the selected action, with what follows the first word as its argument */
static void run_command(struct overlay *o, size_t match) {
	const char *arg = strchr(o->query, ' ');
	arg = arg ? arg + strspn(arg, " ") : "";
	char cmd[600];
	snprintf(cmd, sizeof(cmd), "%s%s%s", o->names[o->matches[match]], *arg ? " " : "", arg);
	hide(o);
	wl_display_flush(o->display);
	ipc_request(o, cmd, NULL, NULL);
}

static void switch_to(struct overlay *o, size_t match) {
	char cmd[512];
	if (o->commands) {
		run_command(o, match);
		return;
	}
	snprintf(cmd, sizeof(cmd), "%s %s", o->other ? "other-pane" : "switch",
		o->names[o->matches[match]]);
	ipc_request(o, cmd, NULL, NULL);
	hide(o);
}

static void rename_finish(struct overlay *o) {
	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rename %s\t%s", o->rename_target, o->query);
	if (!ipc_request(o, cmd, NULL, NULL)) {
		render(o);
		return;
	}
	o->renaming = false;
	o->query[0] = '\0';
	refresh_names(o);
	render(o);
}

/* Enter on list row `row`; new_window: Shift+Enter on an app */
static void activate_row(struct overlay *o, size_t row, bool new_window) {
	if (row < o->n_matches) {
		switch_to(o, row);
	} else if (row < o->n_matches + o->n_app_matches) {
		char cmd[4200];
		app_open(o, o->app_matches[row - o->n_matches], new_window, cmd, sizeof(cmd));
		ipc_request(o, cmd, NULL, NULL);
		hide(o);
	} else if (o->query[0] && !o->commands && !o->other) {
		char cmd[512];
		snprintf(cmd, sizeof(cmd), "spawn %s", o->query);
		ipc_request(o, cmd, NULL, NULL);
		hide(o);
	}
}

static void activate(struct overlay *o, bool shift) {
	if (o->renaming) {
		rename_finish(o);
	} else if (o->column == 1) {
		size_t view[SHELF_MAX];
		if (o->shelf_sel >= shelf_view(o, view)) {
			return;
		}
		shelf_set_clipboard(o, view[o->shelf_sel]);
		hide(o);
	} else if (row_count(o) > 0) {
		activate_row(o, o->selected, shift);
	} else if (o->commands) {
		/* nothing matches: the list says so, the overlay stays */
	} else if (o->query[0]) {
		char cmd[512];
		snprintf(cmd, sizeof(cmd), "spawn %s", o->query);
		ipc_request(o, cmd, NULL, NULL);
		hide(o);
	} else {
		hide(o);
	}
}

/* Keyboard */

static void query_backspace(char *q) {
	size_t len = strlen(q);
	while (len > 0) {
		len--;
		if (((unsigned char)q[len] & 0xc0) != 0x80) {
			break;
		}
	}
	q[len] = '\0';
}

static void handle_key(struct overlay *o, uint32_t keycode) {
	xkb_keysym_t sym = xkb_state_key_get_one_sym(o->xkb_state, keycode);
	bool ctrl = xkb_state_mod_name_is_active(o->xkb_state,
		XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool shelf = o->column == 1;
	bool shift = xkb_state_mod_name_is_active(o->xkb_state,
		XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	size_t view[SHELF_MAX], n_view = shelf_view(o, view);
	size_t n = shelf ? n_view : (row_count(o) ? row_count(o) : 1);
	/* buffer actions need a buffer row selected, not an app or Run */
	bool on_buffer = !o->renaming && !o->commands && !shelf && o->selected < o->n_matches;
	size_t *sel = shelf ? &o->shelf_sel : &o->selected;
	o->shelf_follow = true; /* keys bring the selection into view */

	if (o->renaming && (sym == XKB_KEY_Escape || (ctrl && sym == XKB_KEY_g))) {
		o->renaming = false;
		o->query[0] = '\0';
		if (!o->renaming) {
			update_matches(o);
		}
		render(o);
		return;
	}
	if (sym == XKB_KEY_Escape || (ctrl && sym == XKB_KEY_g)) {
		hide(o);
		return;
	}
	/* ibuffer: C-SPC marks and moves on, C-k closes, C-S-k kill!s (marked, else selected) */
	if (ctrl && sym == XKB_KEY_space && on_buffer) {
		mark_toggle(o, o->names[o->matches[o->selected]]);
		o->selected = (o->selected + 1) % o->n_matches;
		render(o);
		return;
	}
	if (ctrl && (sym == XKB_KEY_k || sym == XKB_KEY_K) && on_buffer) {
		close_buffers(o, sym == XKB_KEY_K);
		render(o);
		return;
	}
	/* C-o: the selected buffer in the other pane */
	if (ctrl && sym == XKB_KEY_o && on_buffer) {
		o->other = true;
		switch_to(o, o->selected);
		return;
	}
	if (ctrl && sym == XKB_KEY_r && on_buffer) {
		o->renaming = true;
		snprintf(o->rename_target, sizeof(o->rename_target), "%s",
			o->names[o->matches[o->selected]]);
		snprintf(o->query, sizeof(o->query), "%s", o->rename_target);
		render(o);
		return;
	}
	/* C-s: search the shelf, like isearch */
	if (ctrl && sym == XKB_KEY_s && o->n_shelf > 0 && !o->renaming && !o->commands) {
		o->column = 1;
		render(o);
		return;
	}
	/* typing in the shelf searches it */
	if (shelf && (sym == XKB_KEY_BackSpace || (ctrl && sym == XKB_KEY_u))) {
		if (ctrl) {
			o->shelf_query[0] = '\0';
		} else {
			query_backspace(o->shelf_query);
		}
		o->shelf_sel = 0;
		render(o);
		return;
	}
	if (shelf && !ctrl) {
		char utf8[16];
		int len = xkb_state_key_get_utf8(o->xkb_state, keycode, utf8, sizeof(utf8));
		size_t qlen = strlen(o->shelf_query);
		if (len > 0 && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f &&
				qlen + len < sizeof(o->shelf_query)) {
			memcpy(o->shelf_query + qlen, utf8, len + 1);
			o->shelf_sel = 0;
			render(o);
			return;
		}
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		activate(o, shift);
		return;
	}
	if (sym == XKB_KEY_Up || sym == XKB_KEY_ISO_Left_Tab || (ctrl && sym == XKB_KEY_p)) {
		*sel = n ? (*sel + n - 1) % n : 0;
	} else if (sym == XKB_KEY_Down || sym == XKB_KEY_Tab || (ctrl && sym == XKB_KEY_n)) {
		*sel = n ? (*sel + 1) % n : 0;
	} else if (sym == XKB_KEY_Right && o->n_shelf > 0 && !o->renaming && !o->commands) {
		o->column = 1;
	} else if (sym == XKB_KEY_Left) {
		o->column = 0;
		o->shelf_query[0] = '\0';
		o->shelf_sel = 0;
	} else if (shelf && (sym == XKB_KEY_Delete || (ctrl && sym == XKB_KEY_d))) {
		if (o->shelf_sel < n_view) {
			shelf_remove(o, view[o->shelf_sel]);
		}
	} else if (sym == XKB_KEY_BackSpace) {
		o->column = 0;
		if (ctrl) {
			o->query[0] = '\0';
		} else {
			query_backspace(o->query);
		}
		if (!o->renaming) {
			update_matches(o);
		}
	} else if (ctrl && sym == XKB_KEY_u) {
		o->column = 0;
		o->query[0] = '\0';
		if (!o->renaming) {
			update_matches(o);
		}
	} else if (!ctrl) {
		char utf8[16];
		int len = xkb_state_key_get_utf8(o->xkb_state, keycode, utf8, sizeof(utf8));
		size_t qlen = strlen(o->query);
		if (len <= 0 || (unsigned char)utf8[0] < 0x20 || utf8[0] == 0x7f ||
				qlen + len >= sizeof(o->query)) {
			return;
		}
		o->column = 0;
		memcpy(o->query + qlen, utf8, len + 1);
		if (!o->renaming) {
			update_matches(o);
		}
	} else {
		return;
	}
	render(o);
}

static void handle_keymap(void *data, struct wl_keyboard *kb, uint32_t format,
		int32_t fd, uint32_t size) {
	struct overlay *o = data;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED) {
		return;
	}
	struct xkb_keymap *keymap = xkb_keymap_new_from_string(o->xkb, map,
		XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	if (!keymap) {
		return;
	}
	xkb_state_unref(o->xkb_state);
	xkb_keymap_unref(o->keymap);
	o->keymap = keymap;
	o->xkb_state = xkb_state_new(keymap);
}

static void handle_kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial,
		struct wl_surface *surface, struct wl_array *keys) {
}

static void handle_kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial,
		struct wl_surface *surface) {
	stop_repeat(data);
}

static void handle_key_event(void *data, struct wl_keyboard *kb, uint32_t serial,
		uint32_t time, uint32_t key, uint32_t state) {
	struct overlay *o = data;
	if (!o->xkb_state || !o->visible) {
		return;
	}
	uint32_t keycode = key + 8;
	if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
		if (keycode == o->repeat_key) {
			stop_repeat(o);
		}
		return;
	}
	handle_key(o, keycode);
	if (o->visible && o->repeat_rate > 0 && xkb_keymap_key_repeats(o->keymap, keycode)) {
		o->repeat_key = keycode;
		struct itimerspec spec = {
			.it_value = { .tv_sec = o->repeat_delay / 1000,
				.tv_nsec = (o->repeat_delay % 1000) * 1000000L },
			.it_interval = { .tv_nsec = 1000000000L / o->repeat_rate },
		};
		timerfd_settime(o->repeat_fd, 0, &spec, NULL);
	}
}

static void handle_modifiers(void *data, struct wl_keyboard *kb, uint32_t serial,
		uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
	struct overlay *o = data;
	if (o->xkb_state) {
		xkb_state_update_mask(o->xkb_state, depressed, latched, locked, 0, 0, group);
	}
}

static void handle_repeat_info(void *data, struct wl_keyboard *kb,
		int32_t rate, int32_t delay) {
	struct overlay *o = data;
	o->repeat_rate = rate;
	o->repeat_delay = delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = handle_keymap,
	.enter = handle_kb_enter,
	.leave = handle_kb_leave,
	.key = handle_key_event,
	.modifiers = handle_modifiers,
	.repeat_info = handle_repeat_info,
};

/* Pointer */

static const struct rect *rect_at(const struct rect *rects, size_t n, double x, double y) {
	for (size_t i = 0; i < n; i++) {
		if (x >= rects[i].x && x < rects[i].x + rects[i].w &&
				y >= rects[i].y && y < rects[i].y + rects[i].h) {
			return &rects[i];
		}
	}
	return NULL;
}

static void handle_ptr_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y) {
	struct overlay *o = data;
	o->px = wl_fixed_to_double(x);
	o->py = wl_fixed_to_double(y);
	if (!o->cursor_theme) {
		const char *size = getenv("XCURSOR_SIZE");
		o->cursor_theme = wl_cursor_theme_load(getenv("XCURSOR_THEME"),
			size && atoi(size) > 0 ? atoi(size) : 24, o->shm);
	}
	struct wl_cursor *cursor = o->cursor_theme ?
		wl_cursor_theme_get_cursor(o->cursor_theme, "default") : NULL;
	if (!cursor && o->cursor_theme) {
		cursor = wl_cursor_theme_get_cursor(o->cursor_theme, "left_ptr");
	}
	if (!cursor) {
		return;
	}
	struct wl_cursor_image *image = cursor->images[0];
	if (!o->cursor_surface) {
		o->cursor_surface = wl_compositor_create_surface(o->compositor);
	}
	wl_surface_attach(o->cursor_surface, wl_cursor_image_get_buffer(image), 0, 0);
	wl_surface_damage_buffer(o->cursor_surface, 0, 0, image->width, image->height);
	wl_surface_commit(o->cursor_surface);
	wl_pointer_set_cursor(pointer, serial, o->cursor_surface, image->hotspot_x, image->hotspot_y);
}

static void handle_ptr_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface) {
	struct overlay *o = data;
	o->pressed = false;
	o->scroll_drag = false;
}

/* Moves the shelf's view by rows (wheel), keeping the selection where it is */
static void shelf_scroll_to(struct overlay *o, long top) {
	size_t view[SHELF_MAX], n_view = shelf_view(o, view);
	long max_top = (long)n_view > o->shelf_rows ? (long)n_view - o->shelf_rows : 0;
	top = top < 0 ? 0 : top > max_top ? max_top : top;
	o->shelf_follow = false;
	if ((size_t)top != o->shelf_top) {
		o->shelf_top = top;
		render(o);
	}
}

/* The thumb follows the pointer: its travel spans every first row possible */
static void scroll_drag_motion(struct overlay *o) {
	size_t view[SHELF_MAX], n_view = shelf_view(o, view);
	long max_top = (long)n_view > o->shelf_rows ? (long)n_view - o->shelf_rows : 0;
	int travel = o->scroll_track.h - o->scroll_thumb.h;
	if (max_top == 0 || travel <= 0) {
		return;
	}
	double rows = (o->py - o->scroll_drag_y) * max_top / travel;
	shelf_scroll_to(o, (long)o->scroll_drag_top + (long)(rows + (rows < 0 ? -0.5 : 0.5)));
}

static void handle_ptr_motion(void *data, struct wl_pointer *pointer, uint32_t time,
		wl_fixed_t x, wl_fixed_t y) {
	struct overlay *o = data;
	o->px = wl_fixed_to_double(x);
	o->py = wl_fixed_to_double(y);
	if (o->scroll_drag) {
		scroll_drag_motion(o);
		return;
	}
	double dx = o->px - o->press_x, dy = o->py - o->press_y;
	if (o->pressed && o->press_shelf >= 0 && dx * dx + dy * dy > 64) {
		shelf_start_drag(o, o->press_shelf);
	}
}

static void handle_ptr_button(void *data, struct wl_pointer *pointer, uint32_t serial,
		uint32_t time, uint32_t button, uint32_t state) {
	struct overlay *o = data;
	if (button != BTN_LEFT || !o->visible) {
		return;
	}
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		/* the scrollbar: drag the thumb, or page up/down beside it */
		if (rect_at(&o->scroll_track, o->scroll_track.w ? 1 : 0, o->px, o->py)) {
			if (rect_at(&o->scroll_thumb, 1, o->px, o->py)) {
				o->scroll_drag = true;
				o->scroll_drag_y = o->py;
				o->scroll_drag_top = o->shelf_top;
				render(o);
			} else {
				long page = o->shelf_rows > 1 ? o->shelf_rows - 1 : 1;
				shelf_scroll_to(o, (long)o->shelf_top +
					(o->py < o->scroll_thumb.y ? -page : page));
			}
			return;
		}
		const struct rect *r = rect_at(o->shelf_rects, o->n_shelf_rects, o->px, o->py);
		o->pressed = true;
		o->press_x = o->px;
		o->press_y = o->py;
		o->press_serial = serial;
		o->press_shelf = r ? (long)r->index : -1;
		return;
	}
	if (o->scroll_drag) {
		o->scroll_drag = false;
		render(o);
		return;
	}
	if (!o->pressed) {
		return;
	}
	o->pressed = false;
	const struct rect *r = rect_at(o->shelf_rects, o->n_shelf_rects, o->px, o->py);
	if (r) {
		shelf_set_clipboard(o, r->index);
		hide(o);
		return;
	}
	r = rect_at(o->buffer_rects, o->n_buffer_rects, o->px, o->py);
	if (r) {
		activate_row(o, r->index, false);
	}
}

/* The wheel over the shelf scrolls it, a row per click (15 units, also
 * about 15 pixels of touchpad motion) */
static void handle_ptr_axis(void *data, struct wl_pointer *pointer, uint32_t time,
		uint32_t axis, wl_fixed_t value) {
	struct overlay *o = data;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL || !o->visible ||
			!rect_at(&o->shelf_panel, o->shelf_panel.w ? 1 : 0, o->px, o->py)) {
		o->scroll_acc = 0;
		return;
	}
	o->scroll_acc += wl_fixed_to_double(value);
	long rows = (long)(o->scroll_acc / 15);
	if (rows != 0) {
		o->scroll_acc -= rows * 15;
		shelf_scroll_to(o, (long)o->shelf_top + rows);
	}
}

static void handle_ptr_frame(void *data, struct wl_pointer *pointer) {
}

static void handle_ptr_axis_source(void *data, struct wl_pointer *pointer, uint32_t source) {
}

static void handle_ptr_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time,
		uint32_t axis) {
}

static void handle_ptr_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis,
		int32_t discrete) {
}

/* Every event up to the bound version 5 needs a handler, otherwise libwayland crashes */
static const struct wl_pointer_listener pointer_listener = {
	.enter = handle_ptr_enter,
	.leave = handle_ptr_leave,
	.motion = handle_ptr_motion,
	.button = handle_ptr_button,
	.axis = handle_ptr_axis,
	.frame = handle_ptr_frame,
	.axis_source = handle_ptr_axis_source,
	.axis_stop = handle_ptr_axis_stop,
	.axis_discrete = handle_ptr_axis_discrete,
};

static void handle_seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
	struct overlay *o = data;
	bool kb = caps & WL_SEAT_CAPABILITY_KEYBOARD;
	bool ptr = caps & WL_SEAT_CAPABILITY_POINTER;
	if (kb && !o->keyboard) {
		o->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(o->keyboard, &keyboard_listener, o);
	} else if (!kb && o->keyboard) {
		wl_keyboard_release(o->keyboard);
		o->keyboard = NULL;
	}
	if (ptr && !o->pointer) {
		o->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(o->pointer, &pointer_listener, o);
	} else if (!ptr && o->pointer) {
		wl_pointer_release(o->pointer);
		o->pointer = NULL;
	}
}

static void handle_seat_name(void *data, struct wl_seat *seat, const char *name) {
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = handle_seat_capabilities,
	.name = handle_seat_name,
};

static uint32_t min_u32(uint32_t a, uint32_t b) {
	return a < b ? a : b;
}

static void handle_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version) {
	struct overlay *o = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		o->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
			min_u32(version, 6));
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		o->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0 && !o->seat) {
		o->seat = wl_registry_bind(registry, name, &wl_seat_interface, min_u32(version, 5));
		wl_seat_add_listener(o->seat, &seat_listener, o);
	} else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
		o->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface,
			min_u32(version, 4));
	} else if (strcmp(interface, wl_data_device_manager_interface.name) == 0) {
		o->ddm = wl_registry_bind(registry, name, &wl_data_device_manager_interface,
			min_u32(version, 3));
	} else if (strcmp(interface, ext_data_control_manager_v1_interface.name) == 0) {
		o->dcm = wl_registry_bind(registry, name, &ext_data_control_manager_v1_interface, 1);
	}
}

static void handle_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove,
};

/* Event stream */

static void handle_event_line(struct overlay *o, const char *line) {
	if (strncmp(line, "chord\t", 6) == 0) {
		hint_update(o, line);
		return;
	}
	/* akasha checking we're alive: a hung overlay gets restarted */
	if (strncmp(line, "ping\t", 5) == 0) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "pong %.32s", line + 5);
		ipc_request(o, cmd, NULL, NULL);
		return;
	}
	/* the config changed: maybe the status slots too */
	if (strcmp(line, "reloaded") == 0) {
		slots_load(o);
		render(o);
		return;
	}
	if (strcmp(line, "shelf\tclear") == 0) {
		shelf_clear_all(o);
		render(o);
		return;
	}
	if (strcmp(line, "chord-end") == 0) {
		hint_hide(o);
		return;
	}
	/* "overlay" toggles; "overlay<TAB>commands" opens M-x, or switches to it */
	if (strncmp(line, "overlay", 7) == 0 && (line[7] == '\0' || line[7] == '\t')) {
		bool commands = strcmp(line + 7, "\tcommands") == 0;
		bool other = strcmp(line + 7, "\tother") == 0;
		if (o->visible && o->commands == commands && o->other == other) {
			hide(o);
		} else {
			hide(o);
			show(o, commands, other);
		}
		return;
	}
	if (o->visible) {
		size_t keep = o->selected;
		refresh_names(o);
		if (o->query[0] && keep < o->n_matches) {
			o->selected = keep;
		}
		render(o);
	}
}

static bool read_events(struct overlay *o) {
	ssize_t n = read(o->ipc_fd, o->ipc_in + o->ipc_len, sizeof(o->ipc_in) - o->ipc_len);
	if (n <= 0) {
		return n < 0 && errno == EINTR;
	}
	o->ipc_len += n;
	char *start = o->ipc_in, *nl;
	while ((nl = memchr(start, '\n', o->ipc_in + o->ipc_len - start))) {
		*nl = '\0';
		handle_event_line(o, start);
		start = nl + 1;
	}
	o->ipc_len -= start - o->ipc_in;
	memmove(o->ipc_in, start, o->ipc_len);
	if (o->ipc_len == sizeof(o->ipc_in)) {
		o->ipc_len = 0;
	}
	return true;
}

static int subscribe(const char *path) {
	int fd = ipc_connect(path);
	if (fd < 0) {
		return -1;
	}
	const char cmd[] = "subscribe\n";
	char reply[3];
	if (write(fd, cmd, sizeof(cmd) - 1) != sizeof(cmd) - 1 ||
			read(fd, reply, 3) != 3 || memcmp(reply, "ok\n", 3) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

int main(void) {
	struct overlay o = { .running = true, .repeat_rate = 25, .repeat_delay = 600,
		.scale = 1, .press_shelf = -1 };
	/* an app closing its end mid-paste is an error from write, not the end of us */
	signal(SIGPIPE, SIG_IGN);
	o.socket_path = getenv("AKASHA_SOCKET");
	if (!o.socket_path) {
		fprintf(stderr, "akasha-overlay: AKASHA_SOCKET not set\n");
		return 1;
	}
	o.display = wl_display_connect(NULL);
	if (!o.display) {
		fprintf(stderr, "akasha-overlay: cannot connect to Wayland display\n");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(o.display);
	wl_registry_add_listener(registry, &registry_listener, &o);
	wl_display_roundtrip(o.display);
	if (!o.compositor || !o.shm || !o.layer_shell) {
		fprintf(stderr, "akasha-overlay: compositor lacks layer-shell\n");
		return 1;
	}
	shelf_init(&o);
	o.ipc_fd = subscribe(o.socket_path);
	if (o.ipc_fd < 0) {
		fprintf(stderr, "akasha-overlay: cannot subscribe to %s\n", o.socket_path);
		return 1;
	}
	o.status.cpu = -1;
	slots_load(&o);
	o.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	o.repeat_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	o.clock_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	o.hint_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);

	while (o.running) {
		while (wl_display_prepare_read(o.display) != 0) {
			wl_display_dispatch_pending(o.display);
		}
		wl_display_flush(o.display);

		struct pollfd fds[5 + LENGTH(o.transfers) + STATUS_SLOTS_MAX] = {
			{ .fd = wl_display_get_fd(o.display), .events = POLLIN },
			{ .fd = o.ipc_fd, .events = POLLIN },
			{ .fd = o.repeat_fd, .events = POLLIN },
			{ .fd = o.clock_fd, .events = POLLIN },
			{ .fd = o.hint_fd, .events = POLLIN },
		};
		size_t n_transfers = shelf_pollfds(&o, fds + 5);
		size_t n_slots = slots_pollfds(&o, fds + 5 + n_transfers);
		int timeout = shelf_poll_timeout(&o), slots_timeout = slots_poll_timeout(&o);
		if (timeout < 0 || (slots_timeout >= 0 && slots_timeout < timeout)) {
			timeout = slots_timeout;
		}
		if (poll(fds, 5 + n_transfers + n_slots, timeout) < 0 && errno != EINTR) {
			wl_display_cancel_read(o.display);
			break;
		}
		if (fds[0].revents & POLLIN) {
			if (wl_display_read_events(o.display) < 0) {
				break;
			}
		} else {
			wl_display_cancel_read(o.display);
		}
		if (fds[0].revents & (POLLERR | POLLHUP)) {
			break;
		}
		if (wl_display_dispatch_pending(o.display) < 0) {
			break;
		}
		if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
			if (!read_events(&o)) {
				break;
			}
		}
		uint64_t count;
		if (fds[2].revents & POLLIN &&
				read(o.repeat_fd, &count, sizeof(count)) == sizeof(count)) {
			for (uint64_t i = 0; i < count && o.repeat_key; i++) {
				handle_key(&o, o.repeat_key);
			}
		}
		if (fds[3].revents & POLLIN &&
				read(o.clock_fd, &count, sizeof(count)) == sizeof(count)) {
			slots_refresh(&o);
			render(&o);
		}
		if (fds[4].revents & POLLIN &&
				read(o.hint_fd, &count, sizeof(count)) == sizeof(count)) {
			hint_show(&o);
		}
		shelf_dispatch(&o, fds + 5, n_transfers);
		slots_dispatch(&o, fds + 5 + n_transfers, n_slots);
	}

	shelf_finish(&o);
	slots_finish(&o);
	apps_finish(&o);
	status_finish(&o.status);
	hint_hide(&o);
	hide(&o);
	wl_display_disconnect(o.display);
	return 0;
}
