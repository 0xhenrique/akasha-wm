/*
 * The Alt-Tab switcher: hold the binding's modifier, each Tab picks the next
 * buffer (most recently used first), releasing the modifier switches to it.
 * A quick tap switches to the previous buffer without showing anything; held
 * a moment (or Tab pressed again), the overlay shows a small popup of the
 * buffers. akasha keeps the keyboard throughout: the popup takes no keys.
 */
#include <stdio.h>
#include <string.h>
#include "akasha.h"

/* a quick MOD+Tab shows no popup */
#define SWITCHER_DELAY_MS 150

static struct akasha_view *view_after(struct akasha_server *server, struct akasha_view *view,
		bool back) {
	struct wl_list *link = back ? view->link.prev : view->link.next;
	if (link == &server->buffers) {
		link = back ? link->prev : link->next;
	}
	struct akasha_view *next = wl_container_of(link, next, link);
	return next;
}

static void switcher_announce(struct akasha_server *server) {
	server->switcher_shown = true;
	wl_event_source_timer_update(server->switcher_timer, 0);
	const char *f[] = { "switcher", server->switcher_sel };
	ipc_event(server, f, 2);
}

static int handle_switcher_timer(void *data) {
	struct akasha_server *server = data;
	if (server->switcher_active && !server->switcher_shown) {
		switcher_announce(server);
	}
	return 0;
}

/* commit: switch to the selected buffer; else the switcher just goes */
void switcher_end(struct akasha_server *server, bool commit) {
	if (!server->switcher_active) {
		return;
	}
	server->switcher_active = false;
	wl_event_source_timer_update(server->switcher_timer, 0);
	if (server->switcher_shown) {
		server->switcher_shown = false;
		const char *f[] = { "switcher-end" };
		ipc_event(server, f, 1);
	}
	/* by name: the buffer may have closed meanwhile */
	struct akasha_view *view = commit ? buffer_by_name(server, server->switcher_sel) : NULL;
	if (view && view != buffer_current(server)) {
		user_activity(server);
		buffer_show(view);
	}
}

/* Moves the selection one buffer on (or back), from where it is now */
static void switcher_step(struct akasha_server *server, bool back) {
	struct akasha_view *sel = buffer_by_name(server, server->switcher_sel);
	if (!sel) {
		/* it closed: start again from the current buffer */
		sel = wl_container_of(server->buffers.next, sel, link);
	}
	sel = view_after(server, sel, back);
	snprintf(server->switcher_sel, sizeof(server->switcher_sel), "%s", sel->name);
	switcher_announce(server);
}

/*
 * switcher [back]: from a binding with modifiers (MOD+Tab), the popup lasts
 * while they're held. Without any (a bare key, akashactl) it switches at
 * once, like `toggle` (back: the least recently used buffer).
 */
void switcher(struct akasha_server *server, const Arg *arg) {
	bool back = arg && arg->s && strcmp(arg->s, "back") == 0;
	if (server->switcher_active) {
		switcher_step(server, back);
		return;
	}
	if (wl_list_length(&server->buffers) < 2) {
		return;
	}
	uint32_t hold = 0;
	struct binding *b = server->bind_ran;
	if (b && b->n_keys > 0) {
		uint32_t mods = b->keys[b->n_keys - 1].mods;
		mods = mods & MOD ? (mods & ~MOD) | server->modkey : mods;
		hold = mods & ~WLR_MODIFIER_SHIFT;
	}
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	bool held = hold && kb && (wlr_keyboard_get_modifiers(kb) & hold) == hold;
	struct akasha_view *current = wl_container_of(server->buffers.next, current, link);
	struct akasha_view *sel = view_after(server, current, back);
	if (!held) {
		buffer_show(sel);
		return;
	}
	if (!server->switcher_timer) {
		server->switcher_timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(server->wl_display), handle_switcher_timer, server);
	}
	server->switcher_active = true;
	server->switcher_shown = false;
	server->switcher_hold = hold;
	snprintf(server->switcher_sel, sizeof(server->switcher_sel), "%s", sel->name);
	wl_event_source_timer_update(server->switcher_timer, SWITCHER_DELAY_MS);
}

/* The modifiers changed: letting go of the held one switches */
void switcher_modifiers(struct akasha_server *server, uint32_t mods) {
	if (server->switcher_active && (mods & server->switcher_hold) != server->switcher_hold) {
		switcher_end(server, true);
	}
}

/* A key while it's up: Escape gives up, Return switches now, arrows move.
 * True if the key was one of those. */
bool switcher_key(struct akasha_server *server, xkb_keysym_t sym) {
	switch (sym) {
	case XKB_KEY_Escape:
		switcher_end(server, false);
		return true;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		switcher_end(server, true);
		return true;
	case XKB_KEY_Left:
	case XKB_KEY_Up:
		switcher_step(server, true);
		return true;
	case XKB_KEY_Right:
	case XKB_KEY_Down:
		switcher_step(server, false);
		return true;
	default:
		return false;
	}
}

void switcher_finish(struct akasha_server *server) {
	if (server->switcher_timer) {
		wl_event_source_remove(server->switcher_timer);
		server->switcher_timer = NULL;
	}
	server->switcher_active = false;
}
