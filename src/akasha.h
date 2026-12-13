#ifndef AKASHA_H
#define AKASHA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <xkbcommon/xkbcommon.h>
#ifdef XWAYLAND
#include <wlr/xwayland.h>
#endif

#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))
/* Placeholder in config.h bindings */
#define MOD (1u << 31)

struct output_config {
	char *name; /* connector name, or "*" */
	bool disable;
	int width, height, refresh_mhz;
	float scale;
	bool has_position;
	int x, y;
	int transform; /* enum wl_output_transform, -1 if unset */
};

enum { ACCEL_FLAT = 1, ACCEL_ADAPTIVE };
enum { SCROLL_NONE = 1, SCROLL_TWO_FINGER, SCROLL_EDGE, SCROLL_ON_BUTTON_DOWN };
enum { CLICK_NONE = 1, CLICK_BUTTON_AREAS, CLICK_CLICKFINGER };

/* libinput settings for pointers; -1 / 0 means unset (libinput's default) */
struct input_config {
	char *selector; /* "*", "type:touchpad", "type:pointer" or a device name, '_' for spaces */
	int tap, natural_scroll, dwt, left_handed, middle_emulation;
	int accel_profile, scroll_method, click_method;
	bool has_accel_speed;
	double accel_speed;
};

/* rule app_id=GLOB title=GLOB ACTION...: for windows without a parent, at map */
struct window_rule {
	char *app_id, *title; /* fnmatch patterns, NULL matches anything */
	bool floating;        /* shown like a dialog over the current buffer */
	bool background;      /* opens behind the current buffer */
};

/* status [left|right] SLOT [ARG]: one part of the overlay's status line */
#define STATUS_SLOTS_MAX 32
struct status_slot {
	bool right;
	char *name;      /* cpu, ram, gpu, disk, bat, time, exec */
	char *arg;       /* disk path, time format, exec command; "" if none */
	int interval_ms; /* exec */
};

/* Emacs-style key sequences: MOD+x 2 */
#define CHORD_MAX 4

struct key_combo {
	uint32_t mods; /* may hold MOD */
	xkb_keysym_t sym;
};

struct binding;

/* Sane bounds for outputs, from the config or wlr-output-management clients:
 * a scale of 1e20 made the cursor size overflow and wlroots abort */
#define OUTPUT_SCALE_MAX 10.0f
#define OUTPUT_SIZE_MAX 16384
#define OUTPUT_POS_MAX 1000000

/* config.h defaults, overridden by ~/.config/akasha/config */
struct akasha_config {
	uint32_t modkey;
	struct binding *bindings;
	size_t n_bindings;
	float bgcolor[4];
	float border_color[4];
	int border_width;
	int repeat_rate, repeat_delay;
	char *xkb_layout, *xkb_variant, *xkb_options, *xkb_model;
	char *cursor_theme; /* NULL: XCURSOR_THEME */
	char *terminal;     /* NULL: $TERMINAL, xdg-terminal-exec, config.h terminals */
	/* overlay KEY VALUE: the overlay's look (fonts, colours, icon theme), checked
	 * here, handed to it as they are (IPC overlay-theme); later lines win */
	char **overlay_theme; /* "key\tvalue" */
	size_t n_overlay_theme;
	int cursor_size;    /* 0: XCURSOR_SIZE or 24 */
	enum { XWAYLAND_LAZY, XWAYLAND_EAGER, XWAYLAND_OFF } xwayland;
	bool shelf_keep_on_lock; /* else locking empties the overlay's shelf */
	int shelf_budget_mb; /* the overlay drops the oldest items past it */
	char *wallpaper;            /* image for swaybg, NULL: none */
	const char *wallpaper_mode; /* swaybg -m: fill, fit, stretch, center, tile */
	bool wallpaper_behind_overlay; /* the overlay shows it instead of the buffers */
	bool fade;   /* buffer switches and the overlay fade in and out... */
	int fade_ms; /* ...over this long */
	int slide_x, slide_y; /* the overlay opens from this offset and closes to it (slide), 0 0: off */
	struct output_config *outputs;
	size_t n_outputs;
	struct input_config *inputs;
	size_t n_inputs;
	struct window_rule *rules;
	size_t n_rules;
	struct status_slot *status; /* config.h status_slots, unless the config has status lines */
	size_t n_status;
	bool status_user;           /* a status line was read: the defaults are gone */
	char **autostart;
	size_t n_autostart;
};

struct akasha_server {
	struct wl_display *wl_display;
	struct wlr_backend *backend; /* NULL once wlroots destroyed it */
	struct wl_listener backend_destroy;
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_ext_foreign_toplevel_list_v1 *foreign_toplevels;
	struct wl_listener capture_request;
	struct wlr_foreign_toplevel_manager_v1 *wlr_toplevels; /* taskbars: waybar, polybar... */
	struct wlr_security_context_manager_v1 *security_context; /* sandbox.c */
	struct wl_listener security_context_commit;
	struct wlr_compositor *compositor;

	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_scene_tree *layer_bg;
	struct wlr_scene_tree *layer_background;
	struct wlr_scene_tree *layer_bottom;
	struct wlr_scene_tree *layer_buffers;
	struct wlr_scene_tree *layer_border;
	struct wlr_scene_rect *border[4];
	struct wlr_scene_tree *layer_top;
	struct wlr_scene_tree *layer_popups; /* menus of background/bottom layer surfaces */
	struct wlr_scene_tree *layer_fullscreen; /* above bars, below the overlay */
	struct wlr_scene_tree *layer_unmanaged;
	struct wlr_scene_tree *layer_backdrop; /* the wallpaper, raised while the overlay is open */
	struct wlr_scene_rect *backdrop;
	struct wlr_scene_tree *layer_overlay;
	struct wlr_scene_tree *layer_drag;
	struct wlr_scene_rect *bg;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wlr_xdg_decoration_manager_v1 *decoration_mgr;
	struct wl_listener new_decoration;

	struct wlr_layer_shell_v1 *layer_shell;
	struct wl_listener new_layer_surface;
	struct wl_list layers;
	struct wlr_surface *layer_focus; /* layer surface holding the keyboard */

	struct wlr_scene_tree *layer_lock;
	struct wlr_scene_rect *lock_bg;
	struct wlr_session_lock_v1 *lock;
	bool locked;
	struct wl_listener new_lock;
	struct wl_listener new_lock_surface;
	struct wl_listener lock_unlock;
	struct wl_listener lock_destroy;

	struct wlr_relative_pointer_manager_v1 *relative_pointer_mgr;
	struct wlr_idle_notifier_v1 *idle_notifier;
	struct wlr_idle_inhibit_manager_v1 *idle_inhibit_mgr;
	struct wl_listener new_inhibitor;
	struct wl_listener request_cursor_shape;
	struct wl_listener request_activate;
	struct wlr_xdg_activation_v1 *activation;
	struct wl_list launches;        /* launch tokens from spawn, newest first */
	struct wl_list kills;           /* kill! waiting to send SIGKILL */
	uint64_t last_activity_msec;    /* last key press or buffer switch by the user */
	struct wlr_gamma_control_manager_v1 *gamma_mgr;
	struct wl_listener set_gamma;

#ifdef XWAYLAND
	struct wlr_xwayland *xwayland;
	struct wl_listener xwayland_ready;
	struct wl_listener xwayland_new_surface;
#endif

	struct wl_list buffers; /* MRU order */
	struct akasha_pane *focused_pane;
	struct wl_list dialogs; /* most recently focused first */
	struct akasha_view *focused;
	unsigned fallback_counter;

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;

	struct wlr_seat *seat;
	struct wl_listener new_input;
	struct wl_listener request_cursor;
	struct wl_listener pointer_focus_change;
	struct wl_listener request_set_selection;
	struct wl_listener request_set_primary_selection;
	struct wl_listener new_virtual_keyboard;
	struct wl_listener new_virtual_pointer;
	struct wlr_pointer_constraints_v1 *pointer_constraints;
	struct wl_listener new_pointer_constraint;
	struct wl_listener keyboard_focus_change;
	struct wlr_pointer_constraint_v1 *active_constraint;
	struct akasha_view *grab_view; /* a dialog being moved with MOD+drag */
	double grab_x, grab_y;         /* where the cursor was when it started */
	int grab_dx, grab_dy;          /* the dialog's offset then */
	struct wl_listener drag_destroy;
	struct wl_listener request_start_drag;
	struct wl_listener start_drag;
	struct wl_list keyboards;
	struct wl_list pointers;

	struct wlr_output_layout *output_layout;
	struct wl_listener layout_change;
	struct wl_list outputs; /* head is primary */
	struct wl_list saved_layouts; /* saved_layout.link: panes of outputs that went away */
	struct wl_listener new_output;

	int ipc_fd;
	char ipc_path[108];
	struct wl_event_source *ipc_source;
	struct wl_list ipc_clients;
	struct ipc_client *ipc_busy;
	struct akasha_view *announced; /* last buffer reported as focused */

	struct akasha_config config;
	struct wlr_output_manager_v1 *output_manager;
	struct wl_listener output_manager_apply;
	struct wl_listener output_manager_test;
	struct wl_listener output_power_set_mode;
	const char *new_output_name; /* for output_headless_add */
	bool resizing; /* the last layout change was a resize: resizes are undone together */
	struct layout *registers[128]; /* layout-save/layout-load, by a printable ASCII key */
	int register_pending; /* 1 save, 2 load: the next key names the register */

	struct wl_list wallpapers;           /* wallpaper.c: swaybg, and any still exiting */
	struct wallpaper_proc *wallpaper;     /* the one for the current config */
	pid_t overlay_pid;
	char overlay_path[4096];
	struct wl_event_source *overlay_source;
	struct wl_event_source *overlay_timer;
	int overlay_failures;
	time_t overlay_started;
	struct wl_event_source *overlay_ping_timer; /* notices a hung overlay */
	struct wl_list fades; /* fade.c */
	struct wl_event_source *fade_timer;
	/* a held key whose binding repeats (input.c) */
	struct binding *bind_repeat, *bind_ran;
	uint32_t bind_repeat_keycode;
	char action_error[256]; /* set by action_fail, for the IPC reply */
	/* the config's bad lines ("path:line: cannot parse: ..."), for the
	 * overlay; rejected: a reload refused because of them */
	char **config_errors;
	size_t n_config_errors;
	bool config_rejected;
	uint64_t config_hash; /* of the file last read, 0 if none */
	int config_inotify, config_wd, config_parent_wd;
	struct wl_event_source *config_inotify_source, *config_debounce;
	struct wl_event_source *bind_repeat_timer;
	uint32_t overlay_ping_token;
	time_t overlay_ping_sent; /* 0: no ping waiting for its pong */

	uint32_t modkey;
	bool modkey_forced; /* -m given, the config file can't override it */
	bool mod_tap_armed;
	uint32_t swallowed[8]; /* keycodes whose press ran a binding, until released */
	size_t n_swallowed;
	struct key_combo chord[CHORD_MAX]; /* keys of a sequence typed so far */
	size_t n_chord;
	/* switcher.c: MOD+Tab held */
	bool switcher_active, switcher_shown;
	uint32_t switcher_hold; /* the modifiers whose release ends it */
	char switcher_sel[256]; /* the selected buffer's name */
	struct wl_event_source *switcher_timer;
	bool shutting_down;
};

#define LAYOUT_HISTORY 32

/* A copy of a pane tree: output NULL, the buffers in saved_view */
struct layout {
	struct akasha_pane *root;
	struct akasha_pane *focused; /* in root, or NULL */
};

struct akasha_output {
	struct wl_list link;
	struct akasha_server *server;
	struct wlr_output *wlr_output;
	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
	bool gamma_dirty;
	bool powered_off; /* screen off, but still in the layout with its panes */
	struct wlr_box usable; /* the output minus layer-shell exclusive zones (bars) */
	struct akasha_pane *root;
	/* layout-undo/redo (winner-mode): earlier pane trees of this output */
	struct layout *undo[LAYOUT_HISTORY], *redo[LAYOUT_HISTORY];
	size_t n_undo, n_redo;
};

enum pane_split {
	SPLIT_NONE,
	SPLIT_HORIZONTAL, /* side by side */
	SPLIT_VERTICAL,   /* stacked */
};

/* Emacs-style windows */
struct akasha_pane {
	struct akasha_pane *parent;
	struct akasha_output *output;
	enum pane_split split;
	float ratio;
	struct akasha_pane *first, *second;
	struct akasha_view *view;
	struct akasha_view *saved_view; /* in a saved layout: what it showed */
	bool dedicated; /* keeps its buffer: others go to another pane, and it closes with it */
	struct wlr_box box;
};

/* The pane tree of an output that went away, to restore when it comes back */
struct saved_layout {
	struct wl_list link;
	char *name;
	struct akasha_pane *root; /* output NULL, views in saved_view */
	struct akasha_pane *focused; /* the leaf that had focus, or NULL */
};

enum view_type {
	VIEW_XDG,
#ifdef XWAYLAND
	VIEW_XWAYLAND,
#endif
};

struct akasha_view {
	struct wl_list link; /* server->buffers or server->dialogs */
	struct akasha_server *server;
	enum view_type type;
	struct wlr_xdg_toplevel *xdg_toplevel;
#ifdef XWAYLAND
	struct wlr_xwayland_surface *xsurface;
	struct wlr_scene_tree *surface_tree;
	bool unmanaged;
	bool associated;
#endif
	struct wlr_scene_tree *scene_tree;
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wlr_ext_foreign_toplevel_handle_v1 *toplevel; /* in the toplevel list (toplevels.c) */
	struct wlr_foreign_toplevel_handle_v1 *wlr_toplevel; /* the same for taskbars (toplevels.c) */
	struct wl_listener wlr_toplevel_activate, wlr_toplevel_close, wlr_toplevel_fullscreen;
	struct wlr_scene *capture_scene; /* its surfaces alone, for capturing it */
	struct wlr_ext_image_capture_source_v1 *capture_source;

	bool mapped;
	bool is_dialog;
	bool floating; /* window rule: a dialog of float_parent rather than a buffer */
	struct akasha_view *float_parent;
	bool fullscreen; /* covers its pane's whole output */
	bool moved;         /* a dialog moved with MOD+drag: kept off-centre by move_dx/dy */
	int move_dx, move_dy; /* from where it would be centred */
	bool is_new;           /* opened in the background, not shown yet */
	uint64_t created_msec; /* when it last asked to appear (initial commit, X map request) */
	struct akasha_pane *pane; /* pane showing this buffer, NULL if hidden */
	int req_w, req_h;         /* last size requested from the client */
	char *name;
	char *custom_name; /* set by rename-buffer */
	unsigned fallback_id;

	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener destroy;
	struct wl_listener request_fullscreen;
	struct wl_listener set_app_id;
	struct wl_listener set_title;
	struct wl_listener set_parent;

	struct wl_listener commit;
	struct wl_listener request_maximize;
	struct wl_listener decoration_request_mode;
	struct wl_listener decoration_destroy;

#ifdef XWAYLAND
	struct wl_listener associate;
	struct wl_listener dissociate;
	struct wl_listener request_configure;
	struct wl_listener request_activate;
	struct wl_listener set_geometry;
	struct wl_listener map_request;
#endif
};

typedef union {
	int i;
	const char *s;
} Arg;

struct action {
	const char *name;
	void (*func)(struct akasha_server *server, const Arg *arg);
};

struct keybinding {
	uint32_t mods;
	xkb_keysym_t keysym;
	void (*func)(struct akasha_server *server, const Arg *arg);
	Arg arg;
};

struct binding {
	struct key_combo keys[CHORD_MAX];
	size_t n_keys;
	void (*func)(struct akasha_server *server, const Arg *arg);
	Arg arg;
	char *owned; /* arg string from the config file */
	bool locked; /* also runs while the session is locked */
	bool repeat; /* runs again while the key is held, at the keyboard repeat rate */
};

/* config.c */
extern const uint32_t default_modkey;
extern const float bgcolor[4];
extern const char *const overlay;
extern const bool restrict_egl_vendor;
extern const char *const autostart[];
extern const char *const terminals[];
extern const char *const wallpaper_command;
extern const bool default_wallpaper_behind_overlay;
extern const int border_width;
extern const bool default_fade;
extern const int default_fade_ms;
extern const int default_slide_px;
extern const int default_shelf_budget_mb;
extern const float border_color[4];
extern const int repeat_rate;
extern const int repeat_delay;
extern const struct keybinding keys[];
extern const size_t keys_len;
extern const char *const default_binds[];
extern const char *const status_slots[];

/* main.c */
void alog(const char *fmt, ...);

/* constraint.c */
void constraint_init(struct akasha_server *server);
void constraint_finish(struct akasha_server *server);
/* adjusts a pending cursor move to the active constraint, and false if it must NOT move */
bool constraint_apply(struct akasha_server *server, double *dx, double *dy);

/* supervise.c */
void child_reset_signals(void);
void overlay_start(struct akasha_server *server);
void overlay_stop(struct akasha_server *server);
void overlay_pong(struct akasha_server *server, const char *token);

/* wallpaper.c */
void wallpaper_init(struct akasha_server *server);
void wallpaper_apply(struct akasha_server *server);
pid_t wallpaper_pid(struct akasha_server *server);
void wallpaper_finish(struct akasha_server *server);

/* actions.c */
void spawn(struct akasha_server *server, const Arg *arg);
uint64_t now_msec(void);
void user_activity(struct akasha_server *server);
void idle_inhibit_update(struct akasha_server *server);
bool view_seen(struct akasha_view *view);
const char *launch_new(struct akasha_server *server);
uint64_t launch_claim(struct akasha_server *server, const char *startup_id);
bool launch_still_waiting(struct akasha_server *server, uint64_t launched_msec);
void buffer_toggle(struct akasha_server *server, const Arg *arg);
void buffer_next(struct akasha_server *server, const Arg *arg);
void buffer_prev(struct akasha_server *server, const Arg *arg);
void buffer_kill(struct akasha_server *server, const Arg *arg);
void buffer_kill_force(struct akasha_server *server, const Arg *arg);
void kills_finish(struct akasha_server *server);
void buffer_fullscreen(struct akasha_server *server, const Arg *arg);
void buffer_list_log(struct akasha_server *server, const Arg *arg);
void quit(struct akasha_server *server, const Arg *arg);
void shelf_clear(struct akasha_server *server, const Arg *arg);
void overlay_toggle(struct akasha_server *server, const Arg *arg);
void reload(struct akasha_server *server, const Arg *arg);
void key_unbind(struct akasha_server *server, const Arg *arg);
/* an action that failed says why: akashactl gets it as its error */
void action_fail(struct akasha_server *server, const char *fmt, ...);
const struct action *action_find(const char *name);
const struct action *action_list(size_t *n);
const char *action_name(void (*func)(struct akasha_server *, const Arg *));
size_t combo_describe(struct akasha_server *server, uint32_t mods, xkb_keysym_t sym,
	char *buf, size_t size, bool space_before);
void action_keys(struct akasha_server *server,
	void (*func)(struct akasha_server *, const Arg *), char *buf, size_t size);

/* run.c */
void terminal(struct akasha_server *server, const Arg *arg);
const char *terminal_command(struct akasha_server *server);
void run_or_raise(struct akasha_server *server, const Arg *arg);

/* switcher.c */
void switcher(struct akasha_server *server, const Arg *arg);
void switcher_end(struct akasha_server *server, bool commit);
void switcher_modifiers(struct akasha_server *server, uint32_t mods);
bool switcher_key(struct akasha_server *server, xkb_keysym_t sym);
void switcher_finish(struct akasha_server *server);

/* pane.c */
void split_right(struct akasha_server *server, const Arg *arg);
void split_below(struct akasha_server *server, const Arg *arg);
void pane_close(struct akasha_server *server, const Arg *arg);
void pane_only(struct akasha_server *server, const Arg *arg);
void pane_next(struct akasha_server *server, const Arg *arg);
void pane_swap(struct akasha_server *server, const Arg *arg);
void pane_grow(struct akasha_server *server, const Arg *arg);
void pane_shrink(struct akasha_server *server, const Arg *arg);
void focus_left(struct akasha_server *server, const Arg *arg);
void focus_down(struct akasha_server *server, const Arg *arg);
void focus_up(struct akasha_server *server, const Arg *arg);
void focus_right(struct akasha_server *server, const Arg *arg);
void other_pane(struct akasha_server *server, const Arg *arg);
void pane_dedicate(struct akasha_server *server, const Arg *arg);
struct akasha_pane *pane_for_buffer(struct akasha_server *server);
void pane_buffer_gone(struct akasha_server *server, struct akasha_pane *pane);
struct akasha_pane *pane_first_leaf(struct akasha_pane *pane);
struct akasha_pane *pane_at(struct akasha_server *server, double lx, double ly);
void pane_layout(struct akasha_pane *pane, struct wlr_box box);
void pane_display(struct akasha_pane *pane, struct akasha_view *view);
void pane_output_add(struct akasha_output *output);
void pane_output_remove(struct akasha_output *output);
void pane_forget_view(struct akasha_server *server, struct akasha_view *view);
void pane_saved_finish(struct akasha_server *server);
void layout_undo(struct akasha_server *server, const Arg *arg);
void layout_redo(struct akasha_server *server, const Arg *arg);
void layout_save(struct akasha_server *server, const Arg *arg);
void layout_load(struct akasha_server *server, const Arg *arg);
bool layout_register_key(struct akasha_server *server, xkb_keysym_t sym);
struct akasha_view *buffer_first_hidden(struct akasha_server *server);

/* view.c */
struct akasha_view *view_from_xdg_toplevel(struct wlr_xdg_toplevel *t);
struct wlr_surface *view_surface(struct akasha_view *view);
struct wlr_box view_geometry(struct akasha_view *view);
void view_place(struct akasha_view *view, int x, int y, int w, int h);
void view_set_maximized(struct akasha_view *view);
void view_request_fullscreen(struct akasha_view *view, bool on);
void view_close(struct akasha_view *view);
struct akasha_view *view_root(struct akasha_view *view);
struct akasha_view *buffer_current(struct akasha_server *server);
struct wlr_box primary_box(struct akasha_server *server);
struct wlr_box output_box(struct akasha_output *output);
struct wlr_box output_usable(struct akasha_output *output);
struct wlr_box new_buffer_box(struct akasha_server *server);
void buffer_show(struct akasha_view *buffer);
void view_activate(struct akasha_view *view);
void dialog_center(struct akasha_view *view);
void dialog_offset(struct akasha_view *view, int *dx, int *dy);
void buffer_reposition(struct akasha_view *view);
void arrange(struct akasha_server *server);
void focus_view(struct akasha_server *server, struct akasha_view *view);
void refocus(struct akasha_server *server);
void view_release_children(struct akasha_view *view);
void view_handle_map(struct akasha_view *view);
void view_handle_unmap(struct akasha_view *view);
void view_handle_set_app_id(struct wl_listener *listener, void *data);
void view_handle_set_title(struct wl_listener *listener, void *data);
const char *view_title(struct akasha_view *view);
const char *view_app_id(struct akasha_view *view);
bool view_rule_floats(struct akasha_view *view);
const char *buffer_rename(struct akasha_view *view, const char *name);
struct akasha_view *buffer_by_name(struct akasha_server *server, const char *name);
void view_handle_set_parent(struct wl_listener *listener, void *data);

/* xdg.c */
void popup_create(struct akasha_server *server, struct wlr_xdg_popup *xdg_popup,
	struct wlr_scene_tree *parent_tree);
void xdg_init(struct akasha_server *server);
void xdg_finish(struct akasha_server *server);

/* xwayland.c */
#ifdef XWAYLAND
void xwayland_init(struct akasha_server *server);
void xwayland_finish(struct akasha_server *server);
void xwayland_update_cursor(struct akasha_server *server);
#endif

/* input.c */
void input_init(struct akasha_server *server);
void input_finish(struct akasha_server *server);
void input_cursor_refresh(struct akasha_server *server);
void move_end(struct akasha_server *server);
void bind_repeat_stop(struct akasha_server *server);
void keyboard_enter(struct akasha_server *server, struct wlr_surface *surface, bool bypass_grab);
void input_apply_config(struct akasha_server *server);
void cursor_theme_apply(struct akasha_server *server);

/* layer.c */
void layer_init(struct akasha_server *server);
void layer_finish(struct akasha_server *server);
void layers_arrange(struct akasha_server *server);
const char *layers_backdrop(struct akasha_server *server, int *raised);
bool layers_backdrop_next(struct akasha_server *server);
void layers_output_gone(struct akasha_server *server, struct wlr_output *wo);
/* fade.c */
void fade_switch(struct akasha_server *server, struct akasha_view *from,
	struct akasha_view *to);
void fade_in(struct akasha_server *server, struct wlr_scene_tree *tree, const char *what,
	struct wlr_scene_node *slide, int dx, int dy);
void fade_out(struct akasha_server *server, struct wlr_scene_tree *tree, const char *what,
	int dx, int dy);
void fade_list(struct akasha_server *server, void (*row)(void *data, const char *const *fields, size_t n),
	void *data);
void fade_step(struct akasha_server *server);
void fade_stop(struct akasha_server *server);
void fade_finish(struct akasha_server *server);
void layers_list(struct akasha_server *server,
	void (*each)(void *data, const char *const *fields, size_t n), void *data);

/* session.c */
void session_init(struct akasha_server *server);
void session_finish(struct akasha_server *server);

/* toplevels.c */
void toplevels_init(struct akasha_server *server);
void toplevels_finish(struct akasha_server *server);
void toplevel_add(struct akasha_view *view);
void toplevel_update(struct akasha_view *view);
void toplevel_remove(struct akasha_view *view);
const char *toplevel_identifier(struct akasha_view *view);
void toplevel_set_activated(struct akasha_view *view, bool activated);
void toplevels_sync(struct akasha_server *server);

/* sandbox.c */
void sandbox_init(struct akasha_server *server);
void sandbox_finish(struct akasha_server *server);
bool session_locked(struct akasha_server *server);
void session_lock_arrange(struct akasha_server *server);
void session_lock_refocus(struct akasha_server *server);
void session_notify_activity(struct akasha_server *server);
void session_relative_motion(struct akasha_server *server, uint32_t time_msec,
	double dx, double dy, double udx, double udy);

/* ipc.c */
bool ipc_init(struct akasha_server *server, const char *wayland_display);
void ipc_finish(struct akasha_server *server);
void ipc_event(struct akasha_server *server, const char *const *fields, size_t n);
bool ipc_event_to(struct akasha_server *server, pid_t pid, const char *const *fields, size_t n);

/* output.c */
void output_init(struct akasha_server *server);
void output_finish(struct akasha_server *server);
void output_configure(struct akasha_output *output);
void output_manager_update(struct akasha_server *server);
void output_power(struct akasha_server *server, const Arg *arg);
const char *output_headless_add(struct akasha_server *server, const char *name);
const char *output_headless_remove(struct akasha_server *server, const char *name);

/* config-file.c */
bool config_load(struct akasha_server *server, bool keep_on_error);
uint64_t config_file_hash(void);
bool config_dir(char *path, size_t size);
/* config-watch.c: hot reload */
void config_watch_init(struct akasha_server *server);
void config_watch_finish(struct akasha_server *server);
bool config_unbind(struct akasha_server *server, const char *keys);
void config_finish(struct akasha_server *server);
const struct output_config *config_output(struct akasha_server *server, const char *name);

#endif
