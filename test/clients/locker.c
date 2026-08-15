/*
 * akasha-test-locker SECONDS: locks the session, paints every output, and
 * unlocks after SECONDS. With 0 it exits without unlocking. Prints "key CODE"
 * for every key pressed while it holds the keyboard.
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "ext-session-lock-v1-client-protocol.h"

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct ext_session_lock_manager_v1 *manager;
static struct wl_output *outputs[8];
static int n_outputs;
static bool locked, finished;
static struct wl_seat *seat;
static struct wl_keyboard *keyboard;

static void kb_keymap(void *d, struct wl_keyboard *kb, uint32_t format, int32_t fd, uint32_t size) {
	close(fd);
}

static void kb_enter(void *d, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *s,
		struct wl_array *keys) {
}

static void kb_leave(void *d, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *s) {
}

static void kb_key(void *d, struct wl_keyboard *kb, uint32_t serial, uint32_t time,
		uint32_t key, uint32_t state) {
	if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		printf("key %u\n", key);
		fflush(stdout);
	}
}

static void kb_modifiers(void *d, struct wl_keyboard *kb, uint32_t serial, uint32_t dep,
		uint32_t lat, uint32_t lock, uint32_t group) {
}

static const struct wl_keyboard_listener keyboard_listener = {
	kb_keymap, kb_enter, kb_leave, kb_key, kb_modifiers,
};

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
		keyboard = wl_seat_get_keyboard(s);
		wl_keyboard_add_listener(keyboard, &keyboard_listener, NULL);
	}
}

static const struct wl_seat_listener seat_listener = { seat_caps };

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, wl_output_interface.name) == 0 && n_outputs < 8) {
		outputs[n_outputs++] = wl_registry_bind(r, name, &wl_output_interface, 1);
	} else if (strcmp(iface, ext_session_lock_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
	} else if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
		wl_seat_add_listener(seat, &seat_listener, NULL);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

static void lock_surface_configure(void *data, struct ext_session_lock_surface_v1 *ls,
		uint32_t serial, uint32_t w, uint32_t h) {
	struct wl_surface *surface = data;
	ext_session_lock_surface_v1_ack_configure(ls, serial);
	int stride = w * 4, size = stride * h;
	int fd = memfd_create("locker", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) {
		exit(1);
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride,
		WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, w, h);
	wl_surface_commit(surface);
}

static const struct ext_session_lock_surface_v1_listener lock_surface_listener = {
	lock_surface_configure,
};

static void handle_locked(void *d, struct ext_session_lock_v1 *lock) {
	locked = true;
	printf("locked\n");
	fflush(stdout);
}

static void handle_finished(void *d, struct ext_session_lock_v1 *lock) {
	finished = true;
	printf("denied\n");
	fflush(stdout);
}

static const struct ext_session_lock_v1_listener lock_listener = { handle_locked, handle_finished };

int main(int argc, char *argv[]) {
	int seconds = argc > 1 ? atoi(argv[1]) : 1;
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!manager) {
		fprintf(stderr, "locker: session lock unsupported\n");
		return 1;
	}
	struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(manager);
	ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
	for (int i = 0; i < n_outputs; i++) {
		struct wl_surface *surface = wl_compositor_create_surface(compositor);
		struct ext_session_lock_surface_v1 *ls =
			ext_session_lock_v1_get_lock_surface(lock, surface, outputs[i]);
		ext_session_lock_surface_v1_add_listener(ls, &lock_surface_listener, surface);
	}
	while (!locked && !finished && wl_display_dispatch(display) != -1) {
	}
	if (finished) {
		return 1;
	}
	if (seconds == 0) {
		printf("exiting without unlock\n");
		return 0;
	}
	struct timespec end;
	clock_gettime(CLOCK_MONOTONIC, &end);
	end.tv_sec += seconds;
	for (;;) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (now.tv_sec > end.tv_sec || (now.tv_sec == end.tv_sec && now.tv_nsec >= end.tv_nsec)) {
			break;
		}
		wl_display_roundtrip(display);
		usleep(50000);
	}
	ext_session_lock_v1_unlock_and_destroy(lock);
	wl_display_roundtrip(display);
	printf("unlocked\n");
	return 0;
}
