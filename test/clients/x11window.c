/*
 * akasha-test-x11window: an X11 window for Xwayland tests.
 *   -c CLASS   WM_CLASS class (instance is the lowercase "test")
 *   -d         also map a transient dialog
 *   -F         ask for fullscreen (_NET_WM_STATE) before mapping; prints
 *              "configure W H" whenever the main window's size changes
 *   -A SECS    SECS after mapping, ask to be activated (_NET_ACTIVE_WINDOW)
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

static bool fullscreen;

static xcb_atom_t atom(xcb_connection_t *c, const char *name) {
	xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c,
		xcb_intern_atom(c, false, strlen(name), name), NULL);
	xcb_atom_t a = r ? r->atom : XCB_NONE;
	free(r);
	return a;
}

static xcb_window_t make_window(xcb_connection_t *c, xcb_screen_t *s, const char *class,
		xcb_window_t transient_for) {
	xcb_window_t w = xcb_generate_id(c);
	uint32_t values[] = { s->black_pixel };
	xcb_create_window(c, XCB_COPY_FROM_PARENT, w, s->root, 0, 0, 300, 200, 0,
		XCB_WINDOW_CLASS_INPUT_OUTPUT, s->root_visual, XCB_CW_BACK_PIXEL, values);
	char wm_class[128];
	int len = snprintf(wm_class, sizeof(wm_class), "test%c%s", '\0', class) + 1;
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING,
		8, len, wm_class);
	if (transient_for) {
		xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_TRANSIENT_FOR,
			XCB_ATOM_WINDOW, 32, 1, &transient_for);
	}
	if (fullscreen && !transient_for) {
		xcb_atom_t fs = atom(c, "_NET_WM_STATE_FULLSCREEN");
		xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, atom(c, "_NET_WM_STATE"),
			XCB_ATOM_ATOM, 32, 1, &fs);
		uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
		xcb_change_window_attributes(c, w, XCB_CW_EVENT_MASK, &mask);
	}
	xcb_map_window(c, w);
	return w;
}

int main(int argc, char *argv[]) {
	const char *class = "TestX11";
	bool dialog = false;
	double activate_after = -1;
	int opt;
	while ((opt = getopt(argc, argv, "c:dFA:")) != -1) {
		if (opt == 'c') {
			class = optarg;
		} else if (opt == 'F') {
			fullscreen = true;
		} else if (opt == 'A') {
			activate_after = atof(optarg);
		} else if (opt == 'd') {
			dialog = true;
		} else {
			return 2;
		}
	}
	xcb_connection_t *c = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(c)) {
		fprintf(stderr, "x11window: cannot connect\n");
		return 1;
	}
	xcb_screen_t *s = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
	xcb_window_t main_window = make_window(c, s, class, XCB_NONE);
	xcb_flush(c);
	if (dialog) {
		usleep(300000);
		make_window(c, s, class, main_window);
		xcb_flush(c);
	}
	if (activate_after >= 0) {
		usleep(activate_after * 1e6);
		xcb_client_message_event_t ev = {
			.response_type = XCB_CLIENT_MESSAGE,
			.format = 32,
			.window = main_window,
			.type = atom(c, "_NET_ACTIVE_WINDOW"),
			.data.data32 = { 1, XCB_CURRENT_TIME, 0 }, /* 1: from an application */
		};
		xcb_send_event(c, false, s->root, XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY |
			XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT, (const char *)&ev);
		xcb_flush(c);
		printf("activate sent\n");
		fflush(stdout);
	}
	xcb_generic_event_t *e;
	while ((e = xcb_wait_for_event(c))) {
		if ((e->response_type & 0x7f) == XCB_CONFIGURE_NOTIFY) {
			xcb_configure_notify_event_t *ce = (void *)e;
			static int last_w, last_h;
			if (ce->window == main_window && (ce->width != last_w || ce->height != last_h)) {
				last_w = ce->width;
				last_h = ce->height;
				printf("configure %d %d\n", ce->width, ce->height);
				fflush(stdout);
			}
		}
		free(e);
	}
	xcb_disconnect(c);
	return 0;
}
