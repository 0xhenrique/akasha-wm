/*
 * akasha-test-vkbd: types through zwp_virtual_keyboard_v1 with a full keymap,
 * so modifiers and shifted keys arrive as real key events.
 *   akasha-test-vkbd type:TEXT key:NAME down:NAME up:NAME ...
 *   wait:SECS keeps the keyboard plugged in that long (a keyboard for the whole test)
 *   group:N switches to the keymap's layout N (0 first), like a layout toggle
 * AKASHA_VKBD_LAYOUT=us,ru gives it several layouts; keys are found in the first.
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
#include <xkbcommon/xkbcommon.h>
#include "virtual-keyboard-unstable-v1-client-protocol.h"

static struct wl_display *display;
static struct wl_seat *seat;
static struct zwp_virtual_keyboard_manager_v1 *manager;
static struct zwp_virtual_keyboard_v1 *kbd;
static struct xkb_keymap *keymap;
static struct xkb_state *state;

static uint32_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Finds the keycode and shift level producing sym in the first layout. */
static bool find_key(xkb_keysym_t sym, xkb_keycode_t *code, int *level) {
	for (xkb_keycode_t kc = xkb_keymap_min_keycode(keymap); kc <= xkb_keymap_max_keycode(keymap); kc++) {
		for (int lvl = 0; lvl < 2; lvl++) {
			const xkb_keysym_t *syms;
			int n = xkb_keymap_key_get_syms_by_level(keymap, kc, 0, lvl, &syms);
			if (n > 0 && syms[0] == sym) {
				*code = kc;
				*level = lvl;
				return true;
			}
		}
	}
	return false;
}

static void send_key(xkb_keycode_t code, bool down) {
	xkb_state_update_key(state, code, down ? XKB_KEY_DOWN : XKB_KEY_UP);
	zwp_virtual_keyboard_v1_key(kbd, now_ms(), code - 8,
		down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
	zwp_virtual_keyboard_v1_modifiers(kbd,
		xkb_state_serialize_mods(state, XKB_STATE_MODS_DEPRESSED),
		xkb_state_serialize_mods(state, XKB_STATE_MODS_LATCHED),
		xkb_state_serialize_mods(state, XKB_STATE_MODS_LOCKED),
		xkb_state_serialize_layout(state, XKB_STATE_LAYOUT_EFFECTIVE));
	wl_display_roundtrip(display);
	usleep(10000);
}

static bool sym_key(xkb_keysym_t sym, int action) {
	xkb_keycode_t code, shift;
	int level, unused;
	if (!find_key(sym, &code, &level)) {
		return false;
	}
	bool need_shift = level == 1 && action == 0;
	if (need_shift && !find_key(XKB_KEY_Shift_L, &shift, &unused)) {
		return false;
	}
	if (need_shift) {
		send_key(shift, true);
	}
	if (action <= 1) {
		send_key(code, true);
	}
	if (action == 0 || action == 2) {
		send_key(code, false);
	}
	if (need_shift) {
		send_key(shift, false);
	}
	return true;
}

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	} else if (strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char *argv[]) {
	display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!seat || !manager) {
		fprintf(stderr, "vkbd: virtual keyboard unsupported\n");
		return 1;
	}
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	const char *layout = getenv("AKASHA_VKBD_LAYOUT");
	struct xkb_rule_names names = { .layout = layout && *layout ? layout : "us" };
	keymap = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
	state = xkb_state_new(keymap);
	char *text = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
	size_t size = strlen(text) + 1;
	int fd = memfd_create("vkbd-keymap", MFD_CLOEXEC);
	if (fd < 0 || write(fd, text, size) != (ssize_t)size) {
		return 1;
	}
	free(text);
	kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(manager, seat);
	zwp_virtual_keyboard_v1_keymap(kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size);
	wl_display_roundtrip(display);
	usleep(50000);

	for (int i = 1; i < argc; i++) {
		char *arg = argv[i], *val = strchr(arg, ':');
		if (!val) {
			fprintf(stderr, "vkbd: bad command %s\n", arg);
			return 2;
		}
		*val++ = '\0';
		if (strcmp(arg, "wait") == 0) {
			usleep(atof(val) * 1e6);
			continue;
		}
		if (strcmp(arg, "group") == 0) {
			xkb_state_update_mask(state,
				xkb_state_serialize_mods(state, XKB_STATE_MODS_DEPRESSED),
				xkb_state_serialize_mods(state, XKB_STATE_MODS_LATCHED),
				xkb_state_serialize_mods(state, XKB_STATE_MODS_LOCKED), 0, 0, atoi(val));
			zwp_virtual_keyboard_v1_modifiers(kbd,
				xkb_state_serialize_mods(state, XKB_STATE_MODS_DEPRESSED),
				xkb_state_serialize_mods(state, XKB_STATE_MODS_LATCHED),
				xkb_state_serialize_mods(state, XKB_STATE_MODS_LOCKED),
				xkb_state_serialize_layout(state, XKB_STATE_LAYOUT_EFFECTIVE));
			wl_display_roundtrip(display);
			continue;
		}
		if (strcmp(arg, "type") == 0) {
			for (char *p = val; *p; p++) {
				if (!sym_key(xkb_utf32_to_keysym((unsigned char)*p), 0)) {
					fprintf(stderr, "vkbd: cannot type '%c'\n", *p);
					return 1;
				}
			}
			continue;
		}
		int action = strcmp(arg, "key") == 0 ? 0 : strcmp(arg, "down") == 0 ? 1 :
			strcmp(arg, "up") == 0 ? 2 : -1;
		xkb_keysym_t sym = xkb_keysym_from_name(val, XKB_KEYSYM_NO_FLAGS);
		if (action < 0 || sym == XKB_KEY_NoSymbol || !sym_key(sym, action)) {
			fprintf(stderr, "vkbd: bad key %s:%s\n", arg, val);
			return 1;
		}
	}
	zwp_virtual_keyboard_v1_destroy(kbd);
	wl_display_roundtrip(display);
	return 0;
}
