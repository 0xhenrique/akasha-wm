/*
 * akasha-test-window: an xdg toplevel for tests.
 *   -a APP_ID   app id (default "test-window"); -n for none
 *   -t TITLE    title; -u TITLE changes it to TITLE a second after mapping
 *   -d          also open a child dialog (parent set)
 *   -S WxH      with -d: the dialog's size
 *   -L          also open a second window "late" that becomes a dialog of the
 *               first a second after mapping (prints "parented")
 *   -f WxH      fixed size (min = max)
 *   -s          drag source: pressing the button starts a text/uri-list drag
 *   -r          drop target: accepts text/uri-list, prints "DROPPED <data>"
 *   -l          lock the pointer; -c WxH confine it to a region at 0,0
 *               (prints constraint events, "motion X Y" and "relative DX DY")
 *   -D          ask for server-side decorations (xdg-decoration)
 *   -o          with -D: destroy the toplevel before its decoration (a protocol error)
 *   -p          open a popup anchored at the bottom-right corner, flipping when
 *               constrained; prints "popup X Y W H inside|outside" (of the window)
 *   -v          print "configure W H [fullscreen] [activated] [suspended]" on each configure
 *               and "enter main|dialog X Y" when the pointer enters a window,
 *               "button pressed|released" for buttons
 *   -F WHEN     ask to be fullscreen "before" mapping or "after"; "toggle" asks
 *               after mapping and takes it back a second later
 *   -w SECS     wait before connecting, like a slow app
 *   -A SECS     SECS after mapping, activate with $XDG_ACTIVATION_TOKEN (like GTK)
 *   -I          hold an idle inhibitor on the window (like a video player)
 *   -k          print "kbd-enter KEYS..." and "key CODE pressed|released"
 *   -T          hung app: ignore close requests and SIGTERM
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct wl_seat *seat;
static struct wl_data_device_manager *ddm;
static struct wl_data_device *data_device;
static bool source_mode, target_mode;
static struct wl_data_offer *offer;
static int fixed_w, fixed_h;
static int dialog_w, dialog_h;
static struct zwp_pointer_constraints_v1 *constraints;
static struct zwp_relative_pointer_manager_v1 *relative_manager;
static bool lock_mode;
static int confine_w, confine_h;
static struct zxdg_decoration_manager_v1 *deco_manager;
static struct xdg_activation_v1 *activation;
static struct zwp_idle_inhibit_manager_v1 *inhibit_manager;
static bool decorate;
static struct zxdg_toplevel_decoration_v1 *decoration;

struct window {
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	int w, h;
	uint32_t color;
	bool closed;
};

static struct window main_window, dialog, popup;
static bool verbose;
static bool stubborn; /* -T */
static const char *fullscreen_when; /* -F before|after */

static void say(const char *msg) {
	printf("%s\n", msg);
	fflush(stdout);
}

static void draw(struct window *win) {
	int w = win->w > 0 ? win->w : (fixed_w ? fixed_w : 320);
	int h = win->h > 0 ? win->h : (fixed_h ? fixed_h : 240);
	int stride = w * 4, size = stride * h;
	int fd = memfd_create("test-window", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) {
		exit(1);
	}
	uint32_t *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	for (int i = 0; i < size / 4; i++) {
		px[i] = win->color;
	}
	munmap(px, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride,
		WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(win->surface, buffer, 0, 0);
	wl_surface_damage_buffer(win->surface, 0, 0, w, h);
	wl_surface_commit(win->surface);
}

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h,
		struct wl_array *states) {
	struct window *win = data;
	if (verbose && win == &main_window) {
		char line[128];
		int n = snprintf(line, sizeof(line), "configure %d %d", w, h);
		uint32_t *s;
		wl_array_for_each(s, states) {
			const char *name = *s == XDG_TOPLEVEL_STATE_FULLSCREEN ? "fullscreen" :
				*s == XDG_TOPLEVEL_STATE_ACTIVATED ? "activated" :
				*s == XDG_TOPLEVEL_STATE_SUSPENDED ? "suspended" : NULL;
			if (name && n < (int)sizeof(line)) {
				n += snprintf(line + n, sizeof(line) - n, " %s", name);
			}
		}
		say(line);
	}
	win->w = fixed_w ? fixed_w : w;
	win->h = fixed_h ? fixed_h : h;
	if (win == &dialog && dialog_w) {
		win->w = dialog_w;
		win->h = dialog_h;
	}
}

static void toplevel_close(void *data, struct xdg_toplevel *t) {
	struct window *win = data;
	win->closed = !stubborn;
}

static void toplevel_bounds(void *data, struct xdg_toplevel *t, int32_t w, int32_t h) {
}

static void toplevel_caps(void *data, struct xdg_toplevel *t, struct wl_array *caps) {
	if (!verbose || data != &main_window) {
		return;
	}
	char line[128] = "wm-caps";
	uint32_t *c;
	wl_array_for_each(c, caps) {
		const char *name = *c == XDG_TOPLEVEL_WM_CAPABILITIES_WINDOW_MENU ? " window-menu" :
			*c == XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE ? " maximize" :
			*c == XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN ? " fullscreen" :
			*c == XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE ? " minimize" : " ?";
		strncat(line, name, sizeof(line) - strlen(line) - 1);
	}
	say(line);
}

static const struct xdg_toplevel_listener toplevel_listener = {
	toplevel_configure, toplevel_close, toplevel_bounds, toplevel_caps,
};

static void surface_configure(void *data, struct xdg_surface *s, uint32_t serial) {
	xdg_surface_ack_configure(s, serial);
	draw(data);
}

static const struct xdg_surface_listener surface_listener = { surface_configure };

static void ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = { ping };

static void decoration_configure(void *data, struct zxdg_toplevel_decoration_v1 *d, uint32_t mode) {
}

static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = {
	decoration_configure,
};

static void window_create(struct window *win, struct window *parent, const char *app_id,
		const char *title, uint32_t color) {
	win->color = color;
	win->surface = wl_compositor_create_surface(compositor);
	win->xdg_surface = xdg_wm_base_get_xdg_surface(wm_base, win->surface);
	xdg_surface_add_listener(win->xdg_surface, &surface_listener, win);
	win->toplevel = xdg_surface_get_toplevel(win->xdg_surface);
	xdg_toplevel_add_listener(win->toplevel, &toplevel_listener, win);
	if (parent) {
		xdg_toplevel_set_parent(win->toplevel, parent->toplevel);
	}
	if (app_id) {
		xdg_toplevel_set_app_id(win->toplevel, app_id);
	}
	if (title) {
		xdg_toplevel_set_title(win->toplevel, title);
	}
	if (fixed_w && !parent) {
		xdg_toplevel_set_min_size(win->toplevel, fixed_w, fixed_h);
		xdg_toplevel_set_max_size(win->toplevel, fixed_w, fixed_h);
	}
	/* must exist before the first commit */
	if (decorate && !parent) {
		decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(deco_manager,
			win->toplevel);
		zxdg_toplevel_decoration_v1_add_listener(decoration, &decoration_listener, NULL);
		zxdg_toplevel_decoration_v1_set_mode(decoration,
			ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
	if (!parent && fullscreen_when && strcmp(fullscreen_when, "before") == 0) {
		xdg_toplevel_set_fullscreen(win->toplevel, NULL);
	}
	wl_surface_commit(win->surface);
}

/* popup */

static void popup_configure(void *data, struct xdg_popup *p, int32_t x, int32_t y,
		int32_t w, int32_t h) {
	popup.w = w;
	popup.h = h;
	bool inside = x >= 0 && y >= 0 && x + w <= main_window.w && y + h <= main_window.h;
	printf("popup %d %d %d %d %s\n", x, y, w, h, inside ? "inside" : "outside");
	fflush(stdout);
}

static void popup_done(void *data, struct xdg_popup *p) {
}

static void popup_repositioned(void *data, struct xdg_popup *p, uint32_t token) {
}

static const struct xdg_popup_listener popup_listener = {
	popup_configure, popup_done, popup_repositioned,
};

static void popup_create(void) {
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(wm_base);
	xdg_positioner_set_size(pos, 200, 150);
	xdg_positioner_set_anchor_rect(pos, main_window.w - 20, main_window.h - 20, 10, 10);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos,
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	popup.color = 0xff603030;
	popup.surface = wl_compositor_create_surface(compositor);
	popup.xdg_surface = xdg_wm_base_get_xdg_surface(wm_base, popup.surface);
	xdg_surface_add_listener(popup.xdg_surface, &surface_listener, &popup);
	struct xdg_popup *p = xdg_surface_get_popup(popup.xdg_surface, main_window.xdg_surface, pos);
	xdg_popup_add_listener(p, &popup_listener, NULL);
	xdg_positioner_destroy(pos);
	wl_surface_commit(popup.surface);
}

/* drag source */

static void src_target(void *d, struct wl_data_source *s, const char *mime) {
}

static void src_send(void *d, struct wl_data_source *s, const char *mime, int32_t fd) {
	const char *uri = "file:///tmp/akasha-test.txt\r\n";
	if (write(fd, uri, strlen(uri)) < 0) {
		perror("write");
	}
	close(fd);
	say("source: sent");
}

static void src_cancelled(void *d, struct wl_data_source *s) {
	say("source: cancelled");
	wl_data_source_destroy(s);
}

static void src_dropped(void *d, struct wl_data_source *s) {
	say("source: dropped");
}

static void src_finished(void *d, struct wl_data_source *s) {
	say("source: finished");
	wl_data_source_destroy(s);
}

static void src_action(void *d, struct wl_data_source *s, uint32_t action) {
}

static const struct wl_data_source_listener source_listener = {
	src_target, src_send, src_cancelled, src_dropped, src_finished, src_action,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
		wl_fixed_t x, wl_fixed_t y) {
	if (verbose && (s == main_window.surface || s == dialog.surface)) {
		printf("enter %s %d %d\n", s == main_window.surface ? "main" : "dialog",
			wl_fixed_to_int(x), wl_fixed_to_int(y));
		fflush(stdout);
	}
}

static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
}

static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	if (lock_mode || confine_w) {
		printf("motion %d %d\n", wl_fixed_to_int(x), wl_fixed_to_int(y));
		fflush(stdout);
	}
}

static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time,
		uint32_t button, uint32_t state) {
	if (verbose) {
		printf("button %s\n", state == WL_POINTER_BUTTON_STATE_PRESSED ? "pressed" : "released");
		fflush(stdout);
	}
	if (!source_mode || state != WL_POINTER_BUTTON_STATE_PRESSED) {
		return;
	}
	struct wl_data_source *source = wl_data_device_manager_create_data_source(ddm);
	wl_data_source_add_listener(source, &source_listener, NULL);
	wl_data_source_offer(source, "text/uri-list");
	wl_data_source_set_actions(source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	wl_data_device_start_drag(data_device, source, main_window.surface, NULL, serial);
	say("source: drag started");
}

static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
}

static void ptr_frame(void *d, struct wl_pointer *p) {
}

static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) {
}

static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) {
}

static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {
}

static const struct wl_pointer_listener pointer_listener = {
	ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis,
	ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete,
};

/* -k: keyboard events */

static void kbd_keymap(void *d, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size) {
	close(fd);
}

static void kbd_enter(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s,
		struct wl_array *keys) {
	if (s != main_window.surface) {
		return;
	}
	char line[256] = "kbd-enter";
	size_t n = strlen(line);
	uint32_t *key;
	wl_array_for_each(key, keys) {
		n += snprintf(line + n, n < sizeof(line) ? sizeof(line) - n : 0, " %u", *key);
	}
	say(line);
}

static void kbd_leave(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
}

static void kbd_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time,
		uint32_t key, uint32_t state) {
	printf("key %u %s\n", key, state == WL_KEYBOARD_KEY_STATE_PRESSED ? "pressed" : "released");
	fflush(stdout);
}

static void kbd_modifiers(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t dep,
		uint32_t lat, uint32_t lock, uint32_t group) {
}

static void kbd_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
}

static const struct wl_keyboard_listener keyboard_listener = {
	kbd_keymap, kbd_enter, kbd_leave, kbd_key, kbd_modifiers, kbd_repeat,
};

/* drop target */

static void offer_mime(void *d, struct wl_data_offer *o, const char *mime) {
}

static void offer_source_actions(void *d, struct wl_data_offer *o, uint32_t a) {
}

static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) {
}

static const struct wl_data_offer_listener offer_listener = {
	offer_mime, offer_source_actions, offer_action,
};

static void dd_data_offer(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	wl_data_offer_add_listener(o, &offer_listener, NULL);
}

static void dd_enter(void *d, struct wl_data_device *dev, uint32_t serial,
		struct wl_surface *s, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
	if (offer && offer != o) {
		wl_data_offer_destroy(offer);
	}
	offer = o;
	if (!o) {
		return;
	}
	if (target_mode) {
		wl_data_offer_accept(o, serial, "text/uri-list");
		wl_data_offer_set_actions(o, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
			WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
		say("target: entered");
	} else {
		wl_data_offer_accept(o, serial, NULL);
	}
}

static void dd_leave(void *d, struct wl_data_device *dev) {
	if (offer) {
		wl_data_offer_destroy(offer);
		offer = NULL;
	}
}

static void dd_motion(void *d, struct wl_data_device *dev, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
}

static void dd_drop(void *d, struct wl_data_device *dev) {
	if (!target_mode || !offer) {
		return;
	}
	struct wl_data_offer *o = offer;
	offer = NULL;
	int fds[2];
	if (pipe(fds) < 0) {
		return;
	}
	wl_data_offer_receive(o, "text/uri-list", fds[1]);
	close(fds[1]);
	wl_display_flush(wl_proxy_get_display((struct wl_proxy *)dev));
	char buf[512] = { 0 };
	ssize_t n = read(fds[0], buf, sizeof(buf) - 1);
	close(fds[0]);
	if (n > 0) {
		buf[strcspn(buf, "\r\n")] = '\0';
	}
	printf("DROPPED %s\n", buf);
	fflush(stdout);
	wl_data_offer_finish(o);
	wl_data_offer_destroy(o);
}

static void dd_selection(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	if (o) {
		wl_data_offer_destroy(o);
	}
}

static const struct wl_data_device_listener data_device_listener = {
	dd_data_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection,
};

static void relative_motion(void *d, struct zwp_relative_pointer_v1 *rp, uint32_t hi,
		uint32_t lo, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t udx, wl_fixed_t udy) {
	printf("relative %d %d\n", wl_fixed_to_int(dx), wl_fixed_to_int(dy));
	fflush(stdout);
}

static const struct zwp_relative_pointer_v1_listener relative_listener = { relative_motion };

static void constraint_on(void *d, void *c) {
	say("constraint: activated");
}

static void constraint_off(void *d, void *c) {
	say("constraint: deactivated");
}

static const struct zwp_locked_pointer_v1_listener locked_listener = {
	(void *)constraint_on, (void *)constraint_off,
};

static const struct zwp_confined_pointer_v1_listener confined_listener = {
	(void *)constraint_on, (void *)constraint_off,
};

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, version < 6 ? version : 6);
		xdg_wm_base_add_listener(wm_base, &wm_base_listener, NULL);
	} else if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, version < 5 ? version : 5);
	} else if (strcmp(iface, wl_data_device_manager_interface.name) == 0) {
		ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, 3);
	} else if (strcmp(iface, zwp_pointer_constraints_v1_interface.name) == 0) {
		constraints = wl_registry_bind(r, name, &zwp_pointer_constraints_v1_interface, 1);
	} else if (strcmp(iface, zwp_relative_pointer_manager_v1_interface.name) == 0) {
		relative_manager = wl_registry_bind(r, name,
			&zwp_relative_pointer_manager_v1_interface, 1);
	} else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
		deco_manager = wl_registry_bind(r, name, &zxdg_decoration_manager_v1_interface, 1);
	} else if (strcmp(iface, xdg_activation_v1_interface.name) == 0) {
		activation = wl_registry_bind(r, name, &xdg_activation_v1_interface, 1);
	} else if (strcmp(iface, zwp_idle_inhibit_manager_v1_interface.name) == 0) {
		inhibit_manager = wl_registry_bind(r, name, &zwp_idle_inhibit_manager_v1_interface, 1);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char *argv[]) {
	const char *app_id = "test-window", *title = NULL, *new_title = NULL;
	bool with_dialog = false, orphan = false, with_popup = false, late_dialog = false;
	double start_delay = 0, activate_after = -1;
	bool inhibit = false, keys = false;
	int c;
	while ((c = getopt(argc, argv, "a:nt:u:dLS:f:srlc:DopvF:w:A:IkT")) != -1) {
		switch (c) {
		case 'a': app_id = optarg; break;
		case 'n': app_id = NULL; break;
		case 't': title = optarg; break;
		case 'u': new_title = optarg; break;
		case 'd': with_dialog = true; break;
		case 'L': late_dialog = true; break;
		case 'S':
			if (sscanf(optarg, "%dx%d", &dialog_w, &dialog_h) != 2) {
				return 2;
			}
			break;
		case 'f':
			if (sscanf(optarg, "%dx%d", &fixed_w, &fixed_h) != 2) {
				return 2;
			}
			break;
		case 's': source_mode = true; break;
		case 'r': target_mode = true; break;
		case 'l': lock_mode = true; break;
		case 'c':
			if (sscanf(optarg, "%dx%d", &confine_w, &confine_h) != 2) {
				return 2;
			}
			break;
		case 'D': decorate = true; break;
		case 'o': orphan = true; break;
		case 'p': with_popup = true; break;
		case 'v': verbose = true; break;
		case 'F': fullscreen_when = optarg; break;
		case 'w': start_delay = atof(optarg); break;
		case 'A': activate_after = atof(optarg); break;
		case 'I': inhibit = true; break;
		case 'k': keys = true; break;
		case 'T': stubborn = true; signal(SIGTERM, SIG_IGN); break;
		default: return 2;
		}
	}

	if (start_delay > 0) {
		usleep(start_delay * 1e6);
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		fprintf(stderr, "test-window: no display\n");
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !wm_base || !seat || !ddm || (decorate && !deco_manager)) {
		fprintf(stderr, "test-window: missing globals\n");
		return 1;
	}
	data_device = wl_data_device_manager_get_data_device(ddm, seat);
	wl_data_device_add_listener(data_device, &data_device_listener, NULL);
	struct wl_pointer *pointer = wl_seat_get_pointer(seat);
	wl_pointer_add_listener(pointer, &pointer_listener, NULL);
	if (keys) {
		wl_keyboard_add_listener(wl_seat_get_keyboard(seat), &keyboard_listener, NULL);
	}

	window_create(&main_window, NULL, app_id, title, source_mode ? 0xff306030 : 0xff303060);
	if ((lock_mode || confine_w) && (!constraints || !relative_manager)) {
		fprintf(stderr, "test-window: pointer constraints unsupported\n");
		return 1;
	}
	if (relative_manager) {
		struct zwp_relative_pointer_v1 *rp =
			zwp_relative_pointer_manager_v1_get_relative_pointer(relative_manager, pointer);
		zwp_relative_pointer_v1_add_listener(rp, &relative_listener, NULL);
	}
	if (lock_mode) {
		struct zwp_locked_pointer_v1 *lp = zwp_pointer_constraints_v1_lock_pointer(constraints,
			main_window.surface, pointer, NULL,
			ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
		zwp_locked_pointer_v1_add_listener(lp, &locked_listener, NULL);
	} else if (confine_w) {
		struct wl_region *region = wl_compositor_create_region(compositor);
		wl_region_add(region, 0, 0, confine_w, confine_h);
		struct zwp_confined_pointer_v1 *cp = zwp_pointer_constraints_v1_confine_pointer(
			constraints, main_window.surface, pointer, region,
			ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
		wl_region_destroy(region);
		zwp_confined_pointer_v1_add_listener(cp, &confined_listener, NULL);
	}
	if (with_dialog) {
		wl_display_roundtrip(display);
		window_create(&dialog, &main_window, app_id, "dialog", 0xff606030);
	}
	if (late_dialog) {
		wl_display_roundtrip(display);
		window_create(&dialog, NULL, "late", "late", 0xff606030);
		wl_display_roundtrip(display);
		wl_display_roundtrip(display);
		sleep(1);
		xdg_toplevel_set_parent(dialog.toplevel, main_window.toplevel);
		wl_display_roundtrip(display);
		say("parented");
	}
	if (with_popup) {
		/* the window is configured and drawn after two roundtrips */
		wl_display_roundtrip(display);
		wl_display_roundtrip(display);
		popup_create();
	}
	if (orphan && decoration) {
		wl_display_roundtrip(display);
		wl_display_roundtrip(display);
		sleep(1);
		xdg_toplevel_destroy(main_window.toplevel);
		/* akasha answers with the orphaned protocol error */
		wl_display_roundtrip(display);
		say("orphaned");
		return 0;
	}
	if (inhibit) {
		if (!inhibit_manager) {
			fprintf(stderr, "test-window: idle inhibit unsupported\n");
			return 1;
		}
		zwp_idle_inhibit_manager_v1_create_inhibitor(inhibit_manager, main_window.surface);
		wl_display_roundtrip(display);
	}
	if (activate_after >= 0) {
		const char *token = getenv("XDG_ACTIVATION_TOKEN");
		if (!token || !activation) {
			say("no token");
		} else {
			wl_display_roundtrip(display);
			wl_display_roundtrip(display);
			usleep(activate_after * 1e6);
			xdg_activation_v1_activate(activation, token, main_window.surface);
			wl_display_roundtrip(display);
			say("activated");
		}
	}
	if (fullscreen_when && strcmp(fullscreen_when, "before") != 0) {
		wl_display_roundtrip(display);
		wl_display_roundtrip(display);
		xdg_toplevel_set_fullscreen(main_window.toplevel, NULL);
		wl_display_roundtrip(display);
		if (strcmp(fullscreen_when, "toggle") == 0) {
			sleep(1);
			xdg_toplevel_unset_fullscreen(main_window.toplevel);
			wl_display_roundtrip(display);
		}
	}
	if (new_title) {
		wl_display_roundtrip(display);
		sleep(1);
		xdg_toplevel_set_title(main_window.toplevel, new_title);
		wl_surface_commit(main_window.surface);
	}
	while (!main_window.closed && wl_display_dispatch(display) != -1) {
	}
	return 0;
}
