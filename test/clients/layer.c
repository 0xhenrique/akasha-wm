/*
 * akasha-test-layer [-l LAYER] [-e EDGE] [-s SIZE] [-z ZONE] [-o OUTPUT]: a layer-shell bar.
 *   -l LAYER    background, bottom, top (default) or overlay
 *   -e EDGE     top (default), bottom, left or right: the edge it is anchored to
 *   -s SIZE     thickness in pixels (default 30)
 *   -z ZONE     exclusive zone (default SIZE)
 *   -o OUTPUT   on that output (by name) instead of letting akasha pick
 *   -p          open a 200x100 popup below the bar at x 100; prints "popup X Y W H"
 *               and "enter popup|bar" when the pointer enters one
 * Prints "configure W H" for each configure, and "closed" before exiting on closed.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct wl_surface *surface;
static bool closed;
static const char *output_name;
static struct wl_output *output;

static void draw(int w, int h) {
	int stride = w * 4, size = stride * h;
	int fd = memfd_create("akasha-test-layer", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) {
		exit(1);
	}
	uint32_t *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	for (int i = 0; i < size / 4; i++) {
		px[i] = 0xff208020;
	}
	munmap(px, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, w, h);
	wl_surface_commit(surface);
}


/* -p: a popup menu below the bar, and which surface the pointer enters */
static struct xdg_wm_base *wm_base;
static struct wl_seat *seat;
static struct zwlr_layer_surface_v1 *layer_surface;
static struct wl_surface *popup_surface;
static bool want_popup, popup_made;

static void draw_on(struct wl_surface *s, int w, int h, uint32_t color) {
	int stride = w * 4, size = stride * h;
	int fd = memfd_create("akasha-test-layer", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) {
		exit(1);
	}
	uint32_t *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	for (int i = 0; i < size / 4; i++) {
		px[i] = color;
	}
	munmap(px, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(s, buffer, 0, 0);
	wl_surface_damage_buffer(s, 0, 0, w, h);
	wl_surface_commit(s);
}

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial) {
	xdg_wm_base_pong(b, serial);
}

static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void popup_surface_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	xdg_surface_ack_configure(xs, serial);
	draw_on(popup_surface, 200, 100, 0xff802020);
}

static const struct xdg_surface_listener popup_surface_listener = { popup_surface_configure };

static void popup_configure(void *d, struct xdg_popup *p, int32_t x, int32_t y, int32_t w, int32_t h) {
	printf("popup %d %d %d %d\n", x, y, w, h);
	fflush(stdout);
}

static void popup_done(void *d, struct xdg_popup *p) {
}

static void popup_repositioned(void *d, struct xdg_popup *p, uint32_t token) {
}

static const struct xdg_popup_listener popup_listener = {
	popup_configure, popup_done, popup_repositioned,
};

static void popup_make(void) {
	popup_made = true;
	popup_surface = wl_compositor_create_surface(compositor);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm_base, popup_surface);
	xdg_surface_add_listener(xs, &popup_surface_listener, NULL);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(wm_base);
	xdg_positioner_set_size(pos, 200, 100);
	xdg_positioner_set_anchor_rect(pos, 100, 0, 1, 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	struct xdg_popup *popup = xdg_surface_get_popup(xs, NULL, pos);
	xdg_popup_add_listener(popup, &popup_listener, NULL);
	zwlr_layer_surface_v1_get_popup(layer_surface, popup);
	xdg_positioner_destroy(pos);
	wl_surface_commit(popup_surface);
}

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
		wl_fixed_t x, wl_fixed_t y) {
	printf("enter %s\n", s == popup_surface ? "popup" : "bar");
	fflush(stdout);
}

static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
}

static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
}

static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t,
		uint32_t button, uint32_t state) {
}

static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
}

static const struct wl_pointer_listener pointer_listener = {
	ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis,
};
static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
		uint32_t w, uint32_t h) {
	printf("configure %u %u\n", w, h);
	fflush(stdout);
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	draw(w ? w : 1, h ? h : 1);
	if (want_popup && !popup_made) {
		popup_make();
	}
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
	closed = true;
	printf("closed\n");
	fflush(stdout);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	layer_configure, layer_closed,
};

static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw,
		int32_t ph, int32_t sp, const char *make, const char *model, int32_t t) {
}

static void output_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {
}

static void output_done(void *d, struct wl_output *o) {
}

static void output_scale(void *d, struct wl_output *o, int32_t s) {
}

static void output_name_event(void *d, struct wl_output *o, const char *name) {
	if (output_name && !output && strcmp(name, output_name) == 0) {
		output = o;
	}
}

static void output_description(void *d, struct wl_output *o, const char *desc) {
}

static const struct wl_output_listener output_listener = {
	output_geometry, output_mode, output_done, output_scale, output_name_event,
	output_description,
};

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
		layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
	} else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(wm_base, &wm_listener, NULL);
	} else if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	} else if (strcmp(iface, wl_output_interface.name) == 0 && output_name && version >= 4) {
		struct wl_output *o = wl_registry_bind(r, name, &wl_output_interface, 4);
		wl_output_add_listener(o, &output_listener, NULL);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char *argv[]) {
	const char *layer_name = "top", *edge = "top";
	int size = 30, zone = -2;
	int c;
	while ((c = getopt(argc, argv, "l:e:s:z:o:p")) != -1) {
		switch (c) {
		case 'l': layer_name = optarg; break;
		case 'e': edge = optarg; break;
		case 's': size = atoi(optarg); break;
		case 'z': zone = atoi(optarg); break;
		case 'o': output_name = optarg; break;
		case 'p': want_popup = true; break;
		default: return 2;
		}
	}
	if (zone == -2) {
		zone = size;
	}
	static const char *const layers[] = { "background", "bottom", "top", "overlay" };
	int layer = -1;
	for (int i = 0; i < 4; i++) {
		if (strcmp(layer_name, layers[i]) == 0) {
			layer = i;
		}
	}
	uint32_t T = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, B = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
		L = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, R = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
	uint32_t anchor;
	bool vertical = false;
	if (strcmp(edge, "top") == 0) {
		anchor = T | L | R;
	} else if (strcmp(edge, "bottom") == 0) {
		anchor = B | L | R;
	} else if (strcmp(edge, "left") == 0) {
		anchor = L | T | B;
		vertical = true;
	} else if (strcmp(edge, "right") == 0) {
		anchor = R | T | B;
		vertical = true;
	} else {
		return 2;
	}
	if (layer < 0) {
		return 2;
	}

	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !layer_shell) {
		fprintf(stderr, "test-layer: missing globals\n");
		return 1;
	}
	if (output_name) {
		wl_display_roundtrip(display); /* output names */
		if (!output) {
			fprintf(stderr, "test-layer: no output %s\n", output_name);
			return 1;
		}
	}
	if (want_popup && seat) {
		wl_pointer_add_listener(wl_seat_get_pointer(seat), &pointer_listener, NULL);
	}
	surface = wl_compositor_create_surface(compositor);
	struct zwlr_layer_surface_v1 *ls = layer_surface = zwlr_layer_shell_v1_get_layer_surface(layer_shell,
		surface, output, layer, "akasha-test-layer");
	zwlr_layer_surface_v1_add_listener(ls, &layer_listener, NULL);
	zwlr_layer_surface_v1_set_anchor(ls, anchor);
	zwlr_layer_surface_v1_set_size(ls, vertical ? size : 0, vertical ? 0 : size);
	zwlr_layer_surface_v1_set_exclusive_zone(ls, zone);
	wl_surface_commit(surface);
	while (!closed && wl_display_dispatch(display) != -1) {
	}
	return 0;
}
