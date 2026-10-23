/*
 * akasha-test-vptr: virtual pointer driven by stdin lines:
 *   abs X Y      (in a 1280x720 extent)
 *   move DX DY   (relative)
 *   press / release
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

static struct zwlr_virtual_pointer_manager_v1 *manager;
static struct wl_seat *seat;

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
	} else if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

static uint32_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int main(void) {
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!manager || !seat) {
		fprintf(stderr, "vptr: virtual pointer unsupported\n");
		return 1;
	}
	struct zwlr_virtual_pointer_v1 *p =
		zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager, seat);
	wl_display_roundtrip(display);
	char line[128];
	while (fgets(line, sizeof(line), stdin)) {
		int x, y;
		if (sscanf(line, "abs %d %d", &x, &y) == 2) {
			zwlr_virtual_pointer_v1_motion_absolute(p, now_ms(), x, y, 1280, 720);
		} else if (sscanf(line, "move %d %d", &x, &y) == 2) {
			zwlr_virtual_pointer_v1_motion(p, now_ms(), wl_fixed_from_int(x), wl_fixed_from_int(y));
		} else if (strncmp(line, "press", 5) == 0) {
			zwlr_virtual_pointer_v1_button(p, now_ms(), 272, WL_POINTER_BUTTON_STATE_PRESSED);
		} else if (strncmp(line, "release", 7) == 0) {
			zwlr_virtual_pointer_v1_button(p, now_ms(), 272, WL_POINTER_BUTTON_STATE_RELEASED);
		} else if (sscanf(line, "wheel %d", &x) == 1) {
			/* x clicks, down if positive */
			zwlr_virtual_pointer_v1_axis_source(p, WL_POINTER_AXIS_SOURCE_WHEEL);
			zwlr_virtual_pointer_v1_axis_discrete(p, now_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL,
				wl_fixed_from_int(15 * x), x);
		} else {
			continue;
		}
		zwlr_virtual_pointer_v1_frame(p);
		wl_display_roundtrip(display);
	}
	return 0;
}
