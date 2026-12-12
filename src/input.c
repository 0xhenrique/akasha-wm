#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <linux/input-event-codes.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#ifdef LIBINPUT
#include <libinput.h>
#include <wlr/backend/libinput.h>
#endif
#include "akasha.h"

#define IGNORED_MODS (WLR_MODIFIER_CAPS | WLR_MODIFIER_MOD2)

struct akasha_keyboard {
	struct wl_list link;
	struct akasha_server *server;
	struct wlr_keyboard *wlr_keyboard;
	bool is_virtual;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

struct akasha_pointer {
	struct wl_list link;
	struct akasha_server *server;
	struct wlr_input_device *device;
	struct wl_listener destroy;
};

static bool is_modkey_sym(uint32_t modkey, xkb_keysym_t sym) {
	switch (modkey) {
	case WLR_MODIFIER_LOGO:
		return sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R;
	case WLR_MODIFIER_ALT:
		return sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R;
	case WLR_MODIFIER_CTRL:
		return sym == XKB_KEY_Control_L || sym == XKB_KEY_Control_R;
	default:
		return false;
	}
}

/* not configurable on purpose so its always available to get out */
static bool handle_builtin_binding(struct akasha_server *server,
		uint32_t mods, xkb_keysym_t sym) {
	/* not while locked because exiting would drop to the shell that started akasha */
	if (!server->locked && (sym == XKB_KEY_Terminate_Server ||
			(sym == XKB_KEY_BackSpace &&
			 mods == (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT)))) {
		alog("emergency exit");
		wl_display_terminate(server->wl_display);
		return true;
	}
	if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
		if (server->session) {
			wlr_session_change_vt(server->session, sym - XKB_KEY_XF86Switch_VT_1 + 1);
		}
		return true;
	}
	return false;
}

static bool is_modifier_sym(xkb_keysym_t sym) {
	return (sym >= XKB_KEY_Shift_L && sym <= XKB_KEY_Hyper_R) ||
		(sym >= XKB_KEY_ISO_Lock && sym <= XKB_KEY_ISO_Level5_Lock) ||
		sym == XKB_KEY_Mode_switch || sym == XKB_KEY_Num_Lock;
}

/* Shift+Tab types ISO_Left_Tab: MOD+Shift+Tab is written with Tab */
static xkb_keysym_t sym_plain(xkb_keysym_t sym) {
	return sym == XKB_KEY_ISO_Left_Tab ? XKB_KEY_Tab : sym;
}

static bool combo_matches(struct akasha_server *server, const struct key_combo *want,
		const struct key_combo *got) {
	uint32_t mods = want->mods & MOD ? (want->mods & ~MOD) | server->modkey : want->mods;
	/* with Shift, compare uppercased */
	xkb_keysym_t sym = got->mods & WLR_MODIFIER_SHIFT ? xkb_keysym_to_upper(got->sym) : got->sym;
	return mods == got->mods && sym_plain(want->sym) == sym_plain(sym);
}

static bool binding_starts_with(struct akasha_server *server, const struct binding *b,
		const struct key_combo *keys, size_t n) {
	if (b->n_keys < n) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (!combo_matches(server, &b->keys[i], &keys[i])) {
			return false;
		}
	}
	return true;
}

static void chord_end(struct akasha_server *server) {
	if (server->n_chord > 0) {
		server->n_chord = 0;
		const char *f[] = { "chord-end" };
		ipc_event(server, f, 1);
	}
}

/* Gives up on a key sequence, or on naming a register */
static void sequence_cancel(struct akasha_server *server) {
	if (server->register_pending) {
		server->register_pending = 0;
		const char *f[] = { "chord-end" };
		ipc_event(server, f, 1);
	}
	chord_end(server);
}

/* For the overlay's hint: the keys typed so far, then each key that can follow and what it does */
static void chord_announce(struct akasha_server *server) {
	struct akasha_config *c = &server->config;
	size_t n = server->n_chord;
	const char *f[2 + 2 * 48];
	char texts[2 + 2 * 48][96];
	size_t nf = 0;
	f[nf++] = "chord";
	char prefix[256] = "";
	for (size_t i = 0, len = 0; i < n && len < sizeof(prefix); i++) {
		len += combo_describe(server, server->chord[i].mods, server->chord[i].sym, prefix + len,
			sizeof(prefix) - len, i > 0);
	}
	f[nf++] = prefix;
	/* last binding first, as they're matched; one entry per next key */
	for (size_t i = c->n_bindings; i-- > 0 && nf + 2 <= LENGTH(f);) {
		struct binding *b = &c->bindings[i];
		if (b->n_keys <= n || !binding_starts_with(server, b, server->chord, n)) {
			continue;
		}
		bool seen = false;
		for (size_t j = i + 1; j < c->n_bindings && !seen; j++) {
			struct binding *later = &c->bindings[j];
			seen = later->n_keys > n && binding_starts_with(server, later, server->chord, n) &&
				later->keys[n].sym == b->keys[n].sym &&
				later->keys[n].mods == b->keys[n].mods;
		}
		if (seen || (b->n_keys == n + 1 && !b->func)) {
			continue;
		}
		combo_describe(server, b->keys[n].mods, b->keys[n].sym, texts[nf], sizeof(texts[nf]), false);
		f[nf] = texts[nf];
		nf++;
		if (b->n_keys > n + 1) {
			snprintf(texts[nf], sizeof(texts[nf]), "+prefix");
		} else {
			const char *name = action_name(b->func);
			snprintf(texts[nf], sizeof(texts[nf]), "%s%s%s", name ? name : "?",
				b->arg.s ? " " : "", b->arg.s ? b->arg.s : "");
		}
		f[nf] = texts[nf];
		nf++;
	}
	ipc_event(server, f, nf);
}

/*
 * One key towards a binding. The later of the bindings it completes or starts
 * wins (like single keys). A sequence that leads nowhere is dropped, keys and
 * all, like Emacs' "C-x z is undefined". syms: what the key types, best
 * first (the active layout's, then the fallbacks of key_candidates).
 */
static bool handle_binding(struct akasha_server *server, uint32_t mods,
		const xkb_keysym_t *syms, size_t nsyms) {
	struct akasha_config *c = &server->config;
	if (nsyms == 0 || (server->n_chord > 0 && is_modifier_sym(syms[0]))) {
		return false;
	}
	struct key_combo keys[CHORD_MAX];
	size_t n = server->n_chord;
	memcpy(keys, server->chord, n * sizeof(*keys));
	n++;
	for (size_t s = 0; s < nsyms; s++) {
		keys[n - 1] = (struct key_combo){ mods, syms[s] };
		for (size_t i = c->n_bindings; i-- > 0;) {
			struct binding *b = &c->bindings[i];
			if (!binding_starts_with(server, b, keys, n)) {
				continue;
			}
			if (b->n_keys > n) {
				/* a prefix: wait for the next key */
				if (n < CHORD_MAX) {
					server->chord[server->n_chord++] = keys[n - 1];
					chord_announce(server);
				}
				return true;
			}
			chord_end(server);
			if (!b->func) {
				return n > 1; /* unbound: a single key goes to the client */
			}
			server->bind_ran = b;
			b->func(server, &b->arg);
			return true;
		}
	}
	if (n > 1) {
		keys[n - 1] = (struct key_combo){ mods, syms[0] };
		char seq[256] = "";
		for (size_t i = 0, len = 0; i < n && len < sizeof(seq); i++) {
			len += combo_describe(server, keys[i].mods, keys[i].sym, seq + len, sizeof(seq) - len, i > 0);
		}
		alog("%s is undefined", seq);
		chord_end(server);
		return true;
	}
	return false;
}

/* While locked only single keys bound with --locked run (volume keys) */
static bool handle_locked_binding(struct akasha_server *server, uint32_t mods,
		const xkb_keysym_t *syms, size_t nsyms) {
	struct akasha_config *c = &server->config;
	for (size_t s = 0; s < nsyms; s++) {
		struct key_combo key = { mods, syms[s] };
		for (size_t i = c->n_bindings; i-- > 0;) {
			struct binding *b = &c->bindings[i];
			if (b->n_keys != 1 || !binding_starts_with(server, b, &key, 1)) {
				continue;
			}
			if (!b->locked || !b->func) {
				return false;
			}
			server->bind_ran = b;
			b->func(server, &b->arg);
			return true;
		}
	}
	return false;
}

/*
 * What a key can mean to bindings: what it types in the active layout, then,
 * when that's no Latin letter (a Cyrillic, Greek, Hebrew... layout is on),
 * what the same key types in the keymap's other layouts, in order. So with
 * "us,ru" on ru, MOD+t still runs MOD+t's binding; a German ö stays ö.
 */
static size_t key_candidates(struct xkb_state *state, xkb_keycode_t keycode,
		const xkb_keysym_t *syms, int nsyms, xkb_keysym_t *out, size_t cap) {
	size_t n = 0;
	bool latin = false;
	for (int i = 0; i < nsyms && n < cap; i++) {
		out[n++] = syms[i];
		latin |= xkb_keysym_to_utf32(syms[i]) <= 0xff;
	}
	if (latin || nsyms == 0) {
		return n;
	}
	struct xkb_keymap *keymap = xkb_state_get_keymap(state);
	xkb_layout_index_t active = xkb_state_key_get_layout(state, keycode);
	xkb_layout_index_t layouts = xkb_keymap_num_layouts_for_key(keymap, keycode);
	for (xkb_layout_index_t l = 0; l < layouts && n < cap; l++) {
		if (l == active) {
			continue;
		}
		const xkb_keysym_t *other;
		int m = xkb_keymap_key_get_syms_by_level(keymap, keycode, l,
			xkb_state_key_get_level(state, keycode, l), &other);
		for (int i = 0; i < m && n < cap; i++) {
			bool seen = false;
			for (size_t j = 0; j < n && !seen; j++) {
				seen = out[j] == other[i];
			}
			if (!seen) {
				out[n++] = other[i];
			}
		}
	}
	return n;
}

/* --repeat: a held key runs its binding again, at the keyboard's repeat rate */
void bind_repeat_stop(struct akasha_server *server) {
	server->bind_repeat = NULL;
	if (server->bind_repeat_timer) {
		wl_event_source_timer_update(server->bind_repeat_timer, 0);
	}
}

static int bind_repeat_tick(void *data) {
	struct akasha_server *server = data;
	struct binding *b = server->bind_repeat;
	if (!b || (server->locked && !b->locked) || server->config.repeat_rate <= 0) {
		bind_repeat_stop(server);
		return 0;
	}
	b->func(server, &b->arg);
	/* the binding may have reloaded the config (bindings freed) */
	if (server->bind_repeat == b) {
		int ms = 1000 / server->config.repeat_rate;
		wl_event_source_timer_update(server->bind_repeat_timer, ms > 0 ? ms : 1);
	}
	return 0;
}

static void bind_repeat_start(struct akasha_server *server, struct binding *b,
		uint32_t keycode) {
	if (server->config.repeat_rate <= 0) {
		return;
	}
	if (!server->bind_repeat_timer) {
		server->bind_repeat_timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(server->wl_display), bind_repeat_tick, server);
	}
	server->bind_repeat = b;
	server->bind_repeat_keycode = keycode;
	int delay = server->config.repeat_delay;
	wl_event_source_timer_update(server->bind_repeat_timer, delay > 0 ? delay : 1);
}

static void keyboard_handle_modifiers(struct wl_listener *listener, void *data) {
	struct akasha_keyboard *keyboard =
		wl_container_of(listener, keyboard, modifiers);
	struct akasha_server *server = keyboard->server;
	wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);
	/* drags swallow keyboard input; the overlay gets it anyway, unless locked */
	if (server->seat->drag && server->layer_focus && !server->locked) {
		wlr_seat_keyboard_send_modifiers(server->seat, &keyboard->wlr_keyboard->modifiers);
	} else {
		wlr_seat_keyboard_notify_modifiers(server->seat, &keyboard->wlr_keyboard->modifiers);
	}
	/* letting go of MOD after MOD+Tab switches */
	switcher_modifiers(server, wlr_keyboard_get_modifiers(keyboard->wlr_keyboard));
}

/*
 * Keys whose press ran a binding: the client never saw the press, so it
 * doesn't get the release either, and a window entered while they're still
 * held (MOD+o) doesn't see them as pressed.
 */
static bool key_swallowed(struct akasha_server *server, uint32_t keycode) {
	for (size_t i = 0; i < server->n_swallowed; i++) {
		if (server->swallowed[i] == keycode) {
			return true;
		}
	}
	return false;
}

static void key_swallow(struct akasha_server *server, uint32_t keycode) {
	if (!key_swallowed(server, keycode) && server->n_swallowed < LENGTH(server->swallowed)) {
		server->swallowed[server->n_swallowed++] = keycode;
	}
}

static bool key_unswallow(struct akasha_server *server, uint32_t keycode) {
	for (size_t i = 0; i < server->n_swallowed; i++) {
		if (server->swallowed[i] == keycode) {
			server->swallowed[i] = server->swallowed[--server->n_swallowed];
			return true;
		}
	}
	return false;
}

/* Keyboard focus to a surface, with the keys held minus swallowed ones.
 * bypass_grab: wlr_seat_keyboard_enter, so the overlay can work mid-drag. */
void keyboard_enter(struct akasha_server *server, struct wlr_surface *surface, bool bypass_grab) {
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	uint32_t keys[WLR_KEYBOARD_KEYS_CAP];
	size_t n = 0;
	for (size_t i = 0; kb && i < kb->num_keycodes; i++) {
		if (!key_swallowed(server, kb->keycodes[i])) {
			keys[n++] = kb->keycodes[i];
		}
	}
	(bypass_grab ? wlr_seat_keyboard_enter : wlr_seat_keyboard_notify_enter)(
		server->seat, surface, kb ? keys : NULL, n, kb ? &kb->modifiers : NULL);
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
	struct akasha_keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct akasha_server *server = keyboard->server;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_seat *seat = server->seat;

	uint32_t keycode = event->keycode + 8;
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(
		keyboard->wlr_keyboard->xkb_state, keycode, &syms);
	uint32_t mods = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard) & ~IGNORED_MODS;
	bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
	if (pressed) {
		user_activity(server); /* a window launched a while ago won't take the pane */
	}
	session_notify_activity(server);

	/* Modifier tap: armed when pressed alone, fired on release if nothing else happened */
	bool is_mod = nsyms > 0 && !server->locked && is_modkey_sym(server->modkey, syms[0]);
	if (pressed) {
		server->mod_tap_armed = is_mod && (mods & ~server->modkey) == 0;
	} else if (is_mod && server->mod_tap_armed) {
		server->mod_tap_armed = false;
		if (server->n_chord > 0 || server->register_pending) {
			sequence_cancel(server); /* tapping the modifier gives up on a sequence */
		} else {
			overlay_toggle(server, NULL);
		}
	}

	bool handled = false;
	if (pressed) {
		/* another key stops a repeating binding, like key repeat */
		bind_repeat_stop(server);
		if (server->locked) {
			sequence_cancel(server);
			switcher_end(server, false);
		}
		/* before running it, in case the binding moves keyboard focus */
		key_swallow(server, event->keycode);
		server->bind_ran = NULL;
		bool switching = server->switcher_active;
		for (int i = 0; i < nsyms && !handled; i++) {
			handled = handle_builtin_binding(server, mods, syms[i]) ||
				(switching && switcher_key(server, syms[i])) ||
				(!server->locked && server->register_pending &&
					layout_register_key(server, syms[i]));
		}
		if (!handled && (server->locked || !server->register_pending)) {
			xkb_keysym_t cands[16];
			size_t n = key_candidates(keyboard->wlr_keyboard->xkb_state, keycode, syms,
				nsyms, cands, LENGTH(cands));
			handled = server->locked ? handle_locked_binding(server, mods, cands, n) :
				handle_binding(server, mods, cands, n);
		}
		if (switching && server->switcher_active) {
			/* another binding ran: the switcher gives up; other keys are
			 * swallowed while it's up, the app never sees them */
			if (handled && server->bind_ran && server->bind_ran->func != switcher) {
				switcher_end(server, false);
			}
			handled = true;
		}
		if (!handled) {
			key_unswallow(server, event->keycode);
		} else if (server->bind_ran && server->bind_ran->repeat) {
			bind_repeat_start(server, server->bind_ran, event->keycode);
		}
		server->bind_ran = NULL;
	} else {
		if (server->bind_repeat && event->keycode == server->bind_repeat_keycode) {
			bind_repeat_stop(server);
		}
		handled = key_unswallow(server, event->keycode);
	}

	if (!handled) {
		wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
		if (seat->drag && server->layer_focus && !server->locked) {
			wlr_seat_keyboard_send_key(seat, event->time_msec, event->keycode, event->state);
		} else {
			wlr_seat_keyboard_notify_key(seat, event->time_msec,
				event->keycode, event->state);
		}
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_keyboard *keyboard =
		wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	/* its held key will never be released, nor MOD after MOD+Tab */
	bind_repeat_stop(keyboard->server);
	switcher_end(keyboard->server, false);
	free(keyboard);
}

static void keyboard_configure(struct akasha_keyboard *keyboard) {
	struct akasha_config *c = &keyboard->server->config;
	struct xkb_rule_names names = {
		.layout = c->xkb_layout, .variant = c->xkb_variant,
		.options = c->xkb_options, .model = c->xkb_model,
	};
	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, &names,
		XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (!keymap) {
		alog("invalid keyboard layout in config; using the default");
		keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	}
	wlr_keyboard_set_keymap(keyboard->wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	wlr_keyboard_set_repeat_info(keyboard->wlr_keyboard, c->repeat_rate, c->repeat_delay);
}

#ifdef LIBINPUT
/* Device names have spaces; config selectors use '_' instead */
static bool name_matches(const char *selector, const char *name) {
	for (; *selector && *name; selector++, name++) {
		if (*selector != *name && !(*selector == '_' && *name == ' ')) {
			return false;
		}
	}
	return !*selector && !*name;
}

/* 0 for "*", 1 for "type:...", 2 for a device name, -1 if it doesn't match */
static int selector_rank(const char *selector, const char *name, bool touchpad) {
	if (strcmp(selector, "*") == 0) {
		return 0;
	}
	if (strncmp(selector, "type:", 5) == 0) {
		const char *type = selector + 5;
		return strcmp(type, touchpad ? "touchpad" : "pointer") == 0 ? 1 : -1;
	}
	return name_matches(selector, name) ? 2 : -1;
}

/* Merges every matching `input` line, more specific ones last */
static struct input_config input_config_for(struct akasha_server *server,
		const char *name, bool touchpad) {
	struct input_config m = { .tap = -1, .natural_scroll = -1, .dwt = -1,
		.left_handed = -1, .middle_emulation = -1 };
	for (int rank = 0; rank <= 2; rank++) {
		for (size_t i = 0; i < server->config.n_inputs; i++) {
			const struct input_config *c = &server->config.inputs[i];
			if (selector_rank(c->selector, name, touchpad) != rank) {
				continue;
			}
			if (c->tap >= 0) m.tap = c->tap;
			if (c->natural_scroll >= 0) m.natural_scroll = c->natural_scroll;
			if (c->dwt >= 0) m.dwt = c->dwt;
			if (c->left_handed >= 0) m.left_handed = c->left_handed;
			if (c->middle_emulation >= 0) m.middle_emulation = c->middle_emulation;
			if (c->accel_profile) m.accel_profile = c->accel_profile;
			if (c->scroll_method) m.scroll_method = c->scroll_method;
			if (c->click_method) m.click_method = c->click_method;
			if (c->has_accel_speed) {
				m.has_accel_speed = true;
				m.accel_speed = c->accel_speed;
			}
		}
	}
	return m;
}

/* Unset values go back to libinput's default, so removing a line and reloading undoes it */
static void pointer_configure(struct akasha_pointer *pointer) {
	if (!wlr_input_device_is_libinput(pointer->device)) {
		return;
	}
	struct libinput_device *d = wlr_libinput_get_device_handle(pointer->device);
	bool touchpad = libinput_device_config_tap_get_finger_count(d) > 0;
	struct input_config c = input_config_for(pointer->server, pointer->device->name, touchpad);

	if (touchpad) {
		libinput_device_config_tap_set_enabled(d, c.tap >= 0 ? (c.tap ?
			LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED) :
			libinput_device_config_tap_get_default_enabled(d));
	}
	if (libinput_device_config_scroll_has_natural_scroll(d)) {
		libinput_device_config_scroll_set_natural_scroll_enabled(d, c.natural_scroll >= 0 ?
			c.natural_scroll :
			libinput_device_config_scroll_get_default_natural_scroll_enabled(d));
	}
	if (libinput_device_config_dwt_is_available(d)) {
		libinput_device_config_dwt_set_enabled(d, c.dwt >= 0 ? (c.dwt ?
			LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED) :
			libinput_device_config_dwt_get_default_enabled(d));
	}
	if (libinput_device_config_left_handed_is_available(d)) {
		libinput_device_config_left_handed_set(d, c.left_handed >= 0 ? c.left_handed :
			libinput_device_config_left_handed_get_default(d));
	}
	if (libinput_device_config_middle_emulation_is_available(d)) {
		libinput_device_config_middle_emulation_set_enabled(d, c.middle_emulation >= 0 ?
			(c.middle_emulation ? LIBINPUT_CONFIG_MIDDLE_EMULATION_ENABLED :
			 LIBINPUT_CONFIG_MIDDLE_EMULATION_DISABLED) :
			libinput_device_config_middle_emulation_get_default_enabled(d));
	}
	if (libinput_device_config_accel_is_available(d)) {
		libinput_device_config_accel_set_speed(d, c.has_accel_speed ? c.accel_speed :
			libinput_device_config_accel_get_default_speed(d));
		enum libinput_config_accel_profile profile =
			c.accel_profile == ACCEL_FLAT ? LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT :
			c.accel_profile == ACCEL_ADAPTIVE ? LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE :
			libinput_device_config_accel_get_default_profile(d);
		if (libinput_device_config_accel_get_profiles(d) & profile) {
			libinput_device_config_accel_set_profile(d, profile);
		}
	}
	static const enum libinput_config_scroll_method scroll[] = {
		[SCROLL_NONE] = LIBINPUT_CONFIG_SCROLL_NO_SCROLL,
		[SCROLL_TWO_FINGER] = LIBINPUT_CONFIG_SCROLL_2FG,
		[SCROLL_EDGE] = LIBINPUT_CONFIG_SCROLL_EDGE,
		[SCROLL_ON_BUTTON_DOWN] = LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN,
	};
	enum libinput_config_scroll_method sm = c.scroll_method ? scroll[c.scroll_method] :
		libinput_device_config_scroll_get_default_method(d);
	if (sm == LIBINPUT_CONFIG_SCROLL_NO_SCROLL ||
			(libinput_device_config_scroll_get_methods(d) & sm)) {
		libinput_device_config_scroll_set_method(d, sm);
	}
	static const enum libinput_config_click_method click[] = {
		[CLICK_NONE] = LIBINPUT_CONFIG_CLICK_METHOD_NONE,
		[CLICK_BUTTON_AREAS] = LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS,
		[CLICK_CLICKFINGER] = LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER,
	};
	enum libinput_config_click_method cm = c.click_method ? click[c.click_method] :
		libinput_device_config_click_get_default_method(d);
	if (cm == LIBINPUT_CONFIG_CLICK_METHOD_NONE ||
			(libinput_device_config_click_get_methods(d) & cm)) {
		libinput_device_config_click_set_method(d, cm);
	}
}
#else
static void pointer_configure(struct akasha_pointer *pointer) {
}
#endif

static void pointer_handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_pointer *pointer = wl_container_of(listener, pointer, destroy);
	wl_list_remove(&pointer->destroy.link);
	wl_list_remove(&pointer->link);
	free(pointer);
}

static void new_pointer(struct akasha_server *server, struct wlr_input_device *device) {
	wlr_cursor_attach_input_device(server->cursor, device);
	struct akasha_pointer *pointer = calloc(1, sizeof(*pointer));
	pointer->server = server;
	pointer->device = device;
	pointer->destroy.notify = pointer_handle_destroy;
	wl_signal_add(&device->events.destroy, &pointer->destroy);
	wl_list_insert(&server->pointers, &pointer->link);
#ifdef LIBINPUT
	if (wlr_input_device_is_libinput(device)) {
		/* the name to use in `input NAME ...` lines */
		struct libinput_device *d = wlr_libinput_get_device_handle(device);
		char name[256];
		snprintf(name, sizeof(name), "%s", device->name ? device->name : "");
		for (char *p = name; *p; p++) {
			if (*p == ' ') {
				*p = '_';
			}
		}
		alog("new %s: %s", libinput_device_config_tap_get_finger_count(d) > 0 ?
			"touchpad" : "pointer", name);
	}
#endif
	pointer_configure(pointer);
}

void input_apply_config(struct akasha_server *server) {
	struct akasha_keyboard *keyboard;
	wl_list_for_each(keyboard, &server->keyboards, link) {
		if (!keyboard->is_virtual) {
			keyboard_configure(keyboard);
		}
	}
	struct akasha_pointer *pointer;
	wl_list_for_each(pointer, &server->pointers, link) {
		pointer_configure(pointer);
	}
}

/*
 * The cursor theme: `cursor THEME [SIZE]` from the config, else the
 * XCURSOR_THEME / XCURSOR_SIZE akasha was started with. Exported to apps, so
 * their cursors match ours.
 */
void cursor_theme_apply(struct akasha_server *server) {
	static bool saved;
	static char *env_theme;
	static int env_size;
	if (!saved) {
		saved = true;
		const char *t = getenv("XCURSOR_THEME"), *s = getenv("XCURSOR_SIZE");
		env_theme = t && *t ? strdup(t) : NULL;
		env_size = s ? atoi(s) : 0;
	}
	const char *theme = server->config.cursor_theme ? server->config.cursor_theme : env_theme;
	int size = server->config.cursor_size > 0 ? server->config.cursor_size :
		env_size > 0 ? env_size : 24;
	struct wlr_xcursor_manager *old = server->cursor_mgr;
	if (old && old->size == (uint32_t)size &&
			(old->name ? theme && strcmp(old->name, theme) == 0 : !theme)) {
		return;
	}
	if (theme) {
		setenv("XCURSOR_THEME", theme, true);
	} else {
		unsetenv("XCURSOR_THEME");
	}
	char size_str[16];
	snprintf(size_str, sizeof(size_str), "%d", size);
	setenv("XCURSOR_SIZE", size_str, true);

	server->cursor_mgr = wlr_xcursor_manager_create(theme, size);
	wlr_xcursor_manager_load(server->cursor_mgr, 1);
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		wlr_xcursor_manager_load(server->cursor_mgr, output->wlr_output->scale);
	}
	if (old) {
		/* the cursor holds the old manager while it shows one of its images */
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
		wlr_xcursor_manager_destroy(old);
		alog("cursor theme: %s, size %d", theme ? theme : "default", size);
	}
#ifdef XWAYLAND
	xwayland_update_cursor(server);
#endif
	if (old) {
		input_cursor_refresh(server);
	}
}

/* Virtual keyboards keymaps */
static void new_keyboard(struct akasha_server *server,
		struct wlr_input_device *device, bool set_keymap) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);

	struct akasha_keyboard *keyboard = calloc(1, sizeof(*keyboard));
	keyboard->server = server;
	keyboard->wlr_keyboard = wlr_keyboard;
	keyboard->is_virtual = !set_keymap;
	if (set_keymap) {
		keyboard_configure(keyboard);
	}

	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);
	wl_list_insert(&server->keyboards, &keyboard->link);
}

static void handle_new_input(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_input);
	struct wlr_input_device *device = data;
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		new_keyboard(server, device, true);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		new_pointer(server, device);
		break;
	default:
		break;
	}
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&server->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(server->seat, caps);
}

static void handle_new_virtual_keyboard(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_virtual_keyboard);
	struct wlr_virtual_keyboard_v1 *vk = data;
	new_keyboard(server, &vk->keyboard.base, false);
	wlr_seat_set_capabilities(server->seat,
		WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
}

static void handle_new_virtual_pointer(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_virtual_pointer);
	struct wlr_virtual_pointer_v1_new_pointer_event *event = data;
	wlr_cursor_attach_input_device(server->cursor, &event->new_pointer->pointer.base);
}

static void handle_request_cursor(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	if (server->seat->pointer_state.focused_client == event->seat_client) {
		wlr_cursor_set_surface(server->cursor, event->surface,
			event->hotspot_x, event->hotspot_y);
	}
}

static void handle_pointer_focus_change(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, pointer_focus_change);
	struct wlr_seat_pointer_focus_change_event *event = data;
	if (event->new_surface == NULL) {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}
}

static void handle_request_set_selection(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(server->seat, event->source, event->serial);
}

static void handle_request_set_primary_selection(struct wl_listener *listener,
		void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, request_set_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *event = data;
	wlr_seat_set_primary_selection(server->seat, event->source, event->serial);
}

static void handle_request_start_drag(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, request_start_drag);
	struct wlr_seat_request_start_drag_event *event = data;
	if (wlr_seat_validate_pointer_grab_serial(server->seat,
			event->origin, event->serial)) {
		wlr_seat_start_pointer_drag(server->seat, event->drag, event->serial);
	} else {
		wlr_data_source_destroy(event->drag->source);
	}
}

static void drag_refocus(void *data) {
	struct akasha_server *server = data;
	if (server->locked) {
		/* never the overlay or a buffer under the lock screen */
		session_lock_refocus(server);
	} else if (server->layer_focus) {
		keyboard_enter(server, server->layer_focus, false);
	} else {
		refocus(server);
	}
}

static void handle_drag_destroy(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, drag_destroy);
	wl_list_remove(&server->drag_destroy.link);
	if (server->shutting_down) {
		return;
	}
	wl_event_loop_add_idle(wl_display_get_event_loop(server->wl_display),
		drag_refocus, server);
}

static void handle_start_drag(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, start_drag);
	struct wlr_drag *drag = data;
	server->drag_destroy.notify = handle_drag_destroy;
	wl_signal_add(&drag->events.destroy, &server->drag_destroy);
	if (drag->icon) {
		wlr_scene_drag_icon_create(server->layer_drag, drag->icon);
	}
	wlr_scene_node_set_position(&server->layer_drag->node,
		server->cursor->x, server->cursor->y);
}

static struct akasha_view *view_at(struct akasha_server *server,
		double lx, double ly, struct wlr_surface **surface,
		double *sx, double *sy) {
	struct wlr_scene_node *node = NULL;
	/* top to bottom, as in the scene */
	struct wlr_scene_tree *layers[] = {
		server->layer_overlay, server->layer_unmanaged, server->layer_fullscreen,
		server->layer_popups, server->layer_top, server->layer_buffers,
		server->layer_bottom, server->layer_background,
	};
	if (server->locked) {
		node = wlr_scene_node_at(&server->layer_lock->node, lx, ly, sx, sy);
		if (node && node->type == WLR_SCENE_NODE_RECT) {
			node = NULL;
		}
	}
	for (size_t i = 0; i < LENGTH(layers) && !node && !server->locked; i++) {
		node = wlr_scene_node_at(&layers[i]->node, lx, ly, sx, sy);
	}
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
		return NULL;
	}
	struct wlr_scene_surface *scene_surface =
		wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
	if (!scene_surface) {
		return NULL;
	}
	*surface = scene_surface->surface;
	struct wlr_scene_tree *tree = node->parent;
	while (tree != NULL && tree->node.data == NULL) {
		tree = tree->node.parent;
	}
	return tree ? tree->node.data : NULL;
}

/*
 * MOD+drag moves a dialog or floating window. The dialog keeps the offset
 * from where it would be centred (dialog_center), so it stays put while its
 * buffer is shown, also in another pane. The client sees neither the press
 * nor the release.
 */
static bool modkey_held(struct akasha_server *server) {
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	return kb && (wlr_keyboard_get_modifiers(kb) & server->modkey);
}

static void move_begin(struct akasha_server *server, struct akasha_view *view) {
	server->grab_view = view;
	server->grab_x = server->cursor->x;
	server->grab_y = server->cursor->y;
	dialog_offset(view, &server->grab_dx, &server->grab_dy);
	wlr_seat_pointer_clear_focus(server->seat);
	wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "grabbing");
}

static void move_update(struct akasha_server *server) {
	struct akasha_view *view = server->grab_view;
	view->moved = true;
	view->move_dx = server->grab_dx + (int)(server->cursor->x - server->grab_x);
	view->move_dy = server->grab_dy + (int)(server->cursor->y - server->grab_y);
	dialog_center(view);
}

void move_end(struct akasha_server *server) {
	if (!server->grab_view) {
		return;
	}
	struct akasha_view *view = server->grab_view;
	server->grab_view = NULL;
	if (view->mapped && view->moved) {
		/* what it ended up at, after keeping it on the output */
		dialog_offset(view, &view->move_dx, &view->move_dy);
	}
	input_cursor_refresh(server);
}

static void process_cursor_motion(struct akasha_server *server, uint32_t time) {
	wlr_scene_node_set_position(&server->layer_drag->node,
		server->cursor->x, server->cursor->y);
	if (server->grab_view) {
		if (server->locked) {
			server->grab_view = NULL;
		} else {
			move_update(server);
			return;
		}
	}

	double sx, sy;
	struct wlr_surface *surface = NULL;
	view_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy);
	if (surface) {
		wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
	} else {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
		wlr_seat_pointer_clear_focus(server->seat);
	}
}

static void handle_cursor_motion(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	session_notify_activity(server);
	session_relative_motion(server, event->time_msec, event->delta_x, event->delta_y,
		event->unaccel_dx, event->unaccel_dy);
	double dx = event->delta_x, dy = event->delta_y;
	if (constraint_apply(server, &dx, &dy)) {
		wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
		process_cursor_motion(server, event->time_msec);
	}
}

static void handle_cursor_motion_absolute(struct wl_listener *listener, void *data) {
	struct akasha_server *server =
		wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	session_notify_activity(server);
	double lx, ly;
	wlr_cursor_absolute_to_layout_coords(server->cursor, &event->pointer->base,
		event->x, event->y, &lx, &ly);
	double dx = lx - server->cursor->x, dy = ly - server->cursor->y;
	if (constraint_apply(server, &dx, &dy)) {
		wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
		process_cursor_motion(server, event->time_msec);
	}
}

static void handle_cursor_button(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *event = data;
	server->mod_tap_armed = false;
	session_notify_activity(server);

	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		double sx, sy;
		struct wlr_surface *surface = NULL;
		struct akasha_view *view = view_at(server,
			server->cursor->x, server->cursor->y, &surface, &sx, &sy);
		bool managed = view != NULL;
#ifdef XWAYLAND
		managed = managed && !view->unmanaged;
#endif
		if (managed && view->mapped && !server->locked) {
			struct akasha_view *root = view_root(view);
			if (view->is_dialog) {
				wl_list_remove(&view->link);
				wl_list_insert(&server->dialogs, &view->link);
			}
			if (root->pane && root->pane != server->focused_pane) {
				user_activity(server);
				buffer_show(root);
			}
			focus_view(server, view);
			if (view->is_dialog && event->button == BTN_LEFT && !server->grab_view &&
					modkey_held(server)) {
				move_begin(server, view);
				return;
			}
		} else if (!view && !server->locked && !server->layer_focus) {
			struct akasha_pane *pane = pane_at(server, server->cursor->x, server->cursor->y);
			if (pane && pane != server->focused_pane) {
				user_activity(server);
				server->focused_pane = pane;
				refocus(server);
			}
		}
	} else if (server->grab_view && event->button == BTN_LEFT) {
		move_end(server);
		return;
	}

	wlr_seat_pointer_notify_button(server->seat,
		event->time_msec, event->button, event->state);
}

static void handle_cursor_axis(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	session_notify_activity(server);
	wlr_seat_pointer_notify_axis(server->seat, event->time_msec,
		event->orientation, event->delta, event->delta_discrete,
		event->source, event->relative_direction);
}

static void handle_cursor_frame(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, cursor_frame);
	wlr_seat_pointer_notify_frame(server->seat);
}

/* revaluate what is under the cursor after the layout changes */
void input_cursor_refresh(struct akasha_server *server) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	process_cursor_motion(server, now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

void input_init(struct akasha_server *server) {
	server->cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server->cursor, server->output_layout);
	cursor_theme_apply(server);

	server->cursor_motion.notify = handle_cursor_motion;
	wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);
	server->cursor_motion_absolute.notify = handle_cursor_motion_absolute;
	wl_signal_add(&server->cursor->events.motion_absolute, &server->cursor_motion_absolute);
	server->cursor_button.notify = handle_cursor_button;
	wl_signal_add(&server->cursor->events.button, &server->cursor_button);
	server->cursor_axis.notify = handle_cursor_axis;
	wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);
	server->cursor_frame.notify = handle_cursor_frame;
	wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);

	wl_list_init(&server->keyboards);
	wl_list_init(&server->pointers);
	server->new_input.notify = handle_new_input;
	wl_signal_add(&server->backend->events.new_input, &server->new_input);

	server->seat = wlr_seat_create(server->wl_display, "seat0");
	/* there is always a cursor even before any pointer device appears */
	wlr_seat_set_capabilities(server->seat, WL_SEAT_CAPABILITY_POINTER);
	struct wlr_virtual_keyboard_manager_v1 *vkm =
		wlr_virtual_keyboard_manager_v1_create(server->wl_display);
	server->new_virtual_keyboard.notify = handle_new_virtual_keyboard;
	wl_signal_add(&vkm->events.new_virtual_keyboard, &server->new_virtual_keyboard);
	struct wlr_virtual_pointer_manager_v1 *vpm =
		wlr_virtual_pointer_manager_v1_create(server->wl_display);
	server->new_virtual_pointer.notify = handle_new_virtual_pointer;
	wl_signal_add(&vpm->events.new_virtual_pointer, &server->new_virtual_pointer);
	server->request_cursor.notify = handle_request_cursor;
	wl_signal_add(&server->seat->events.request_set_cursor, &server->request_cursor);
	server->pointer_focus_change.notify = handle_pointer_focus_change;
	wl_signal_add(&server->seat->pointer_state.events.focus_change,
		&server->pointer_focus_change);
	server->request_set_selection.notify = handle_request_set_selection;
	wl_signal_add(&server->seat->events.request_set_selection,
		&server->request_set_selection);
	server->request_set_primary_selection.notify = handle_request_set_primary_selection;
	wl_signal_add(&server->seat->events.request_set_primary_selection,
		&server->request_set_primary_selection);
	server->request_start_drag.notify = handle_request_start_drag;
	wl_signal_add(&server->seat->events.request_start_drag, &server->request_start_drag);
	server->start_drag.notify = handle_start_drag;
	wl_signal_add(&server->seat->events.start_drag, &server->start_drag);
}

void input_finish(struct akasha_server *server) {
	if (server->bind_repeat_timer) {
		wl_event_source_remove(server->bind_repeat_timer);
		server->bind_repeat_timer = NULL;
	}
	wl_list_remove(&server->cursor_motion.link);
	wl_list_remove(&server->cursor_motion_absolute.link);
	wl_list_remove(&server->cursor_button.link);
	wl_list_remove(&server->cursor_axis.link);
	wl_list_remove(&server->cursor_frame.link);
	wl_list_remove(&server->new_input.link);
	wl_list_remove(&server->new_virtual_keyboard.link);
	wl_list_remove(&server->new_virtual_pointer.link);
	wl_list_remove(&server->request_cursor.link);
	wl_list_remove(&server->pointer_focus_change.link);
	wl_list_remove(&server->request_set_selection.link);
	wl_list_remove(&server->request_set_primary_selection.link);
	wl_list_remove(&server->request_start_drag.link);
	wl_list_remove(&server->start_drag.link);
	wlr_xcursor_manager_destroy(server->cursor_mgr);
	wlr_cursor_destroy(server->cursor);
}
