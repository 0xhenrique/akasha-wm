/*
 * akasha-test-x11window: an X11 window for Xwayland tests.
 *   -c CLASS   WM_CLASS class (instance is the lowercase "test")
 *   -d         also map a transient dialog
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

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
	xcb_map_window(c, w);
	return w;
}

int main(int argc, char *argv[]) {
	const char *class = "TestX11";
	bool dialog = false;
	int opt;
	while ((opt = getopt(argc, argv, "c:d")) != -1) {
		if (opt == 'c') {
			class = optarg;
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
	xcb_generic_event_t *e;
	while ((e = xcb_wait_for_event(c))) {
		free(e);
	}
	return 0;
}
