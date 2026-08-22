/*
 * akasha-test-power get|on|off: wlr-output-power-management client. Sets every
 * output on or off (or nothing), then prints "NAME on|off" for each.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include "wlr-output-power-management-unstable-v1-client-protocol.h"

struct output {
	struct wl_output *wl;
	char name[64];
	int mode; /* -1 unknown */
};

static struct zwlr_output_power_manager_v1 *manager;
static struct output outputs[8];
static int n_outputs;

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw,
		int32_t ph, int32_t sp, const char *make, const char *model, int32_t t) {
}

static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {
}

static void out_done(void *d, struct wl_output *o) {
}

static void out_scale(void *d, struct wl_output *o, int32_t s) {
}

static void out_name(void *d, struct wl_output *o, const char *name) {
	struct output *out = d;
	snprintf(out->name, sizeof(out->name), "%s", name);
}

static void out_description(void *d, struct wl_output *o, const char *desc) {
}

static const struct wl_output_listener output_listener = {
	out_geometry, out_mode, out_done, out_scale, out_name, out_description,
};

static void power_mode(void *d, struct zwlr_output_power_v1 *p, uint32_t mode) {
	struct output *out = d;
	out->mode = mode;
}

static void power_failed(void *d, struct zwlr_output_power_v1 *p) {
	struct output *out = d;
	fprintf(stderr, "power: %s failed\n", out->name);
	out->mode = -1;
}

static const struct zwlr_output_power_v1_listener power_listener = { power_mode, power_failed };

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_output_interface.name) == 0 && n_outputs < 8 && version >= 4) {
		struct output *out = &outputs[n_outputs++];
		out->mode = -1;
		out->wl = wl_registry_bind(r, name, &wl_output_interface, 4);
		wl_output_add_listener(out->wl, &output_listener, out);
	} else if (strcmp(iface, zwlr_output_power_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &zwlr_output_power_manager_v1_interface, 1);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char *argv[]) {
	if (argc != 2 || (strcmp(argv[1], "get") && strcmp(argv[1], "on") && strcmp(argv[1], "off"))) {
		fprintf(stderr, "usage: akasha-test-power get|on|off\n");
		return 2;
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	wl_display_roundtrip(display);
	if (!manager) {
		fprintf(stderr, "power: output power management unsupported\n");
		return 1;
	}
	struct zwlr_output_power_v1 *power[8];
	for (int i = 0; i < n_outputs; i++) {
		power[i] = zwlr_output_power_manager_v1_get_output_power(manager, outputs[i].wl);
		zwlr_output_power_v1_add_listener(power[i], &power_listener, &outputs[i]);
	}
	wl_display_roundtrip(display);
	if (strcmp(argv[1], "get") != 0) {
		for (int i = 0; i < n_outputs; i++) {
			zwlr_output_power_v1_set_mode(power[i], strcmp(argv[1], "on") == 0 ?
				ZWLR_OUTPUT_POWER_V1_MODE_ON : ZWLR_OUTPUT_POWER_V1_MODE_OFF);
		}
		wl_display_roundtrip(display);
		wl_display_roundtrip(display);
	}
	int status = 0;
	for (int i = 0; i < n_outputs; i++) {
		printf("%s %s\n", outputs[i].name, outputs[i].mode == 1 ? "on" :
			outputs[i].mode == 0 ? "off" : "unknown");
		status |= outputs[i].mode < 0;
	}
	return status;
}
