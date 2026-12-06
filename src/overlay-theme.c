/*
 * The overlay's look: fonts, colours and the icon theme, from the config's
 * `overlay KEY VALUE` lines (akasha checks them; IPC overlay-theme), read at
 * start and on every reload. Anything not set is the default below.
 */
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "overlay.h"

#define FONT_SIZE 16 /* the list's; the prompt is 1.75 times it, small text 0.7 */

char font_prompt[128], font_list[128], font_small[128];
double theme_scale = 1;
double color_bg[4], color_bg_wallpaper[4], color_fg[4], color_dim[4], color_sel[4],
	color_panel[4], color_error[4];

static const struct {
	const char *key;
	double *color;
	double fallback[4];
} colors[] = {
	{ "background", color_bg, { 0.05, 0.05, 0.07, 0.94 } },
	/* over the wallpaper, which is there to be seen */
	{ "background-wallpaper", color_bg_wallpaper, { 0.05, 0.05, 0.07, 0.65 } },
	{ "text", color_fg, { 0.90, 0.90, 0.92, 1.0 } },
	{ "dim", color_dim, { 0.55, 0.55, 0.60, 1.0 } },
	{ "selection", color_sel, { 0.22, 0.42, 0.80, 0.90 } },
	{ "panel", color_panel, { 1.0, 1.0, 1.0, 0.04 } },
	{ "error", color_error, { 0.95, 0.40, 0.38, 1.0 } },
};

static void fonts_set(const char *family, int size) {
	snprintf(font_list, sizeof(font_list), "%s %d", family, size);
	snprintf(font_prompt, sizeof(font_prompt), "%s %d", family, (int)lround(size * 1.75));
	snprintf(font_small, sizeof(font_small), "%s %d", family, (int)lround(size * 0.69));
	theme_scale = (double)size / FONT_SIZE;
}

/* #rrggbb[aa]; akasha has checked it */
static void color_parse(const char *s, double out[4]) {
	unsigned long v = strtoul(s + 1, NULL, 16);
	if (strlen(s + 1) == 6) {
		v = v << 8 | 0xff;
	}
	for (int i = 0; i < 4; i++) {
		out[i] = ((v >> (24 - 8 * i)) & 0xff) / 255.0;
	}
}

static char icon_theme[256];

static void theme_apply(const char *key, const char *value) {
	for (size_t i = 0; i < LENGTH(colors); i++) {
		if (strcmp(key, colors[i].key) == 0) {
			color_parse(value, colors[i].color);
			return;
		}
	}
	if (strcmp(key, "font") == 0) {
		/* FAMILY [SIZE] */
		char family[96];
		int size = FONT_SIZE;
		const char *last = strrchr(value, ' ');
		if (last && last[1] && strspn(last + 1, "0123456789") == strlen(last + 1)) {
			size = atoi(last + 1);
			snprintf(family, sizeof(family), "%.*s", (int)(last - value), value);
		} else {
			snprintf(family, sizeof(family), "%s", value);
		}
		fonts_set(family, size);
	} else if (strcmp(key, "icon-theme") == 0) {
		snprintf(icon_theme, sizeof(icon_theme), "%s", value);
	}
}

void theme_load(struct overlay *o) {
	for (size_t i = 0; i < LENGTH(colors); i++) {
		memcpy(colors[i].color, colors[i].fallback, sizeof(colors[i].fallback));
	}
	fonts_set("Sans", FONT_SIZE);
	icon_theme[0] = '\0';
	char **lines = NULL;
	size_t n = 0;
	ipc_request(o, "overlay-theme", &lines, &n);
	bool bg = false, bg_wallpaper = false;
	for (size_t i = 0; i < n; i++) {
		char *tab = strchr(lines[i], '\t');
		if (tab) {
			*tab = '\0';
			theme_apply(lines[i], tab + 1);
			bg |= strcmp(lines[i], "background") == 0;
			bg_wallpaper |= strcmp(lines[i], "background-wallpaper") == 0;
		}
		free(lines[i]);
	}
	free(lines);
	/* only background set: over the wallpaper it's that colour too, as see-through
	 * as the default is compared with its own */
	if (bg && !bg_wallpaper) {
		memcpy(color_bg_wallpaper, color_bg, sizeof(color_bg));
		color_bg_wallpaper[3] = color_bg[3] * colors[1].fallback[3] / colors[0].fallback[3];
	}
	icons_set_theme(icon_theme[0] ? icon_theme : NULL); /* looks them up again if it changed */
	if (getenv("AKASHA_OVERLAY_TRACE")) {
		fprintf(stderr, "akasha-overlay: theme: font %s, background %.2f %.2f %.2f %.2f, "
			"over the wallpaper %.2f, selection %.2f %.2f %.2f %.2f\n", font_list,
			color_bg[0], color_bg[1], color_bg[2], color_bg[3], color_bg_wallpaper[3],
			color_sel[0], color_sel[1], color_sel[2], color_sel[3]);
	}
}
