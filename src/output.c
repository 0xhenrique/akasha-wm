#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include "akasha.h"

static void handle_frame(struct wl_listener *listener, void *data) {
	struct akasha_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene_output *scene_output = wlr_scene_get_scene_output(
		output->server->scene, output->wlr_output);
	/* fades where they are now, for this frame */
	fade_step(output->server);
	if (output->gamma_dirty) {
		output->gamma_dirty = false;
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		struct wlr_gamma_control_v1 *gamma = wlr_gamma_control_manager_v1_get_control(
			output->server->gamma_mgr, output->wlr_output);
		if (wlr_scene_output_build_state(scene_output, &state, NULL)) {
			if (!wlr_gamma_control_v1_apply(gamma, &state) ||
					!wlr_output_test_state(output->wlr_output, &state)) {
				wlr_gamma_control_v1_send_failed_and_destroy(gamma);
				wlr_output_state_finish(&state);
				wlr_output_state_init(&state);
				wlr_scene_output_build_state(scene_output, &state, NULL);
			}
			wlr_output_commit_state(output->wlr_output, &state);
		}
		wlr_output_state_finish(&state);
	} else {
		wlr_scene_output_commit(scene_output, NULL);
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void handle_request_state(struct wl_listener *listener, void *data) {
	struct akasha_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(output->wlr_output, event->state);
}

static struct akasha_output *output_from_wlr(struct akasha_server *server, struct wlr_output *wo) {
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wlr_output == wo) {
			return output;
		}
	}
	return NULL;
}

void output_manager_update(struct akasha_server *server) {
	if (server->shutting_down) {
		return;
	}
	struct wlr_output_configuration_v1 *config = wlr_output_configuration_v1_create();
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		struct wlr_output_configuration_head_v1 *head =
			wlr_output_configuration_head_v1_create(config, output->wlr_output);
		/* a screen that is only powered off is still part of the setup */
		head->state.enabled = head->state.enabled || output->powered_off;
		struct wlr_box box;
		wlr_output_layout_get_box(server->output_layout, output->wlr_output, &box);
		if (!wlr_box_empty(&box)) {
			head->state.x = box.x;
			head->state.y = box.y;
		}
	}
	wlr_output_manager_v1_set_configuration(server->output_manager, config);
}

/* puts an output into (or takes it out) the layout, with its panes */
static void output_place(struct akasha_output *output, bool enabled,
		bool has_position, int x, int y) {
	struct akasha_server *server = output->server;
	struct wlr_output *wo = output->wlr_output;
	if (!enabled) {
		if (output->root) {
			pane_output_remove(output);
		}
		layers_output_gone(server, wo);
		wlr_output_layout_remove(server->output_layout, wo);
		return;
	}
	struct wlr_output_layout_output *lo = has_position ?
		wlr_output_layout_add(server->output_layout, wo, x, y) :
		wlr_output_layout_add_auto(server->output_layout, wo);
	if (!wlr_scene_get_scene_output(server->scene, wo)) {
		struct wlr_scene_output *so = wlr_scene_output_create(server->scene, wo);
		wlr_scene_output_layout_add_output(server->scene_layout, lo, so);
	}
	if (!output->root) {
		pane_output_add(output);
	}
	wlr_xcursor_manager_load(server->cursor_mgr, wo->scale);
}

static struct wlr_output_mode *find_mode(struct wlr_output *wo, const struct output_config *oc) {
	struct wlr_output_mode *mode, *best = NULL;
	wl_list_for_each(mode, &wo->modes, link) {
		if (mode->width != oc->width || mode->height != oc->height) {
			continue;
		}
		/* with a refresh rate = the closest one | without = the highest */
		if (!best || (oc->refresh_mhz ?
				abs(mode->refresh - oc->refresh_mhz) < abs(best->refresh - oc->refresh_mhz) :
				mode->refresh > best->refresh)) {
			best = mode;
		}
	}
	return best;
}

static void state_from_config(struct wlr_output *wo, const struct output_config *oc,
		struct wlr_output_state *state, bool use_mode) {
	wlr_output_state_set_enabled(state, !(oc && oc->disable));
	if (oc && oc->disable) {
		return;
	}
	struct wlr_output_mode *mode = NULL;
	if (use_mode && oc && oc->width > 0) {
		mode = find_mode(wo, oc);
		if (!mode && wl_list_empty(&wo->modes)) {
			wlr_output_state_set_custom_mode(state, oc->width, oc->height, oc->refresh_mhz);
		}
	}
	if (!mode && !(use_mode && oc && oc->width > 0 && wl_list_empty(&wo->modes))) {
		mode = wlr_output_preferred_mode(wo);
	}
	if (mode) {
		wlr_output_state_set_mode(state, mode);
	}
	if (oc && oc->scale > 0) {
		wlr_output_state_set_scale(state, oc->scale);
	}
	if (oc && oc->transform >= 0) {
		wlr_output_state_set_transform(state, oc->transform);
	}
}

void output_configure(struct akasha_output *output) {
	struct akasha_server *server = output->server;
	struct wlr_output *wo = output->wlr_output;
	const struct output_config *oc = config_output(server, wo->name);

	/* a reload doesn't wake a powered-off screen */
	if (output->powered_off && !(oc && oc->disable)) {
		output_place(output, true, oc && oc->has_position, oc ? oc->x : 0, oc ? oc->y : 0);
		return;
	}
	output->powered_off = false;

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	state_from_config(wo, oc, &state, true);
	bool ok = wlr_output_commit_state(wo, &state);
	wlr_output_state_finish(&state);
	if (!ok) {
		alog("output %s: configuration rejected, falling back to its preferred mode", wo->name);
		wlr_output_state_init(&state);
		state_from_config(wo, oc, &state, false);
		wlr_output_commit_state(wo, &state);
		wlr_output_state_finish(&state);
	}
	output_place(output, wo->enabled, oc && oc->has_position, oc ? oc->x : 0, oc ? oc->y : 0);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct akasha_output *output = wl_container_of(listener, output, destroy);
	struct akasha_server *server = output->server;
	layers_output_gone(server, output->wlr_output);
	if (output->root) {
		pane_output_remove(output);
	}
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
	output_manager_update(server);
	refocus(server);
}

static void handle_new_output(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;
	if (server->new_output_name) {
		wlr_output_set_name(wlr_output, server->new_output_name);
	}

	wlr_output_init_render(wlr_output, server->allocator, server->renderer);

	struct akasha_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;
	output->frame.notify = handle_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = handle_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->destroy.notify = handle_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);
	/* append it so the first connected output stays primary */
	wl_list_insert(server->outputs.prev, &output->link);

	output_configure(output);
	output_manager_update(server);
	refocus(server);
}

static void handle_layout_change(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, layout_change);
	arrange(server);
	layers_arrange(server);
	session_lock_arrange(server);
	output_manager_update(server);
}

/* wlr-output-management (wlr-randr, kanshi): test everything, then commit everything */
/* What wlroots lets through but akasha can't use: wlr-randr --scale 1e6 */
static bool head_sane(const struct wlr_output_configuration_head_v1 *head) {
	const struct wlr_output_head_v1_state *s = &head->state;
	if (!s->enabled) {
		return true;
	}
	return s->scale >= 0.1f && s->scale <= OUTPUT_SCALE_MAX &&
		abs(s->x) <= OUTPUT_POS_MAX && abs(s->y) <= OUTPUT_POS_MAX &&
		s->custom_mode.width <= OUTPUT_SIZE_MAX && s->custom_mode.height <= OUTPUT_SIZE_MAX;
}

static void output_manager_apply(struct akasha_server *server,
		struct wlr_output_configuration_v1 *config, bool test_only) {
	bool ok = true;
	struct wlr_output_configuration_head_v1 *head;
	wl_list_for_each(head, &config->heads, link) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_head_v1_state_apply(&head->state, &state);
		ok = ok && head_sane(head) && wlr_output_test_state(head->state.output, &state);
		wlr_output_state_finish(&state);
	}
	if (ok && !test_only) {
		wl_list_for_each(head, &config->heads, link) {
			struct wlr_output_state state;
			wlr_output_state_init(&state);
			wlr_output_head_v1_state_apply(&head->state, &state);
			ok = wlr_output_commit_state(head->state.output, &state) && ok;
			wlr_output_state_finish(&state);
			struct akasha_output *output = output_from_wlr(server, head->state.output);
			if (output) {
				/* an explicit configuration replaces the power state */
				output->powered_off = false;
				output_place(output, head->state.enabled, true, head->state.x, head->state.y);
			}
		}
	}
	if (ok) {
		wlr_output_configuration_v1_send_succeeded(config);
	} else {
		wlr_output_configuration_v1_send_failed(config);
	}
	wlr_output_configuration_v1_destroy(config);
	if (!test_only) {
		output_manager_update(server);
		refocus(server);
	}
}

static void handle_output_manager_apply(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, output_manager_apply);
	output_manager_apply(server, data, false);
}

static void handle_output_manager_test(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, output_manager_test);
	output_manager_apply(server, data, true);
}

/* Screen off/on without leaving the layout, so panes and buffers stay put */
static void output_set_power(struct akasha_output *output, bool on) {
	struct wlr_output *wo = output->wlr_output;
	if (on ? !output->powered_off : (output->powered_off || !wo->enabled)) {
		return;
	}
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, on);
	if (on && wo->current_mode) {
		wlr_output_state_set_mode(&state, wo->current_mode);
	}
	bool ok = wlr_output_commit_state(wo, &state);
	wlr_output_state_finish(&state);
	if (!ok) {
		alog("output %s: could not turn %s", wo->name, on ? "on" : "off");
		return;
	}
	output->powered_off = !on;
	output_manager_update(output->server);
	arrange(output->server); /* buffers on it are (no longer) suspended */
}

static void handle_output_power_set_mode(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, output_power_set_mode);
	struct wlr_output_power_v1_set_mode_event *event = data;
	struct akasha_output *output = output_from_wlr(server, event->output);
	if (output) {
		output_set_power(output, event->mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);
	}
}

/* power on|off|toggle (default): every output; toggle turns all off if any is on */
void output_power(struct akasha_server *server, const Arg *arg) {
	const char *how = arg && arg->s ? arg->s : "toggle";
	bool on;
	if (strcmp(how, "on") == 0) {
		on = true;
	} else if (strcmp(how, "off") == 0) {
		on = false;
	} else if (strcmp(how, "toggle") == 0) {
		on = true;
		struct akasha_output *output;
		wl_list_for_each(output, &server->outputs, link) {
			if (output->wlr_output->enabled) {
				on = false;
			}
		}
	} else {
		alog("power: expected on, off or toggle, got '%s'", how);
		return;
	}
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		output_set_power(output, on);
	}
}


/*
 * Virtual (headless) outputs: plugged and unplugged by name, the way a monitor
 * comes and goes. Used by the tests; only outputs of the headless backend.
 */
static void find_headless(struct wlr_backend *backend, void *data) {
	if (wlr_backend_is_headless(backend)) {
		*(struct wlr_backend **)data = backend;
	}
}

const char *output_headless_add(struct akasha_server *server, const char *name) {
	struct wlr_backend *headless = NULL;
	if (!server->backend) {
		return "no backend";
	}
	if (wlr_backend_is_multi(server->backend)) {
		wlr_multi_for_each_backend(server->backend, find_headless, &headless);
	} else if (wlr_backend_is_headless(server->backend)) {
		headless = server->backend;
	}
	if (!headless) {
		return "no headless backend";
	}
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (strcmp(output->wlr_output->name, name) == 0) {
			return "name taken";
		}
	}
	server->new_output_name = name;
	wlr_headless_add_output(headless, 1280, 720);
	server->new_output_name = NULL;
	return NULL;
}

const char *output_headless_remove(struct akasha_server *server, const char *name) {
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (strcmp(output->wlr_output->name, name) == 0) {
			if (!wlr_output_is_headless(output->wlr_output)) {
				return "not a headless output";
			}
			wlr_output_destroy(output->wlr_output);
			return NULL;
		}
	}
	return "no such output";
}

void output_init(struct akasha_server *server) {
	server->output_layout = wlr_output_layout_create(server->wl_display);
	wlr_xdg_output_manager_v1_create(server->wl_display, server->output_layout);
	server->layout_change.notify = handle_layout_change;
	wl_signal_add(&server->output_layout->events.change, &server->layout_change);

	wl_list_init(&server->outputs);
	wl_list_init(&server->saved_layouts);
	server->new_output.notify = handle_new_output;
	wl_signal_add(&server->backend->events.new_output, &server->new_output);

	server->output_manager = wlr_output_manager_v1_create(server->wl_display);
	server->output_manager_apply.notify = handle_output_manager_apply;
	wl_signal_add(&server->output_manager->events.apply, &server->output_manager_apply);
	server->output_manager_test.notify = handle_output_manager_test;
	wl_signal_add(&server->output_manager->events.test, &server->output_manager_test);

	struct wlr_output_power_manager_v1 *power =
		wlr_output_power_manager_v1_create(server->wl_display);
	server->output_power_set_mode.notify = handle_output_power_set_mode;
	wl_signal_add(&power->events.set_mode, &server->output_power_set_mode);
}

void output_finish(struct akasha_server *server) {
	wl_list_remove(&server->new_output.link);
	wl_list_remove(&server->layout_change.link);
	wl_list_remove(&server->output_manager_apply.link);
	wl_list_remove(&server->output_manager_test.link);
	wl_list_remove(&server->output_power_set_mode.link);
	pane_saved_finish(server);
}
