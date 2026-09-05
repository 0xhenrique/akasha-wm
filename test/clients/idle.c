/*
 * akasha-test-idle TIMEOUT_MS: ext-idle-notify client; prints "idle" and
 * "resumed" as they happen.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include "ext-idle-notify-v1-client-protocol.h"

static struct wl_seat *seat;
static struct ext_idle_notifier_v1 *notifier;

static void say(const char *msg) {
	printf("%s\n", msg);
	fflush(stdout);
}

static void idled(void *d, struct ext_idle_notification_v1 *n) {
	say("idle");
}

static void resumed(void *d, struct ext_idle_notification_v1 *n) {
	say("resumed");
}

static const struct ext_idle_notification_v1_listener notification_listener = { idled, resumed };

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	} else if (strcmp(iface, ext_idle_notifier_v1_interface.name) == 0) {
		notifier = wl_registry_bind(r, name, &ext_idle_notifier_v1_interface, 1);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char *argv[]) {
	if (argc != 2) {
		fprintf(stderr, "usage: akasha-test-idle TIMEOUT_MS\n");
		return 2;
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!seat || !notifier) {
		fprintf(stderr, "test-idle: missing globals\n");
		return 1;
	}
	struct ext_idle_notification_v1 *n =
		ext_idle_notifier_v1_get_idle_notification(notifier, atoi(argv[1]), seat);
	ext_idle_notification_v1_add_listener(n, &notification_listener, NULL);
	while (wl_display_dispatch(display) != -1) {
	}
	return 0;
}
