#define _GNU_SOURCE
#include <dirent.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/util/log.h>
#include "akasha.h"

void alog(const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	fputs("akasha: ", stderr);
	vfprintf(stderr, fmt, args);
	fputc('\n', stderr);
	va_end(args);
}

static int handle_signal(int signal, void *data) {
	struct akasha_server *server = data;
	wl_display_terminate(server->wl_display);
	return 0;
}

/* Nested, the backend goes away with the host display (the X server or
 * Wayland compositor akasha runs in quit or crashed): detach from it and
 * exit cleanly, instead of tripping wlroots' listener assertions. */
static void handle_backend_destroy(struct wl_listener *listener, void *data) {
	struct akasha_server *server = wl_container_of(listener, server, backend_destroy);
	alog("backend gone (host display closed?); exiting");
	wl_list_remove(&server->backend_destroy.link);
	wl_list_remove(&server->new_input.link);
	wl_list_init(&server->new_input.link);
	wl_list_remove(&server->new_output.link);
	wl_list_init(&server->new_output.link);
	server->backend = NULL;
	wl_display_terminate(server->wl_display);
}

static bool parse_modkey(const char *s, uint32_t *out) {
	if (strcasecmp(s, "super") == 0 || strcasecmp(s, "logo") == 0 ||
			strcasecmp(s, "win") == 0) {
		*out = WLR_MODIFIER_LOGO;
	} else if (strcasecmp(s, "alt") == 0) {
		*out = WLR_MODIFIER_ALT;
	} else if (strcasecmp(s, "ctrl") == 0) {
		*out = WLR_MODIFIER_CTRL;
	} else {
		return false;
	}
	return true;
}

static void usage(const char *argv0) {
	printf("Usage: %s [-s startup command] [-m super|alt|ctrl] [-v] [-d]\n", argv0);
}

static bool driver_is_nvidia(const char *render_node, bool *found) {
	char link[512], target[512];
	snprintf(link, sizeof(link), "/sys/class/drm/%s/device/driver", render_node);
	ssize_t len = readlink(link, target, sizeof(target) - 1);
	if (len <= 0) {
		return false;
	}
	target[len] = '\0';
	*found = true;
	const char *name = strrchr(target, '/');
	return strcmp(name ? name + 1 : target, "nvidia") == 0;
}

/* The vendor's json in one directory, set as the only vendor */
static bool egl_vendor_pick(const char *dir, const char *want) {
	DIR *d = opendir(dir);
	if (!d) {
		return false;
	}
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t len = strlen(e->d_name);
		if (strstr(e->d_name, want) && len > 5 &&
				strcmp(e->d_name + len - 5, ".json") == 0) {
			char path[4096];
			snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
			closedir(d);
			setenv("__EGL_VENDOR_LIBRARY_FILENAMES", path, true);
			return true;
		}
	}
	closedir(d);
	return false;
}

/*
 * With only NVIDIA (or only Mesa) GPUs, glvnd would still load every EGL
 * vendor it finds: Mesa's on an NVIDIA machine pulls in libgallium and
 * libLLVM, ~120 MB of RSS for nothing. Only the matching vendor is loaded.
 * __EGL_VENDOR_LIBRARY_DIRS (Guix sets it to its profiles) is where to
 * look; a FILENAMES set by the user wins.
 */
static bool egl_vendor_restrict(void) {
	if (!restrict_egl_vendor || getenv("__EGL_VENDOR_LIBRARY_FILENAMES")) {
		return false;
	}
	DIR *drm = opendir("/sys/class/drm");
	if (!drm) {
		return false;
	}
	int nvidia = 0, other = 0;
	struct dirent *e;
	while ((e = readdir(drm))) {
		bool found = false;
		if (strncmp(e->d_name, "renderD", 7) == 0) {
			bool is_nvidia = driver_is_nvidia(e->d_name, &found);
			nvidia += found && is_nvidia;
			other += found && !is_nvidia;
		}
	}
	closedir(drm);
	if ((nvidia > 0) == (other > 0)) {
		return false;
	}
	const char *want = nvidia ? "nvidia" : "mesa";

	const char *env = getenv("__EGL_VENDOR_LIBRARY_DIRS");
	if (env && *env) {
		/* glvnd's own search path: only there */
		char *dirs = strdup(env), *save = NULL;
		bool picked = false;
		for (char *dir = strtok_r(dirs, ":", &save); dir && !picked;
				dir = strtok_r(NULL, ":", &save)) {
			picked = egl_vendor_pick(dir, want);
		}
		free(dirs);
		return picked;
	}
	static const char *dirs[] = { "/etc/glvnd/egl_vendor.d", "/usr/share/glvnd/egl_vendor.d" };
	for (size_t i = 0; i < LENGTH(dirs); i++) {
		if (egl_vendor_pick(dirs[i], want)) {
			return true;
		}
	}
	return false;
}

/* needed on nvidia */
static bool init_explicit_sync(struct akasha_server *server) {
	if (!server->renderer->features.timeline || !server->backend->features.timeline) {
		return false;
	}
	int drm_fd = wlr_renderer_get_drm_fd(server->renderer);
	return drm_fd >= 0 &&
		wlr_linux_drm_syncobj_manager_v1_create(server->wl_display, 1, drm_fd);
}

int main(int argc, char *argv[]) {
	char *startup_cmd = NULL;
	enum wlr_log_importance log_level = WLR_ERROR;
	struct akasha_server server = { 0 };

	int c;
	while ((c = getopt(argc, argv, "s:m:vdh")) != -1) {
		switch (c) {
		case 's':
			startup_cmd = optarg;
			break;
		case 'm':
			server.modkey_forced = true;
			if (!parse_modkey(optarg, &server.modkey)) {
				fprintf(stderr, "unknown modifier: %s\n", optarg);
				usage(argv[0]);
				return 1;
			}
			break;
		case 'v':
			log_level = WLR_INFO;
			break;
		case 'd':
			log_level = WLR_DEBUG;
			break;
		default:
			usage(argv[0]);
			return c == 'h' ? 0 : 1;
		}
	}
	if (optind < argc) {
		usage(argv[0]);
		return 1;
	}
	/* Writing to a client that hung up (IPC, Xwayland) must fail with EPIPE,
	 * not kill the whole session. Children get the default back. */
	signal(SIGPIPE, SIG_IGN);
	wlr_log_init(log_level, NULL);
	config_load(&server, false);

	server.wl_display = wl_display_create();
	struct wl_event_loop *loop = wl_display_get_event_loop(server.wl_display);

	bool egl_restricted = egl_vendor_restrict();
	server.backend = wlr_backend_autocreate(loop, &server.session);
	if (server.backend == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_backend");
		return 1;
	}
	server.backend_destroy.notify = handle_backend_destroy;
	wl_signal_add(&server.backend->events.destroy, &server.backend_destroy);
	server.renderer = wlr_renderer_autocreate(server.backend);
	if (server.renderer == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_renderer");
		return 1;
	}
	if (egl_restricted) {
		/* glvnd has read it by now so don't pass it on to clients */
		unsetenv("__EGL_VENDOR_LIBRARY_FILENAMES");
	}
	wlr_renderer_init_wl_display(server.renderer, server.wl_display);
	server.allocator = wlr_allocator_autocreate(server.backend, server.renderer);
	if (server.allocator == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_allocator");
		return 1;
	}
	bool explicit_sync = init_explicit_sync(&server);

	server.compositor = wlr_compositor_create(server.wl_display, 6, server.renderer);
	wlr_subcompositor_create(server.wl_display);
	wlr_data_device_manager_create(server.wl_display);
	wlr_primary_selection_v1_device_manager_create(server.wl_display);
	wlr_viewporter_create(server.wl_display);
	wlr_screencopy_manager_v1_create(server.wl_display);

	output_init(&server);

	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(server.scene, server.output_layout);
	server.layer_bg = wlr_scene_tree_create(&server.scene->tree);
	server.layer_background = wlr_scene_tree_create(&server.scene->tree);
	server.layer_bottom = wlr_scene_tree_create(&server.scene->tree);
	server.layer_buffers = wlr_scene_tree_create(&server.scene->tree);
	server.layer_border = wlr_scene_tree_create(&server.scene->tree);
	for (size_t i = 0; i < LENGTH(server.border); i++) {
		server.border[i] = wlr_scene_rect_create(server.layer_border, 0, 0,
			server.config.border_color);
	}
	server.layer_top = wlr_scene_tree_create(&server.scene->tree);
	server.layer_popups = wlr_scene_tree_create(&server.scene->tree);
	server.layer_fullscreen = wlr_scene_tree_create(&server.scene->tree);
	server.layer_unmanaged = wlr_scene_tree_create(&server.scene->tree);
	server.layer_backdrop = wlr_scene_tree_create(&server.scene->tree);
	server.backdrop = wlr_scene_rect_create(server.layer_backdrop, 0, 0, server.config.bgcolor);
	wlr_scene_node_set_enabled(&server.backdrop->node, false);
	server.layer_overlay = wlr_scene_tree_create(&server.scene->tree);
	server.layer_drag = wlr_scene_tree_create(&server.scene->tree);
	server.bg = wlr_scene_rect_create(server.layer_bg, 0, 0, server.config.bgcolor);
	session_init(&server);
	toplevels_init(&server);
	sandbox_init(&server);

	wl_list_init(&server.buffers);
	wl_list_init(&server.dialogs);
	wl_list_init(&server.fades);
	wl_list_init(&server.kills);
	wallpaper_init(&server);
	xdg_init(&server);
	layer_init(&server);
	input_init(&server);
	constraint_init(&server);

	struct wl_event_source *sigint =
		wl_event_loop_add_signal(loop, SIGINT, handle_signal, &server);
	struct wl_event_source *sigterm =
		wl_event_loop_add_signal(loop, SIGTERM, handle_signal, &server);

	const char *socket = wl_display_add_socket_auto(server.wl_display);
	if (!socket) {
		wlr_backend_destroy(server.backend);
		return 1;
	}
	if (!wlr_backend_start(server.backend)) {
		wlr_backend_destroy(server.backend);
		wl_display_destroy(server.wl_display);
		return 1;
	}

	setenv("WAYLAND_DISPLAY", socket, true);
	setenv("XDG_SESSION_TYPE", "wayland", true);
	char pid[16];
	snprintf(pid, sizeof(pid), "%d", (int)getpid());
	setenv("AKASHA_PID", pid, true);
	ipc_init(&server, socket);
	config_watch_init(&server);
#ifdef XWAYLAND
	xwayland_init(&server);
#endif

	if (server.session) {
		/* allow D-Bus activated services find this session. */
		Arg env = { .s = "dbus-update-activation-environment --systemd "
			"WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE AKASHA_SOCKET" };
		spawn(&server, &env);
	}
	overlay_start(&server);
	wallpaper_apply(&server);
	for (size_t i = 0; i < server.config.n_autostart; i++) {
		Arg arg = { .s = server.config.autostart[i] };
		spawn(&server, &arg);
	}
	if (startup_cmd) {
		Arg arg = { .s = startup_cmd };
		spawn(&server, &arg);
	}

	alog("running on WAYLAND_DISPLAY=%s (%s, modifier: %s, explicit sync: %s)",
		socket, server.session ? "session" : "nested",
		server.modkey == WLR_MODIFIER_LOGO ? "super" :
		server.modkey == WLR_MODIFIER_ALT ? "alt" : "ctrl",
		explicit_sync ? "yes" : "no");
	wl_display_run(server.wl_display);
	server.shutting_down = true;
	fade_finish(&server);
	switcher_finish(&server);
	overlay_stop(&server);
	wallpaper_finish(&server);
	kills_finish(&server);

	if (server.session) {
		Arg env = { .s = "systemctl --user unset-environment "
			"WAYLAND_DISPLAY DISPLAY AKASHA_SOCKET" };
		spawn(&server, &env);
	}
	config_watch_finish(&server);
	ipc_finish(&server);
	wl_display_destroy_clients(server.wl_display);
#ifdef XWAYLAND
	xwayland_finish(&server);
#endif
	wl_event_source_remove(sigint);
	wl_event_source_remove(sigterm);
	xdg_finish(&server);
	layer_finish(&server);
	session_finish(&server);
	toplevels_finish(&server);
	sandbox_finish(&server);
	constraint_finish(&server);
	input_finish(&server);
	output_finish(&server);

	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	if (server.backend) {
		wl_list_remove(&server.backend_destroy.link);
		wlr_backend_destroy(server.backend);
	}
	wl_display_destroy(server.wl_display);
	config_finish(&server);
	return 0;
}
