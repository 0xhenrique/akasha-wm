/*
 * akasha-test-layer [-l LAYER] [-e EDGE] [-s SIZE] [-z ZONE] [-o OUTPUT]: a layer-shell bar.
 *   -l LAYER    background, bottom, top (default) or overlay
 *   -e EDGE     top (default), bottom, left or right: the edge it is anchored to
 *   -s SIZE     thickness in pixels (default 30)
 *   -z ZONE     exclusive zone (default SIZE)
 *   -o OUTPUT   on that output (by name) instead of letting akasha pick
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

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
		uint32_t w, uint32_t h) {
	printf("configure %u %u\n", w, h);
	fflush(stdout);
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	draw(w ? w : 1, h ? h : 1);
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
	while ((c = getopt(argc, argv, "l:e:s:z:o:")) != -1) {
		switch (c) {
		case 'l': layer_name = optarg; break;
		case 'e': edge = optarg; break;
		case 's': size = atoi(optarg); break;
		case 'z': zone = atoi(optarg); break;
		case 'o': output_name = optarg; break;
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
	surface = wl_compositor_create_surface(compositor);
	struct zwlr_layer_surface_v1 *ls = zwlr_layer_shell_v1_get_layer_surface(layer_shell,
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
