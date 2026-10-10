/*
 * akasha-test-outputs: wlr-output-management client.
 *   list                     NAME enabled=0|1 pos=X,Y scale=S
 *   enable NAME X Y [SCALE]
 *   disable NAME
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include "wlr-output-management-unstable-v1-client-protocol.h"

struct head {
	struct zwlr_output_head_v1 *head;
	char name[64];
	bool enabled;
	int x, y;
	double scale;
};

static struct zwlr_output_manager_v1 *manager;
static struct head heads[16];
static int n_heads;
static uint32_t serial;
static bool have_serial;
static int result = -1;

static void head_name(void *d, struct zwlr_output_head_v1 *h, const char *name) {
	snprintf(((struct head *)d)->name, sizeof(heads[0].name), "%s", name);
}

static void head_description(void *d, struct zwlr_output_head_v1 *h, const char *s) {
}

static void head_physical_size(void *d, struct zwlr_output_head_v1 *h, int32_t w, int32_t ht) {
}

static void mode_size(void *d, struct zwlr_output_mode_v1 *m, int32_t w, int32_t h) {
}

static void mode_refresh(void *d, struct zwlr_output_mode_v1 *m, int32_t r) {
}

static void mode_preferred(void *d, struct zwlr_output_mode_v1 *m) {
}

static void mode_finished(void *d, struct zwlr_output_mode_v1 *m) {
	zwlr_output_mode_v1_destroy(m);
}

static const struct zwlr_output_mode_v1_listener mode_listener = {
	mode_size, mode_refresh, mode_preferred, mode_finished,
};

static void head_mode(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) {
	zwlr_output_mode_v1_add_listener(m, &mode_listener, NULL);
}

static void head_enabled(void *d, struct zwlr_output_head_v1 *h, int32_t enabled) {
	((struct head *)d)->enabled = enabled;
}

static void head_current_mode(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) {
}

static void head_position(void *d, struct zwlr_output_head_v1 *h, int32_t x, int32_t y) {
	((struct head *)d)->x = x;
	((struct head *)d)->y = y;
}

static void head_transform(void *d, struct zwlr_output_head_v1 *h, int32_t t) {
}

static void head_scale(void *d, struct zwlr_output_head_v1 *h, wl_fixed_t s) {
	((struct head *)d)->scale = wl_fixed_to_double(s);
}

static void head_finished(void *d, struct zwlr_output_head_v1 *h) {
}

static const struct zwlr_output_head_v1_listener head_listener = {
	head_name, head_description, head_physical_size, head_mode, head_enabled,
	head_current_mode, head_position, head_transform, head_scale, head_finished,
};

static void manager_head(void *d, struct zwlr_output_manager_v1 *m, struct zwlr_output_head_v1 *h) {
	if (n_heads == 16) {
		return;
	}
	struct head *head = &heads[n_heads++];
	head->head = h;
	head->scale = 1.0;
	zwlr_output_head_v1_add_listener(h, &head_listener, head);
}

static void manager_done(void *d, struct zwlr_output_manager_v1 *m, uint32_t s) {
	serial = s;
	have_serial = true;
}

static void manager_finished(void *d, struct zwlr_output_manager_v1 *m) {
}

static const struct zwlr_output_manager_v1_listener manager_listener = {
	manager_head, manager_done, manager_finished,
};

static void config_succeeded(void *d, struct zwlr_output_configuration_v1 *c) {
	result = 0;
}

static void config_failed(void *d, struct zwlr_output_configuration_v1 *c) {
	result = 1;
}

static void config_cancelled(void *d, struct zwlr_output_configuration_v1 *c) {
	result = 2;
}

static const struct zwlr_output_configuration_v1_listener config_listener = {
	config_succeeded, config_failed, config_cancelled,
};

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, zwlr_output_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &zwlr_output_manager_v1_interface, 1);
		zwlr_output_manager_v1_add_listener(manager, &manager_listener, NULL);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char *argv[]) {
	if (argc < 2) {
		fprintf(stderr, "usage: outputs list | enable NAME X Y [SCALE] | disable NAME\n");
		return 2;
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!manager) {
		fprintf(stderr, "outputs: output management unsupported\n");
		return 1;
	}
	while (!have_serial && wl_display_dispatch(display) != -1) {
	}

	if (strcmp(argv[1], "list") == 0) {
		for (int i = 0; i < n_heads; i++) {
			printf("%s enabled=%d pos=%d,%d scale=%g\n", heads[i].name, heads[i].enabled,
				heads[i].x, heads[i].y, heads[i].scale);
		}
		return 0;
	}

	bool enable = strcmp(argv[1], "enable") == 0;
	if ((enable && argc != 5 && argc != 6) || (!enable && (strcmp(argv[1], "disable") != 0 || argc != 3))) {
		return 2;
	}
	struct zwlr_output_configuration_v1 *config =
		zwlr_output_manager_v1_create_configuration(manager, serial);
	zwlr_output_configuration_v1_add_listener(config, &config_listener, NULL);
	bool found = false;
	for (int i = 0; i < n_heads; i++) {
		bool target = strcmp(heads[i].name, argv[2]) == 0;
		found |= target;
		bool on = target ? enable : heads[i].enabled;
		if (!on) {
			zwlr_output_configuration_v1_disable_head(config, heads[i].head);
			continue;
		}
		struct zwlr_output_configuration_head_v1 *ch =
			zwlr_output_configuration_v1_enable_head(config, heads[i].head);
		if (target) {
			zwlr_output_configuration_head_v1_set_position(ch, atoi(argv[3]), atoi(argv[4]));
			if (argc == 6) {
				zwlr_output_configuration_head_v1_set_scale(ch,
					wl_fixed_from_double(atof(argv[5])));
			}
		}
	}
	if (!found) {
		fprintf(stderr, "outputs: no output %s\n", argv[2]);
		return 1;
	}
	zwlr_output_configuration_v1_apply(config);
	while (result < 0 && wl_display_dispatch(display) != -1) {
	}
	printf("%s\n", result == 0 ? "succeeded" : result == 1 ? "failed" : "cancelled");
	return result;
}
