/*
 * akasha-test-sandbox list: prints the globals a normal client sees.
 * akasha-test-sandbox sandboxed PATH [SECONDS]: makes a security context
 * listening on PATH (engine "akasha-test", app id "org.example.Test",
 * instance "1"), like Flatpak does, prints the globals a client connecting
 * there sees, then keeps the socket open for SECONDS so others can connect.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <wayland-client.h>
#include "security-context-v1-client-protocol.h"

static struct wp_security_context_manager_v1 *manager;

static void global(void *data, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (data) {
		printf("%s\n", iface);
	} else if (strcmp(iface, wp_security_context_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &wp_security_context_manager_v1_interface, 1);
	}
}

static void global_remove(void *data, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

static void list_globals(struct wl_display *display) {
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, (void *)1);
	wl_display_roundtrip(display);
	wl_registry_destroy(registry);
	fflush(stdout);
}

int main(int argc, char *argv[]) {
	if (argc < 2) {
		return 2;
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	if (strcmp(argv[1], "list") == 0) {
		list_globals(display);
		wl_display_disconnect(display);
		return 0;
	}
	if (strcmp(argv[1], "sandboxed") != 0 || argc < 3) {
		return 2;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!manager) {
		fprintf(stderr, "sandbox: no security context manager\n");
		return 1;
	}

	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	if (strlen(argv[2]) >= sizeof(addr.sun_path)) {
		return 1;
	}
	strcpy(addr.sun_path, argv[2]);
	unlink(argv[2]);
	int listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	int close_fds[2];
	if (listen_fd < 0 || bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
			listen(listen_fd, 8) < 0 || pipe2(close_fds, O_CLOEXEC) < 0) {
		perror("sandbox");
		return 1;
	}
	struct wp_security_context_v1 *context =
		wp_security_context_manager_v1_create_listener(manager, listen_fd, close_fds[0]);
	close(listen_fd);
	close(close_fds[0]);
	wp_security_context_v1_set_sandbox_engine(context, "akasha-test");
	wp_security_context_v1_set_app_id(context, "org.example.Test");
	wp_security_context_v1_set_instance_id(context, "1");
	wp_security_context_v1_commit(context);
	wl_display_roundtrip(display);

	struct wl_display *boxed = wl_display_connect(argv[2]);
	if (!boxed) {
		fprintf(stderr, "sandbox: cannot connect to %s\n", argv[2]);
		return 1;
	}
	list_globals(boxed);
	wl_display_disconnect(boxed);

	if (argc > 3) {
		sleep(atoi(argv[3]));
	}
	wp_security_context_v1_destroy(context);
	wp_security_context_manager_v1_destroy(manager);
	wl_registry_destroy(registry);
	close(close_fds[1]); /* the compositor stops listening */
	wl_display_disconnect(display);
	return 0;
}
