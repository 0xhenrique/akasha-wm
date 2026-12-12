/*
 * akasha-test-clip: clipboard through ext-data-control.
 *   set TEXT        owns the clipboard until someone else copies
 *   mime TYPE DATA  the same, offering only TYPE (image/png...)
 *   file TYPE PATH  the same with the bytes of a file (a real picture)
 *   get [TYPE]      prints the clipboard (text, or TYPE)
 *   mimes           prints the types the clipboard offers, one per line
 *   big N           like set, with N bytes of "a" (more than a pipe holds)
 *   hold            starts a paste and never reads it (an app that hangs)
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>
#include "ext-data-control-v1-client-protocol.h"

static struct wl_seat *seat;
static struct ext_data_control_manager_v1 *manager;
static const char *text, *want = "text/plain;charset=utf-8";
static size_t text_len;
static bool done, has_want;
static char offered[4096];
static struct ext_data_control_offer_v1 *selection;

static void global(void *d, struct wl_registry *r, uint32_t name, const char *iface,
		uint32_t version) {
	if (strcmp(iface, wl_seat_interface.name) == 0 && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	} else if (strcmp(iface, ext_data_control_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(r, name, &ext_data_control_manager_v1_interface, 1);
	}
}

static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
}

static const struct wl_registry_listener registry_listener = { global, global_remove };

static void source_send(void *d, struct ext_data_control_source_v1 *s, const char *mime, int32_t fd) {
	if (write(fd, text, text_len) < 0) {
		perror("write");
	}
	close(fd);
}

static void source_cancelled(void *d, struct ext_data_control_source_v1 *s) {
	done = true;
}

static const struct ext_data_control_source_v1_listener source_listener = {
	source_send, source_cancelled,
};

static void offer_mime(void *d, struct ext_data_control_offer_v1 *o, const char *mime) {
	if (strcmp(mime, want) == 0) {
		has_want = true;
	}
	size_t len = strlen(offered);
	snprintf(offered + len, sizeof(offered) - len, "%s\n", mime);
}

static const struct ext_data_control_offer_v1_listener offer_listener = { offer_mime };

static void device_data_offer(void *d, struct ext_data_control_device_v1 *dev,
		struct ext_data_control_offer_v1 *o) {
	has_want = false;
	offered[0] = '\0';
	ext_data_control_offer_v1_add_listener(o, &offer_listener, NULL);
}

static void device_selection(void *d, struct ext_data_control_device_v1 *dev,
		struct ext_data_control_offer_v1 *o) {
	selection = o;
	done = true;
}

static void device_finished(void *d, struct ext_data_control_device_v1 *dev) {
	done = true;
}

static void device_primary(void *d, struct ext_data_control_device_v1 *dev,
		struct ext_data_control_offer_v1 *o) {
}

static const struct ext_data_control_device_v1_listener device_listener = {
	device_data_offer, device_selection, device_finished, device_primary,
};

int main(int argc, char *argv[]) {
	const char *cmd = argc > 1 ? argv[1] : "";
	bool set = strcmp(cmd, "set") == 0, big = strcmp(cmd, "big") == 0;
	bool file = strcmp(cmd, "file") == 0;
	bool typed = strcmp(cmd, "mime") == 0 || file;
	if (argc < 2 || ((set || big) && argc < 3) || (typed && argc < 4)) {
		fprintf(stderr, "usage: clip set TEXT | mime TYPE DATA | file TYPE PATH | big N | get [TYPE] | mimes | hold\n");
		return 2;
	}
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!seat || !manager) {
		fprintf(stderr, "clip: data control unsupported\n");
		return 1;
	}
	struct ext_data_control_device_v1 *device =
		ext_data_control_manager_v1_get_data_device(manager, seat);

	if (set || big || typed) {
		if (big) {
			size_t n = strtoul(argv[2], NULL, 10);
			char *buf = malloc(n + 1);
			memset(buf, 'a', n);
			buf[n] = '\0';
			text = buf;
		} else {
			text = argv[typed ? 3 : 2];
		}
		text_len = text ? strlen(text) : 0;
		if (file) {
			FILE *in = fopen(argv[3], "rb");
			static char contents[1 << 20];
			text_len = in ? fread(contents, 1, sizeof(contents), in) : 0;
			if (!in) {
				perror(argv[3]);
				return 1;
			}
			fclose(in);
			text = contents;
		}
		struct ext_data_control_source_v1 *source =
			ext_data_control_manager_v1_create_data_source(manager);
		ext_data_control_source_v1_add_listener(source, &source_listener, NULL);
		if (typed) {
			ext_data_control_source_v1_offer(source, argv[2]);
		} else {
			ext_data_control_source_v1_offer(source, "text/plain;charset=utf-8");
			ext_data_control_source_v1_offer(source, "text/plain");
		}
		ext_data_control_device_v1_set_selection(device, source);
		while (!done && wl_display_dispatch(display) != -1) {
		}
		return 0;
	}

	if (strcmp(cmd, "get") == 0 && argc > 2) {
		want = argv[2];
	}
	ext_data_control_device_v1_add_listener(device, &device_listener, NULL);
	while (!done && wl_display_dispatch(display) != -1) {
	}
	if (strcmp(cmd, "mimes") == 0) {
		printf("%s", selection ? offered : "");
		return selection ? 0 : 1;
	}
	if (!selection || !has_want) {
		return 1;
	}
	int fds[2];
	if (pipe(fds) < 0) {
		return 1;
	}
	ext_data_control_offer_v1_receive(selection, want, fds[1]);
	close(fds[1]);
	wl_display_flush(display);
	if (strcmp(cmd, "hold") == 0) {
		printf("holding\n");
		fflush(stdout);
		sleep(60);
		return 0;
	}
	char buf[4096];
	ssize_t n;
	while ((n = read(fds[0], buf, sizeof(buf))) > 0) {
		fwrite(buf, 1, n, stdout);
	}
	printf("\n");
	return 0;
}
