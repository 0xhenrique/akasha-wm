#ifndef AKASHA_OVERLAY_H
#define AKASHA_OVERLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <poll.h>
#include <cairo.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include "ext-data-control-v1-client-protocol.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "status.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define SHELF_MAX 20
#define ITEM_MAX (16 << 20)
#define ROWS_MAX 64
#define HINT_MAX 48
#define PREVIEW_MAX_W 480 /* logical size the preview is kept at */
#define PREVIEW_MAX_H 300

struct buffer {
	struct wl_buffer *wl;
	cairo_surface_t *cairo;
	void *data;
	size_t size;
	int width, height;
	bool busy;
};

struct item {
	char *mime;
	char *data;
	size_t len;
	char label[160];
};

/* An installed application, from its .desktop file (overlay-apps.c) */
struct app {
	char *id; /* desktop file id: firefox, org.gnome.Nautilus */
	char *name; /* NULL: hidden, only there to hide the same id elsewhere */
	char *comment;
	char *exec; /* a shell command, field codes removed */
	char *wmclass;
};

/* A window in ext-foreign-toplevel-list (overlay-preview.c) */
struct ov_toplevel {
	struct ext_foreign_toplevel_handle_v1 *handle;
	char identifier[64];
};

struct rect {
	int x, y, w, h;
	size_t index;
};

/* Best MIME type seen on a data offer filled from their offer events. */
struct offer_info {
	char mime[128];
	int rank;
	bool secret;
	bool ours;
};

#define TRANSFER_IDLE_MS 10000

/* A clipboard or drag-and-drop pipe being read or written (overlay-shelf.c) */
struct transfer {
	int fd; /* -1: free */
	bool writing;
	char *data; /* reading: what came so far; writing: a copy of the item */
	size_t len, cap, off;
	char *mime; /* reading: for the shelf item */
	struct wl_data_offer *dnd_offer; /* reading a drop: finished at the end */
	uint64_t last_msec; /* last progress */
};

struct overlay {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_keyboard *keyboard;
	struct wl_pointer *pointer;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_data_device_manager *ddm;
	struct wl_data_device *data_device;
	struct ext_data_control_manager_v1 *dcm;
	struct ext_data_control_device_v1 *dc_device;
	struct ext_foreign_toplevel_list_v1 *toplevel_list;
	struct ext_foreign_toplevel_image_capture_source_manager_v1 *source_mgr;
	struct ext_image_copy_capture_manager_v1 *copy_mgr;

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	int width, height, scale;
	bool visible;
	struct buffer buffers[2];
	int clock_fd; /* also refreshes the status line */
	struct status status;
	char status_text[256];

	struct wl_cursor_theme *cursor_theme;
	struct wl_surface *cursor_surface;
	double px, py;
	bool pressed;
	double press_x, press_y;
	uint32_t press_serial;
	long press_shelf; /* shelf item under the press, -1 if none */

	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *xkb_state;
	int repeat_fd;
	int32_t repeat_rate, repeat_delay;
	uint32_t repeat_key;

	const char *socket_path;
	int ipc_fd;
	char ipc_in[4096];
	size_t ipc_len;

	char query[256];
	char **names;
	char **states;
	char **titles;
	char **app_ids; /* of each buffer, to find an app's buffers */
	char **idents; /* of each buffer, its ext-foreign-toplevel identifier */
	bool renaming;
	bool commands; /* M-x: the list is actions, Enter runs one */
	bool other; /* Enter shows the buffer in the other pane */
	char **marks; /* buffer names marked with C-SPC, for C-k */
	size_t n_marks;
	char rename_target[256];
	char message[256]; /* last error shown in the hint line */
	size_t n_names;
	size_t *matches;
	size_t n_matches;
	size_t selected;
	/* rows after the buffers: matching apps, then "Run: query" */
	struct app *apps;
	size_t n_apps;
	char apps_stamp[1024];
	size_t *app_matches;
	size_t n_app_matches;

	struct item shelf[SHELF_MAX];
	size_t n_shelf;
	size_t shelf_sel; /* in the items shown (shelf_view) */
	char shelf_query[256]; /* typed while in the shelf: searches it */
	int column; /* 0 buffers, 1 shelf */
	struct ext_data_control_source_v1 *clip_source;
	struct item clip_item;
	struct wl_data_source *drag_source;
	struct item drag_item;
	struct wl_data_offer *dnd_offer;
	bool dnd_over;
	struct transfer transfers[8];

	struct rect buffer_rects[ROWS_MAX];
	size_t n_buffer_rects;
	struct rect shelf_rects[SHELF_MAX];
	size_t n_shelf_rects;

	/* preview of the selected buffer (overlay-preview.c) */
	struct ov_toplevel *toplevels;
	size_t n_toplevels;
	struct ext_foreign_toplevel_handle_v1 *pv_handle;
	char pv_ident[64]; /* being captured */
	struct ext_image_capture_source_v1 *pv_source;
	struct ext_image_copy_capture_session_v1 *pv_session;
	struct ext_image_copy_capture_frame_v1 *pv_frame;
	int pv_w, pv_h;
	uint32_t pv_format;
	bool pv_ready; /* buffer constraints known */
	struct wl_buffer *pv_buffer;
	void *pv_data;
	size_t pv_size;
	cairo_surface_t *preview; /* the last picture, scaled down */
	int preview_scale;
	char preview_ident[64]; /* whose picture it is */

	/* which-key: what can follow a key sequence typed halfway (overlay.c) */
	struct wl_surface *hint_surface;
	struct zwlr_layer_surface_v1 *hint_layer;
	struct buffer hint_buffers[2];
	int hint_w, hint_h, hint_scale;
	int hint_fd; /* shows it after a moment */
	char hint_prefix[256];
	char hint_keys[HINT_MAX][64];
	char hint_labels[HINT_MAX][128];
	size_t n_hint;

	bool running;
};

/* overlay.c */
void render(struct overlay *o);
void hide(struct overlay *o);

/* overlay-apps.c */
void apps_load(struct overlay *o);
void apps_match(struct overlay *o);
void app_open(struct overlay *o, size_t app_index, bool new_window, char *cmd, size_t size);
bool app_running(struct overlay *o, size_t app_index);
void apps_finish(struct overlay *o);

/* overlay-preview.c */
void preview_init(struct overlay *o);
void preview_want(struct overlay *o, const char *identifier);
void preview_refresh(struct overlay *o);
void preview_stop(struct overlay *o);
void preview_clear(struct overlay *o);
void preview_finish(struct overlay *o);

/* overlay-shelf.c */
void shelf_init(struct overlay *o);
void shelf_set_clipboard(struct overlay *o, size_t index);
void shelf_remove(struct overlay *o, size_t index);
void shelf_start_drag(struct overlay *o, size_t index);
void shelf_dnd_listen(struct overlay *o);
size_t shelf_pollfds(struct overlay *o, struct pollfd *fds);
int shelf_poll_timeout(struct overlay *o);
void shelf_dispatch(struct overlay *o, const struct pollfd *fds, size_t n);
void shelf_finish(struct overlay *o);
size_t shelf_view(struct overlay *o, size_t out[SHELF_MAX]);
void shelf_clear_all(struct overlay *o);

#endif
