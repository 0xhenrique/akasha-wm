#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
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
		return 50;
	}
	if (strcmp(mime, "image/png") == 0) {
		return 40;
	}
	/* pictures from apps that offer no PNG */
	if (strcmp(mime, "image/jpeg") == 0 || strcmp(mime, "image/webp") == 0 ||
			strcmp(mime, "image/gif") == 0 || strcmp(mime, "image/bmp") == 0) {
		return 35;
	}
	if (strcmp(mime, "text/plain;charset=utf-8") == 0) {
		return 30;
	}
	if (strcmp(mime, "UTF8_STRING") == 0) {
		return 20;
	}
	if (strcmp(mime, "text/plain") == 0) {
		return 10;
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

/*
 * Clipboard and drag-and-drop pipes are read and written from the main loop,
 * so an app that is slow or never reads (or never writes) can't hang the
 * overlay. A transfer with no progress for TRANSFER_IDLE_MS is dropped.
 */
static uint64_t now_msec(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static struct transfer *transfer_new(struct overlay *o, int fd) {
	for (size_t i = 0; i < LENGTH(o->transfers); i++) {
		struct transfer *t = &o->transfers[i];
		if (t->fd < 0) {
			memset(t, 0, sizeof(*t));
			t->fd = fd;
			t->last_msec = now_msec();
			fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
			return t;
		}
	}
	close(fd);
	return NULL;
}

static void shelf_push(struct overlay *o, char *mime, char *data, size_t len);
static void dnd_offer_destroy(struct wl_data_offer *offer);
static void item_drop(struct overlay *o, struct item *item);
static bool cache_dir(char *buf, size_t size, bool create);

static void transfer_end(struct overlay *o, struct transfer *t, bool complete) {
	close(t->fd);
	t->fd = -1;
	bool shelved = false;
	if (!t->writing && complete && t->len > 0) {
		shelf_push(o, t->mime, t->data, t->len);
		t->mime = t->data = NULL;
		shelved = true;
		if (t->dnd_offer) {
			o->column = 1;
		}
	}
	if (t->dnd_offer) {
		wl_data_offer_finish(t->dnd_offer);
		dnd_offer_destroy(t->dnd_offer);
	}
	if (t->dnd_offer || (shelved && o->visible)) {
		render(o);
	}
	if (t->mapped) {
		munmap(t->data, t->len);
	} else {
		free(t->data);
	}
	t->mapped = false;
	free(t->mime);
	t->data = t->mime = NULL;
	t->dnd_offer = NULL;
}

/* Reads what the other side writes into a new shelf item, up to ITEM_MAX */
static void transfer_read(struct overlay *o, int fd, const char *mime,
		struct wl_data_offer *dnd_offer) {
	struct transfer *t = transfer_new(o, fd);
	if (!t) {
		if (dnd_offer) {
			dnd_offer_destroy(dnd_offer);
		}
		return;
	}
	t->mime = strdup(mime);
	t->dnd_offer = dnd_offer;
}

/* Sends a copy of the data, so the item can change on the shelf meanwhile */
static void transfer_write(struct overlay *o, int fd, const char *data, size_t len) {
	struct transfer *t = transfer_new(o, fd);
	if (!t) {
		return;
	}
	t->writing = true;
	t->data = malloc(len ? len : 1);
	if (!t->data) {
		transfer_end(o, t, false);
		return;
	}
	memcpy(t->data, data, len);
	t->len = len;
}

/* The same for a big item: DATA is a mapping of its file, unmapped at the end */
static void transfer_write_mapped(struct overlay *o, int fd, char *data, size_t len) {
	struct transfer *t = transfer_new(o, fd);
	if (!t) {
		munmap(data, len);
		return;
	}
	t->writing = true;
	t->mapped = true;
	t->data = data;
	t->len = len;
}

static void transfer_progress(struct overlay *o, struct transfer *t) {
	for (;;) {
		ssize_t n;
		if (t->writing) {
			if (t->off == t->len) {
				transfer_end(o, t, true);
				return;
			}
			n = write(t->fd, t->data + t->off, t->len - t->off);
		} else {
			if (t->len == t->cap) {
				size_t cap = t->cap ? t->cap * 2 : 4096;
				char *grown = cap <= ITEM_MAX ? realloc(t->data, cap) : NULL;
				if (!grown) {
					transfer_end(o, t, false);
					return;
				}
				t->data = grown;
				t->cap = cap;
			}
			n = read(t->fd, t->data + t->len, t->cap - t->len);
			if (n == 0) {
				transfer_end(o, t, true);
				return;
			}
		}
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			if (errno != EAGAIN) {
				transfer_end(o, t, false);
			}
			return;
		}
		t->last_msec = now_msec();
		if (t->writing) {
			t->off += n;
		} else {
			t->len += n;
		}
	}
}

size_t shelf_pollfds(struct overlay *o, struct pollfd *fds) {
	size_t n = 0;
	for (size_t i = 0; i < LENGTH(o->transfers); i++) {
		struct transfer *t = &o->transfers[i];
		if (t->fd >= 0) {
			fds[n++] = (struct pollfd){ .fd = t->fd,
				.events = t->writing ? POLLOUT : POLLIN };
		}
	}
	return n;
}

int shelf_poll_timeout(struct overlay *o) {
	int64_t timeout = -1;
	uint64_t now = now_msec();
	for (size_t i = 0; i < LENGTH(o->transfers); i++) {
		struct transfer *t = &o->transfers[i];
		if (t->fd >= 0) {
			int64_t left = (int64_t)(t->last_msec + TRANSFER_IDLE_MS) - (int64_t)now;
			left = left < 0 ? 0 : left;
			timeout = timeout < 0 || left < timeout ? left : timeout;
		}
	}
	return (int)timeout;
}

void shelf_dispatch(struct overlay *o, const struct pollfd *fds, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (!fds[i].revents) {
			continue;
		}
		for (size_t j = 0; j < LENGTH(o->transfers); j++) {
			struct transfer *t = &o->transfers[j];
			if (t->fd == fds[i].fd) {
				transfer_progress(o, t);
				break;
			}
		}
	}
	uint64_t now = now_msec();
	for (size_t j = 0; j < LENGTH(o->transfers); j++) {
		struct transfer *t = &o->transfers[j];
		if (t->fd >= 0 && now - t->last_msec >= TRANSFER_IDLE_MS) {
			transfer_end(o, t, false);
		}
	}
}

void shelf_finish(struct overlay *o) {
	for (size_t j = 0; j < LENGTH(o->transfers); j++) {
		if (o->transfers[j].fd >= 0) {
			transfer_end(o, &o->transfers[j], false);
		}
	}
	/* the files of images go with us */
	while (o->n_shelf > 0) {
		item_drop(o, &o->shelf[--o->n_shelf]);
	}
	item_drop(o, &o->clip_item);
	item_drop(o, &o->drag_item);
}

/*
 * Images go out as files too. Web pages (image search, imgur, WhatsApp Web)
 * take a dropped or pasted file, which browsers make from text/uri-list, but
 * not bare image/png bytes. So when an image item is copied or dragged out
 * it's written to the cache, $XDG_CACHE_HOME/akasha/shelf/DISPLAY/, and also
 * offered as text/uri-list. The file goes when no item refers to it any more
 * (removed, pushed off the shelf, shelf cleared or locked) and at exit.
 */
static bool is_image(const char *mime) {
	return strncmp(mime, "image/", 6) == 0;
}

static const char *image_ext(const char *mime) {
	static const char *const exts[][2] = {
		{ "image/png", "png" }, { "image/jpeg", "jpg" }, { "image/gif", "gif" },
		{ "image/webp", "webp" }, { "image/bmp", "bmp" }, { "image/svg+xml", "svg" },
		{ "image/avif", "avif" }, { "image/tiff", "tiff" },
	};
	for (size_t i = 0; i < LENGTH(exts); i++) {
		if (strcmp(mime, exts[i][0]) == 0) {
			return exts[i][1];
		}
	}
	return "img";
}

/* The cache directory, made if needed; false if there's no home */
static bool cache_dir(char *buf, size_t size, bool create) {
	const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	const char *display = getenv("WAYLAND_DISPLAY");
	char base[4096];
	if (xdg && *xdg == '/') {
		snprintf(base, sizeof(base), "%s", xdg);
	} else if (home && *home) {
		snprintf(base, sizeof(base), "%s/.cache", home);
	} else {
		return false;
	}
	/* one per akasha instance: a nested one doesn't touch the session's files */
	int n = snprintf(buf, size, "%s/akasha/shelf/%s", base,
		display && *display && !strchr(display, '/') ? display : "default");
	if (n < 0 || (size_t)n >= size || (size_t)n >= 4096) {
		return false;
	}
	if (create) {
		char path[4096];
		snprintf(path, sizeof(path), "%s", buf);
		for (char *p = path + strlen(base) + 1; ; p++) {
			if (*p == '/' || *p == '\0') {
				char c = *p;
				*p = '\0';
				if (mkdir(path, 0700) < 0 && errno != EEXIST) {
					return false;
				}
				if (!c) {
					break;
				}
				*p = c;
			}
		}
	}
	return true;
}

/* The file read back as the data: pages the kernel can drop and reread,
 * not our memory. NULL if it can't be mapped or isn't len long. */
static char *map_file(const char *path, size_t len) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return NULL;
	}
	struct stat st;
	char *data = NULL;
	if (fstat(fd, &st) == 0 && (size_t)st.st_size == len && len > 0) {
		data = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
		if (data == MAP_FAILED) {
			data = NULL;
		}
	}
	close(fd);
	return data;
}

/*
 * Moves an item's data to a cache file, mapped back in (once; same content,
 * same file). Big items to keep them out of our memory, images to offer them
 * as files. If anything fails the data just stays in memory.
 */
static void item_spill(struct item *item) {
	if (item->mapped || item->len == 0) {
		return;
	}
	char dir[4096];
	if (!cache_dir(dir, sizeof(dir), true)) {
		return;
	}
	uint64_t hash = 1469598103934665603ULL; /* FNV-1a */
	for (size_t i = 0; i < item->len; i++) {
		hash = (hash ^ (unsigned char)item->data[i]) * 1099511628211ULL;
	}
	char path[4200], tmp[4300];
	if (is_image(item->mime)) {
		snprintf(path, sizeof(path), "%s/image-%016llx.%s", dir, (unsigned long long)hash,
			image_ext(item->mime));
	} else {
		snprintf(path, sizeof(path), "%s/item-%016llx", dir, (unsigned long long)hash);
	}
	/* another item with the same content wrote it already */
	char *data = map_file(path, item->len);
	if (!data) {
		snprintf(tmp, sizeof(tmp), "%s.tmp", path);
		int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (fd < 0) {
			return;
		}
		size_t off = 0;
		while (off < item->len) {
			ssize_t n = write(fd, item->data + off, item->len - off);
			if (n < 0 && errno == EINTR) {
				continue;
			}
			if (n <= 0) {
				break;
			}
			off += n;
		}
		if (close(fd) < 0 || off != item->len || rename(tmp, path) < 0) {
			unlink(tmp);
			return;
		}
		data = map_file(path, item->len);
		if (!data) {
			unlink(path);
			return;
		}
	}
	free(item->data);
	item->data = data;
	item->mapped = true;
	free(item->file);
	item->file = strdup(path);
}

static bool file_used(struct overlay *o, const char *file) {
	for (size_t i = 0; i < o->n_shelf; i++) {
		if (o->shelf[i].file && strcmp(o->shelf[i].file, file) == 0) {
			return true;
		}
	}
	return (o->clip_item.file && strcmp(o->clip_item.file, file) == 0) ||
		(o->drag_item.file && strcmp(o->drag_item.file, file) == 0);
}

/* "file:///path\r\n", the path percent-encoded */
static char *file_uri(const char *path, size_t *len) {
	size_t cap = strlen(path) * 3 + 16;
	char *uri = malloc(cap);
	if (!uri) {
		return NULL;
	}
	size_t n = snprintf(uri, cap, "file://");
	for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
		if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
				strchr("/-._~", *p)) {
			uri[n++] = *p;
		} else {
			n += snprintf(uri + n, cap - n, "%%%02X", *p);
		}
	}
	n += snprintf(uri + n, cap - n, "\r\n");
	*len = n;
	return uri;
}

static void item_free(struct item *item) {
	free(item->mime);
	if (item->mapped) {
		munmap(item->data, item->len);
	} else {
		free(item->data);
	}
	free(item->file);
	if (item->thumb) {
		cairo_surface_destroy(item->thumb);
	}
	memset(item, 0, sizeof(*item));
}

/* Frees an item, and its file unless another item still has it */
static void item_drop(struct overlay *o, struct item *item) {
	char *file = item->file;
	item->file = NULL;
	item_free(item);
	if (file && !file_used(o, file)) {
		unlink(file);
	}
	free(file);
}

/* The clipboard's and the drag's own copy: a spilled item maps its file
 * again (the same pages), a small one is copied */
static void item_copy(struct overlay *o, struct item *dst, const struct item *src) {
	item_drop(o, dst);
	dst->mime = strdup(src->mime);
	dst->data = src->mapped ? map_file(src->file, src->len) : NULL;
	dst->mapped = dst->data != NULL;
	if (!dst->mapped) {
		dst->data = malloc(src->len ? src->len : 1);
		memcpy(dst->data, src->data, src->len);
	}
	dst->len = src->len;
	dst->file = src->file ? strdup(src->file) : NULL;
	memcpy(dst->label, src->label, sizeof(dst->label));
}

/* An image as a file, for web pages */
static bool item_has_uri(const struct item *item) {
	return item->file && is_image(item->mime);
}

/* What an item sends for a MIME type: a file of it for text/uri-list */
static void item_send(struct overlay *o, int fd, const struct item *item, const char *mime) {
	if (item_has_uri(item) && strcmp(mime, "text/uri-list") == 0) {
		size_t len;
		char *uri = file_uri(item->file, &len);
		if (uri) {
			transfer_write(o, fd, uri, len);
			free(uri);
			return;
		}
	}
	/* a big item: the transfer maps the file too, no copy */
	char *mapped = item->mapped ? map_file(item->file, item->len) : NULL;
	if (mapped) {
		transfer_write_mapped(o, fd, mapped, item->len);
		return;
	}
	transfer_write(o, fd, item->data, item->len);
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
		item_drop(o, &o->shelf[--o->n_shelf]);
	}
	memmove(&o->shelf[1], &o->shelf[0], o->n_shelf * sizeof(struct item));
	memset(&o->shelf[0], 0, sizeof(struct item));
	o->shelf[0].mime = mime;
	o->shelf[0].data = data;
	o->shelf[0].len = len;
	item_label(&o->shelf[0]);
	o->n_shelf++;
	if (len >= SPILL_MIN) {
		item_spill(&o->shelf[0]);
	}
	/* the budget: the oldest go, never the newest */
	size_t budget = o->shelf_budget ? o->shelf_budget : SHELF_BUDGET_DEFAULT, total = 0;
	for (size_t i = 0; i < o->n_shelf; i++) {
		total += o->shelf[i].len;
	}
	while (total > budget && o->n_shelf > 1) {
		total -= o->shelf[o->n_shelf - 1].len;
		item_drop(o, &o->shelf[--o->n_shelf]);
	}
	o->shelf_sel = 0;
	o->shelf_follow = true;
}

void shelf_remove(struct overlay *o, size_t index) {
	if (index >= o->n_shelf) {
		return;
	}
	item_drop(o, &o->shelf[index]);
	memmove(&o->shelf[index], &o->shelf[index + 1],
		(o->n_shelf - index - 1) * sizeof(struct item));
	memset(&o->shelf[--o->n_shelf], 0, sizeof(struct item));
	size_t view[SHELF_MAX];
	if (o->shelf_sel >= shelf_view(o, view) && o->shelf_sel > 0) {
		o->shelf_sel--;
	}
	if (o->n_shelf == 0) {
		o->column = 0;
	}
}

static void offer_item(struct item *item, void (*offer)(void *, const char *), void *source) {
	offer(source, item->mime);
	if (item_has_uri(item)) {
		offer(source, "text/uri-list"); /* an image as a file, for web pages */
	}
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
	item_send(o, fd, &o->clip_item, mime);
}

static void clip_cancelled(void *data, struct ext_data_control_source_v1 *source) {
	struct overlay *o = data;
	ext_data_control_source_v1_destroy(source);
	if (o->clip_source == source) {
		o->clip_source = NULL;
		item_drop(o, &o->clip_item);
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
	if (is_image(o->shelf[index].mime)) {
		item_spill(&o->shelf[index]); /* offered as a file too */
	}
	item_copy(o, &o->clip_item, &o->shelf[index]);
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
	transfer_read(o, fds[0], info->mime, NULL);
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
		item_drop(o, &o->drag_item);
	}
}

static void drag_target(void *data, struct wl_data_source *source, const char *mime) {
}

static void drag_send(void *data, struct wl_data_source *source, const char *mime, int32_t fd) {
	struct overlay *o = data;
	item_send(o, fd, &o->drag_item, mime);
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
	if (is_image(o->shelf[index].mime)) {
		item_spill(&o->shelf[index]); /* offered as a file too */
	}
	item_copy(o, &o->drag_item, &o->shelf[index]);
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
	if (pipe2(fds, O_CLOEXEC) < 0) {
		wl_data_offer_finish(offer);
		dnd_offer_destroy(offer);
		render(o);
		return;
	}
	wl_data_offer_receive(offer, info->mime, fds[1]);
	close(fds[1]);
	wl_display_flush(o->display);
	/* finished, and shown on the shelf, once it has all arrived */
	transfer_read(o, fds[0], info->mime, offer);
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
	for (size_t i = 0; i < LENGTH(o->transfers); i++) {
		o->transfers[i].fd = -1;
	}
	if (o->ddm && o->seat) {
		o->data_device = wl_data_device_manager_get_data_device(o->ddm, o->seat);
		wl_data_device_add_listener(o->data_device, &data_device_listener, o);
	}
	if (o->dcm && o->seat) {
		o->dc_device = ext_data_control_manager_v1_get_data_device(o->dcm, o->seat);
		ext_data_control_device_v1_add_listener(o->dc_device, &dc_device_listener, o);
	}
	/* files left by an overlay of this display that died */
	char dir[4096];
	DIR *d = cache_dir(dir, sizeof(dir), false) ? opendir(dir) : NULL;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (strncmp(e->d_name, "image-", 6) == 0 || strncmp(e->d_name, "item-", 5) == 0) {
			char path[4400];
			snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
			unlink(path);
		}
	}
	if (d) {
		closedir(d);
	}
}

/* Case-insensitive search in a buffer that needn't end in a NUL */
static bool contains(const char *data, size_t len, const char *q) {
	size_t qlen = strlen(q);
	for (size_t i = 0; qlen <= len && i <= len - qlen; i++) {
		if (strncasecmp(data + i, q, qlen) == 0) {
			return true;
		}
	}
	return false;
}

/* The items shown: those matching the shelf search in their label or, for
 * text, anywhere in the text. Returns how many, their indices in out. */
size_t shelf_view(struct overlay *o, size_t out[SHELF_MAX]) {
	size_t n = 0;
	for (size_t i = 0; i < o->n_shelf; i++) {
		const struct item *item = &o->shelf[i];
		if (!o->shelf_query[0] || contains(item->label, strlen(item->label), o->shelf_query) ||
				(is_text(item->mime) && contains(item->data, item->len, o->shelf_query))) {
			out[n++] = i;
		}
	}
	return n;
}

/* Locking (or shelf-clear) empties the shelf: it holds every copy, passwords
 * too. A copy still being read is dropped, and a clipboard we were serving
 * from the shelf goes with it. */
void shelf_clear_all(struct overlay *o) {
	while (o->n_shelf > 0) {
		shelf_remove(o, o->n_shelf - 1);
	}
	o->shelf_sel = 0;
	o->shelf_query[0] = '\0';
	for (size_t j = 0; j < LENGTH(o->transfers); j++) {
		struct transfer *t = &o->transfers[j];
		if (t->fd >= 0 && !t->writing && !t->dnd_offer) {
			transfer_end(o, t, false);
		}
	}
	if (o->clip_source) {
		ext_data_control_source_v1_destroy(o->clip_source);
		o->clip_source = NULL;
		item_drop(o, &o->clip_item);
	}
}

/* shelf budget MB, from the config (akasha keeps it) */
void shelf_budget_load(struct overlay *o) {
	char **lines = NULL;
	size_t n = 0;
	o->shelf_budget = SHELF_BUDGET_DEFAULT;
	if (ipc_request(o, "shelf-budget", &lines, &n) && n == 1) {
		unsigned long mb = strtoul(lines[0], NULL, 10);
		if (mb > 0) {
			o->shelf_budget = (size_t)mb << 20;
		}
	}
	for (size_t i = 0; i < n; i++) {
		free(lines[i]);
	}
	free(lines);
}

/* The thumbnail of a picture item (THUMB_W x THUMB_H, times the buffer
 * scale), made the first time it's shown; NULL for other items, and for
 * pictures that can't be read */
cairo_surface_t *shelf_thumb(struct overlay *o, size_t index, int scale) {
	struct item *item = &o->shelf[index];
	if (!is_image(item->mime)) {
		return NULL;
	}
	if (item->thumb_scale != scale) {
		if (item->thumb) {
			cairo_surface_destroy(item->thumb);
		}
		item->thumb = image_thumbnail(item->mime, item->data, item->len,
			THUMB_W * scale, THUMB_H * scale);
		item->thumb_scale = scale;
		if (getenv("AKASHA_OVERLAY_TRACE")) {
			fprintf(stderr, "akasha-overlay: thumbnail %s: %s\n", item->label,
				item->thumb ? "made" : "cannot read");
		}
	}
	return item->thumb;
}

bool shelf_is_image(struct overlay *o, size_t index) {
	return is_image(o->shelf[index].mime);
}
