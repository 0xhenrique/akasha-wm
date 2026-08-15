#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "overlay.h"

/* Marks clipboard contents the shelf itself put there */
static const char *own_mime = "application/x-akasha-shelf";

static const char *text_aliases[] = {
	"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT",
};

/* Preference when choosing what to keep from an offer. */
static int mime_rank(const char *mime) {
	if (strcmp(mime, "text/uri-list") == 0) {
		return 5;
	}
	if (strcmp(mime, "image/png") == 0) {
		return 4;
	}
	if (strcmp(mime, "text/plain;charset=utf-8") == 0) {
		return 3;
	}
	if (strcmp(mime, "UTF8_STRING") == 0) {
		return 2;
	}
	if (strcmp(mime, "text/plain") == 0) {
		return 1;
	}
	return 0;
}

static void offer_info_add(struct offer_info *info, const char *mime) {
	if (strcmp(mime, "x-kde-passwordManagerHint") == 0) {
		info->secret = true;
	}
	if (strcmp(mime, own_mime) == 0) {
		info->ours = true;
	}
	int rank = mime_rank(mime);
	if (rank > info->rank && strlen(mime) < sizeof(info->mime)) {
		info->rank = rank;
		strcpy(info->mime, mime);
	}
}

static bool is_text(const char *mime) {
	return strncmp(mime, "text/", 5) == 0 || strcmp(mime, "UTF8_STRING") == 0;
}

/* Reads everything the other side writes, up to ITEM_MAX. */
static char *read_pipe(int fd, size_t *len) {
	size_t cap = 4096;
	char *buf = malloc(cap);
	*len = 0;
	while (buf) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		if (poll(&pfd, 1, 2000) <= 0) {
			break;
		}
		if (*len == cap) {
			if (cap >= ITEM_MAX) {
				free(buf);
				return NULL;
			}
			cap *= 2;
			char *grown = realloc(buf, cap);
			if (!grown) {
				free(buf);
				return NULL;
			}
			buf = grown;
		}
		ssize_t n = read(fd, buf + *len, cap - *len);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			break;
		}
		*len += n;
	}
	close(fd);
	if (buf && *len == 0) {
		free(buf);
		return NULL;
	}
	return buf;
}

static void write_all(int fd, const char *data, size_t len) {
	int flags = fcntl(fd, F_GETFL);
	fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	while (len > 0) {
		ssize_t n = write(fd, data, len);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			break;
		}
		data += n;
		len -= n;
	}
	close(fd);
}

static void item_free(struct item *item) {
	free(item->mime);
	free(item->data);
	memset(item, 0, sizeof(*item));
}

static void item_copy(struct item *dst, const struct item *src) {
	item_free(dst);
	dst->mime = strdup(src->mime);
	dst->data = malloc(src->len);
	memcpy(dst->data, src->data, src->len);
	dst->len = src->len;
	memcpy(dst->label, src->label, sizeof(dst->label));
}

static void item_label(struct item *item) {
	if (strcmp(item->mime, "text/uri-list") == 0) {
		size_t files = 0;
		const char *first = NULL, *first_end = NULL;
		for (const char *p = item->data; p < item->data + item->len;) {
			const char *end = memchr(p, '\n', item->data + item->len - p);
			if (!end) {
				end = item->data + item->len;
			}
			if (end > p && *p != '#') {
				if (!first) {
					first = p;
					first_end = end > p && end[-1] == '\r' ? end - 1 : end;
				}
				files++;
			}
			p = end + 1;
		}
		const char *base = first;
		for (const char *p = first; p && p < first_end; p++) {
			if (*p == '/' && p + 1 < first_end) {
				base = p + 1;
			}
		}
		int n = base ? (int)(first_end - base) : 0;
		if (files > 1) {
			snprintf(item->label, sizeof(item->label), "%.*s  +%zu more", n, base, files - 1);
		} else {
			snprintf(item->label, sizeof(item->label), "%.*s", n, base ? base : "");
		}
	} else if (is_text(item->mime)) {
		size_t i = 0, j = 0;
		while (i < item->len && j < sizeof(item->label) - 4 && j < 72) {
			char c = item->data[i++];
			item->label[j++] = (c == '\n' || c == '\t' || c == '\r') ? ' ' : c;
		}
		if (i < item->len) {
			memcpy(item->label + j, "…", strlen("…") + 1);
		} else {
			item->label[j] = '\0';
		}
	} else {
		snprintf(item->label, sizeof(item->label), "%s  %zu KB", item->mime, item->len / 1024);
	}
}

static void shelf_push(struct overlay *o, char *mime, char *data, size_t len) {
	if (o->n_shelf > 0) {
		struct item *top = &o->shelf[0];
		if (top->len == len && strcmp(top->mime, mime) == 0 &&
				memcmp(top->data, data, len) == 0) {
			free(mime);
			free(data);
			return;
		}
	}
	if (o->n_shelf == SHELF_MAX) {
		item_free(&o->shelf[--o->n_shelf]);
	}
	memmove(&o->shelf[1], &o->shelf[0], o->n_shelf * sizeof(struct item));
	memset(&o->shelf[0], 0, sizeof(struct item));
	o->shelf[0].mime = mime;
	o->shelf[0].data = data;
	o->shelf[0].len = len;
	item_label(&o->shelf[0]);
	o->n_shelf++;
	o->shelf_sel = 0;
}

void shelf_remove(struct overlay *o, size_t index) {
	if (index >= o->n_shelf) {
		return;
	}
	item_free(&o->shelf[index]);
	memmove(&o->shelf[index], &o->shelf[index + 1],
		(o->n_shelf - index - 1) * sizeof(struct item));
	memset(&o->shelf[--o->n_shelf], 0, sizeof(struct item));
	if (o->shelf_sel >= o->n_shelf && o->shelf_sel > 0) {
		o->shelf_sel--;
	}
	if (o->n_shelf == 0) {
		o->column = 0;
	}
}

static void offer_item(struct item *item, void (*offer)(void *, const char *), void *source) {
	offer(source, item->mime);
	if (is_text(item->mime)) {
		for (size_t i = 0; i < LENGTH(text_aliases); i++) {
			if (strcmp(text_aliases[i], item->mime) != 0) {
				offer(source, text_aliases[i]);
			}
		}
	}
}

/* Clipboard */

static void clip_send(void *data, struct ext_data_control_source_v1 *source,
		const char *mime, int32_t fd) {
	struct overlay *o = data;
	write_all(fd, o->clip_item.data, o->clip_item.len);
}

static void clip_cancelled(void *data, struct ext_data_control_source_v1 *source) {
	struct overlay *o = data;
	ext_data_control_source_v1_destroy(source);
	if (o->clip_source == source) {
		o->clip_source = NULL;
		item_free(&o->clip_item);
	}
}

static const struct ext_data_control_source_v1_listener clip_source_listener = {
	.send = clip_send,
	.cancelled = clip_cancelled,
};

static void clip_offer_mime(void *source, const char *mime) {
	ext_data_control_source_v1_offer(source, mime);
}

void shelf_set_clipboard(struct overlay *o, size_t index) {
	if (!o->dc_device || index >= o->n_shelf) {
		return;
	}
	if (o->clip_source) {
		ext_data_control_source_v1_destroy(o->clip_source);
	}
	item_copy(&o->clip_item, &o->shelf[index]);
	o->clip_source = ext_data_control_manager_v1_create_data_source(o->dcm);
	ext_data_control_source_v1_add_listener(o->clip_source, &clip_source_listener, o);
	offer_item(&o->clip_item, clip_offer_mime, o->clip_source);
	ext_data_control_source_v1_offer(o->clip_source, own_mime);
	ext_data_control_device_v1_set_selection(o->dc_device, o->clip_source);
}

static void dc_offer_mime(void *data, struct ext_data_control_offer_v1 *offer, const char *mime) {
	offer_info_add(data, mime);
}

static const struct ext_data_control_offer_v1_listener dc_offer_listener = {
	.offer = dc_offer_mime,
};

static void dc_data_offer(void *data, struct ext_data_control_device_v1 *device,
		struct ext_data_control_offer_v1 *offer) {
	ext_data_control_offer_v1_add_listener(offer, &dc_offer_listener,
		calloc(1, sizeof(struct offer_info)));
}

static void dc_offer_destroy(struct ext_data_control_offer_v1 *offer) {
	free(ext_data_control_offer_v1_get_user_data(offer));
	ext_data_control_offer_v1_destroy(offer);
}

/* Every copy lands on the shelf/kill ring */
static void dc_selection(void *data, struct ext_data_control_device_v1 *device,
		struct ext_data_control_offer_v1 *offer) {
	struct overlay *o = data;
	if (!offer) {
		return;
	}
	struct offer_info *info = ext_data_control_offer_v1_get_user_data(offer);
	if (!info || info->rank == 0 || info->secret || info->ours) {
		dc_offer_destroy(offer);
		return;
	}
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) < 0) {
		dc_offer_destroy(offer);
		return;
	}
	ext_data_control_offer_v1_receive(offer, info->mime, fds[1]);
	close(fds[1]);
	wl_display_flush(o->display);
	size_t len;
	char *buf = read_pipe(fds[0], &len);
	if (buf) {
		shelf_push(o, strdup(info->mime), buf, len);
		if (o->visible) {
			render(o);
		}
	}
	dc_offer_destroy(offer);
}

static void dc_finished(void *data, struct ext_data_control_device_v1 *device) {
	struct overlay *o = data;
	ext_data_control_device_v1_destroy(device);
	o->dc_device = NULL;
}

static void dc_primary(void *data, struct ext_data_control_device_v1 *device,
		struct ext_data_control_offer_v1 *offer) {
	if (offer) {
		dc_offer_destroy(offer);
	}
}

static const struct ext_data_control_device_v1_listener dc_device_listener = {
	.data_offer = dc_data_offer,
	.selection = dc_selection,
	.finished = dc_finished,
	.primary_selection = dc_primary,
};

/* Dragging items out of the shelf */

static void drag_offer_mime(void *source, const char *mime) {
	wl_data_source_offer(source, mime);
}

static void drag_end(struct overlay *o, struct wl_data_source *source) {
	wl_data_source_destroy(source);
	if (o->drag_source == source) {
		o->drag_source = NULL;
		item_free(&o->drag_item);
	}
}

static void drag_target(void *data, struct wl_data_source *source, const char *mime) {
}

static void drag_send(void *data, struct wl_data_source *source, const char *mime, int32_t fd) {
	struct overlay *o = data;
	write_all(fd, o->drag_item.data, o->drag_item.len);
}

static void drag_cancelled(void *data, struct wl_data_source *source) {
	drag_end(data, source);
}

static void drag_dnd_drop_performed(void *data, struct wl_data_source *source) {
}

static void drag_dnd_finished(void *data, struct wl_data_source *source) {
	drag_end(data, source);
}

static void drag_action(void *data, struct wl_data_source *source, uint32_t action) {
}

static const struct wl_data_source_listener drag_source_listener = {
	.target = drag_target,
	.send = drag_send,
	.cancelled = drag_cancelled,
	.dnd_drop_performed = drag_dnd_drop_performed,
	.dnd_finished = drag_dnd_finished,
	.action = drag_action,
};

/* The overlay gets out of the way once the drag starts */
void shelf_start_drag(struct overlay *o, size_t index) {
	if (!o->data_device || index >= o->n_shelf || o->drag_source) {
		return;
	}
	item_copy(&o->drag_item, &o->shelf[index]);
	o->drag_source = wl_data_device_manager_create_data_source(o->ddm);
	wl_data_source_add_listener(o->drag_source, &drag_source_listener, o);
	offer_item(&o->drag_item, drag_offer_mime, o->drag_source);
	wl_data_source_set_actions(o->drag_source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	wl_data_device_start_drag(o->data_device, o->drag_source, o->surface, NULL, o->press_serial);
	o->pressed = false;
	hide(o);
}

/* Dropping into the overlay should shelf the item */

static void dnd_offer_mime(void *data, struct wl_data_offer *offer, const char *mime) {
	offer_info_add(data, mime);
}

static void dnd_source_actions(void *data, struct wl_data_offer *offer, uint32_t actions) {
}

static void dnd_action(void *data, struct wl_data_offer *offer, uint32_t action) {
}

static const struct wl_data_offer_listener dnd_offer_listener = {
	.offer = dnd_offer_mime,
	.source_actions = dnd_source_actions,
	.action = dnd_action,
};

static void dnd_offer_destroy(struct wl_data_offer *offer) {
	free(wl_data_offer_get_user_data(offer));
	wl_data_offer_destroy(offer);
}

static void dd_data_offer(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
	wl_data_offer_add_listener(offer, &dnd_offer_listener, calloc(1, sizeof(struct offer_info)));
}

static void dd_enter(void *data, struct wl_data_device *device, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer) {
	struct overlay *o = data;
	if (o->dnd_offer && o->dnd_offer != offer) {
		dnd_offer_destroy(o->dnd_offer);
	}
	o->dnd_offer = offer;
	struct offer_info *info = offer ? wl_data_offer_get_user_data(offer) : NULL;
	if (!info || surface != o->surface || info->rank == 0) {
		if (offer) {
			wl_data_offer_accept(offer, serial, NULL);
		}
		return;
	}
	wl_data_offer_accept(offer, serial, info->mime);
	wl_data_offer_set_actions(offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
		WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	o->dnd_over = true;
	render(o);
}

static void dd_leave(void *data, struct wl_data_device *device) {
	struct overlay *o = data;
	if (o->dnd_offer) {
		dnd_offer_destroy(o->dnd_offer);
		o->dnd_offer = NULL;
	}
	if (o->dnd_over) {
		o->dnd_over = false;
		render(o);
	}
}

static void dd_motion(void *data, struct wl_data_device *device, uint32_t time,
		wl_fixed_t x, wl_fixed_t y) {
}

static void dd_drop(void *data, struct wl_data_device *device) {
	struct overlay *o = data;
	struct wl_data_offer *offer = o->dnd_offer;
	struct offer_info *info = offer ? wl_data_offer_get_user_data(offer) : NULL;
	o->dnd_offer = NULL;
	o->dnd_over = false;
	if (!info || info->rank == 0) {
		if (offer) {
			dnd_offer_destroy(offer);
		}
		return;
	}
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) == 0) {
		wl_data_offer_receive(offer, info->mime, fds[1]);
		close(fds[1]);
		wl_display_flush(o->display);
		size_t len;
		char *buf = read_pipe(fds[0], &len);
		if (buf) {
			shelf_push(o, strdup(info->mime), buf, len);
			o->column = 1;
		}
	}
	wl_data_offer_finish(offer);
	dnd_offer_destroy(offer);
	render(o);
}

static void dd_selection(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
	if (offer) {
		dnd_offer_destroy(offer);
	}
}

static const struct wl_data_device_listener data_device_listener = {
	.data_offer = dd_data_offer,
	.enter = dd_enter,
	.leave = dd_leave,
	.motion = dd_motion,
	.drop = dd_drop,
	.selection = dd_selection,
};

void shelf_init(struct overlay *o) {
	if (o->ddm && o->seat) {
		o->data_device = wl_data_device_manager_get_data_device(o->ddm, o->seat);
		wl_data_device_add_listener(o->data_device, &data_device_listener, o);
	}
	if (o->dcm && o->seat) {
		o->dc_device = ext_data_control_manager_v1_get_data_device(o->dcm, o->seat);
		ext_data_control_device_v1_add_listener(o->dc_device, &dc_device_listener, o);
	}
}
