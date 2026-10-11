/* security-context-v1: clients a sandbox (Flatpak) connects through a socket
 * of its own don't see the protocols that would let them read the clipboard,
 * capture the screen, inject input, lock the screen or draw over everything.
 * Screen sharing still works for them through the portal, which runs outside. */
#include <string.h>
#include <wlr/types/wlr_security_context_v1.h>
#include "akasha.h"

static const char *const privileged[] = {
	"zwlr_layer_shell_v1",
	"ext_session_lock_manager_v1",
	"zwlr_data_control_manager_v1",
	"ext_data_control_manager_v1",
	"ext_image_copy_capture_manager_v1",
	"ext_output_image_capture_source_manager_v1",
	"ext_foreign_toplevel_image_capture_source_manager_v1",
	"ext_foreign_toplevel_list_v1",
	"zwlr_screencopy_manager_v1",
	"zwlr_export_dmabuf_manager_v1",
	"zwlr_foreign_toplevel_manager_v1",
	"zwlr_gamma_control_manager_v1",
	"zwlr_output_manager_v1",
	"zwlr_output_power_manager_v1",
	"zwp_virtual_keyboard_manager_v1",
	"zwlr_virtual_pointer_manager_v1",
	"zwp_input_method_manager_v2",
	"ext_idle_notifier_v1", /* when the user is away */
	"wp_security_context_manager_v1", /* no nesting */
};

static bool is_privileged(const struct wl_global *global) {
	const char *name = wl_global_get_interface(global)->name;
	for (size_t i = 0; i < LENGTH(privileged); i++) {
		if (strcmp(name, privileged[i]) == 0) {
			return true;
		}
	}
	return false;
}

static bool global_filter(const struct wl_client *client, const struct wl_global *global,
		void *data) {
	struct akasha_server *server = data;
	return !is_privileged(global) ||
		!wlr_security_context_manager_v1_lookup_client(server->security_context, client);
}

static const char *or_dash(const char *s) {
	return s && *s ? s : "-";
}

static void handle_commit(struct wl_listener *listener, void *data) {
	struct wlr_security_context_v1_commit_event *event = data;
	alog("sandbox %s for %s (%s): no privileged protocols",
		or_dash(event->state->sandbox_engine), or_dash(event->state->app_id),
		or_dash(event->state->instance_id));
}

void sandbox_init(struct akasha_server *server) {
	server->security_context = wlr_security_context_manager_v1_create(server->wl_display);
	server->security_context_commit.notify = handle_commit;
	wl_signal_add(&server->security_context->events.commit, &server->security_context_commit);
	wl_display_set_global_filter(server->wl_display, global_filter, server);
}

void sandbox_finish(struct akasha_server *server) {
	wl_list_remove(&server->security_context_commit.link);
}
