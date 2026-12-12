#ifndef AKASHA_OVERLAY_H
#define AKASHA_OVERLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <poll.h>
#include <sys/types.h>
#include <cairo.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include "ext-data-control-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "status.h"

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
#define SHELF_MAX 20
#define ITEM_MAX (16 << 20)
/* items this big live in a cache file, mapped: page cache, not our RAM */
#define SPILL_MIN (1 << 20)
/* all items together, unless the config says (shelf budget MB) */
#define SHELF_BUDGET_DEFAULT (64u << 20)
#define ROWS_MAX 64
#define SCROLLBAR_W 6
#define ICON_SIZE 32 /* app icons in the rows */
#define THUMB_W 48 /* shelf pictures */
#define THUMB_H 32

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
	char *file; /* the data written out to the cache (overlay-shelf.c), or NULL */
	bool mapped; /* data is a mapping of file, not malloc'd */
	cairo_surface_t *thumb; /* a picture's thumbnail, made when first shown */
	int thumb_scale;        /* the buffer scale it was made for; 0: not tried */
};

/* An installed application, from its .desktop file (overlay-apps.c) */
struct app {
	char *id; /* desktop file id: firefox, org.gnome.Nautilus */
	char *name; /* in the locale's language; NULL: hidden, only there to hide the same id elsewhere */
	char *name_c; /* the untranslated Name, matched too */
	char *icon; /* Icon: a theme icon name or a path */
	char *comment;
	char *exec; /* a shell command, field codes removed */
	char *wmclass;
	bool terminal; /* Terminal=true: exec runs in akasha's terminal */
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

/* One part of the status line (overlay-status.c) */
#define STATUS_SLOTS_MAX 32
#define STATUS_EXEC_TIMEOUT_MS 10000
struct slot {
	bool right;
	char name[16]; /* cpu, ram, gpu, disk, bat, time, exec */
	char *arg;     /* disk path, time format, exec command */
	int interval_ms;
	char value[128]; /* what's shown; "" leaves it out */
	/* exec */
	pid_t pid; /* the run going on, 0 none */
	int fd;    /* its stdout until closed, -1 */
	char line[512]; /* the line being read */
	size_t len;
	char last[512]; /* the last whole line of this run */
	uint64_t started_msec, next_msec;
};

#define TRANSFER_IDLE_MS 10000

/* A clipboard or drag-and-drop pipe being read or written (overlay-shelf.c) */
struct transfer {
	int fd; /* -1: free */
	bool writing;
	char *data; /* reading: what came so far; writing: a copy of the item */
	bool mapped; /* writing: data maps the item's file (a big item) */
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

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	int width, height, scale;
	bool visible;
	struct buffer buffers[2];
	int clock_fd; /* also refreshes the status line */
	struct status status;
	struct slot slots[STATUS_SLOTS_MAX];
	size_t n_slots;
	pid_t zombies[8]; /* killed exec runs not reaped yet */
	size_t n_zombies;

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
	bool renaming;
	bool commands; /* M-x: the list is actions, Enter runs one */
	bool other; /* Enter shows the buffer in the other pane */
	char **marks; /* buffer names marked with C-SPC, for C-k */
	size_t n_marks;
	char rename_target[256];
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
	size_t shelf_top; /* first item shown */
	int shelf_rows; /* how many fit, at the last render */
	bool shelf_follow; /* scroll to the selection (keys); the wheel turns it off */
	struct rect shelf_panel, scroll_track, scroll_thumb; /* w 0: none */
	bool scroll_drag; /* dragging the scrollbar thumb */
	double scroll_drag_y;
	size_t scroll_drag_top;
	double scroll_acc; /* wheel/touchpad motion not turned into rows yet */
	char shelf_query[256]; /* typed while in the shelf: searches it */
	int column; /* 0 buffers, 1 shelf */
	struct ext_data_control_source_v1 *clip_source;
	size_t shelf_budget; /* bytes; older items go past it */
	bool over_wallpaper; /* `wallpaper behind-overlay on`: drawn over the wallpaper */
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

	char config_error[600]; /* the config's bad lines, shown at the bottom */

	/* the MOD+Tab popup (overlay-switcher.c): takes no keys, akasha has them */
	struct wl_surface *sw_surface;
	struct zwlr_layer_surface_v1 *sw_layer;
	struct buffer sw_buffers[2];
	int sw_width, sw_height, sw_scale;
	char **sw_lines; /* `list`: name<TAB>state<TAB>title..., most recent first */
	size_t n_sw;
	char sw_sel[256];

	bool running;
};

/* overlay.c */
/* overlay-theme.c: from the config's `overlay` lines, else the defaults */
extern char font_prompt[128], font_list[128], font_small[128];
extern double theme_scale; /* the list font over its default size: rows grow with it */
extern double color_bg[4], color_bg_wallpaper[4], color_fg[4], color_dim[4],
	color_sel[4], color_panel[4], color_error[4];
bool ipc_request(struct overlay *o, const char *cmd, char ***lines, size_t *n);
void render(struct overlay *o);
void hide(struct overlay *o);
void buffer_destroy(struct buffer *b);
struct buffer *get_buffer(struct overlay *o, struct buffer *buffers, int width, int height);
void set_color(cairo_t *cr, const double c[4]);
void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r);
void draw_text(cairo_t *cr, const char *font, const char *text,
	const double color[4], double x, double y, int max_w, int *w, int *h);
void draw_row(cairo_t *cr, const char *text, const char *tag, bool selected,
	int x, int y, int w, int h);
void draw_buffer_row(cairo_t *cr, const char *name, const char *title, const char *tag,
	bool selected, int x, int y, int w, int h, cairo_surface_t *icon, int icon_size);

/* overlay-theme.c */
void theme_load(struct overlay *o);

/* overlay-icons.c */
void icons_set_theme(const char *name);
cairo_surface_t *icon_get(struct overlay *o, const char *icon, int size, int scale);
void icons_release(void);
void icons_finish(void);
cairo_surface_t *image_thumbnail(const char *mime, const void *data, size_t len, int bw, int bh);

/* overlay-switcher.c */
void switcher_show(struct overlay *o, const char *selected);
void switcher_refresh(struct overlay *o);
void switcher_hide(struct overlay *o);

/* overlay-apps.c */
void apps_load(struct overlay *o);
void apps_match(struct overlay *o);
void app_open(struct overlay *o, size_t app_index, bool new_window, char *cmd, size_t size);
bool app_running(struct overlay *o, size_t app_index);
cairo_surface_t *buffer_icon(struct overlay *o, const char *app_id, int size, int scale);
void apps_finish(struct overlay *o);

/* overlay-status.c */
void slots_load(struct overlay *o);
void slots_refresh(struct overlay *o);
void slots_text(struct overlay *o, bool right, char *buf, size_t size);
size_t slots_pollfds(struct overlay *o, struct pollfd *fds);
int slots_poll_timeout(struct overlay *o);
void slots_dispatch(struct overlay *o, const struct pollfd *fds, size_t n);
void slots_finish(struct overlay *o);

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
void shelf_budget_load(struct overlay *o);
void shelf_clear_all(struct overlay *o);
cairo_surface_t *shelf_thumb(struct overlay *o, size_t index, int scale);
bool shelf_is_image(struct overlay *o, size_t index);

#endif
