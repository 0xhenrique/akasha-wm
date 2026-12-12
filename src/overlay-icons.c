/*
 * App icons for the overlay's rows, found as the freedesktop icon theme spec
 * says: the user's theme (gtk-3.0 settings.ini, else Adwaita), what it
 * inherits, hicolor, then the pixmaps directory. PNG always; SVG and the
 * other formats when built with librsvg (and so gdk-pixbuf).
 *
 * Paths found are kept (they don't change while the overlay runs, and a
 * rescan of the apps clears them); the pictures only while the overlay is
 * open, like its buffers.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "overlay.h"
#ifdef HAVE_RSVG
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>
#endif

#define THEME_DEPTH 8
#define BASES_MAX 16

enum { DIR_FIXED, DIR_SCALABLE, DIR_THRESHOLD };

struct icon_dir {
	char *path; /* relative to the theme's directory */
	int size, scale, min, max, threshold, type;
};

struct icon_theme {
	char *name;
	struct icon_dir *dirs;
	size_t n_dirs;
	char **inherits;
	size_t n_inherits;
};

/* name -> path ("" when there's none), and the picture while open */
struct icon_entry {
	char *name;
	int size;
	char *path;
	cairo_surface_t *surface;
	bool tried;
};

static struct icon_theme **themes; /* pointers: they stay put while more are read */
static size_t n_themes;
static struct icon_entry *entries;
static size_t n_entries;
static char bases[BASES_MAX][4096];
static size_t n_bases;
static char user_theme[256];
static char forced_theme[256]; /* the config's overlay icon-theme */

static const char *const exts[] = {
	"png",
#ifdef HAVE_RSVG
	"svg", "xpm",
#endif
};

static bool is_file(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static void bases_init(void) {
	if (n_bases) {
		return;
	}
	const char *home = getenv("HOME");
	if (home) {
		snprintf(bases[n_bases++], 4096, "%s/.icons", home);
	}
	const char *data = getenv("XDG_DATA_HOME");
	if (data && *data) {
		snprintf(bases[n_bases++], 4096, "%s/icons", data);
	} else if (home) {
		snprintf(bases[n_bases++], 4096, "%s/.local/share/icons", home);
	}
	const char *env = getenv("XDG_DATA_DIRS");
	char *list = strdup(env && *env ? env : "/usr/local/share:/usr/share"), *save = NULL;
	for (char *d = strtok_r(list, ":", &save); d && n_bases < BASES_MAX - 1;
			d = strtok_r(NULL, ":", &save)) {
		snprintf(bases[n_bases++], 4096, "%s/icons", d);
	}
	free(list);
}

/* gtk-icon-theme-name from gtk-3.0's settings.ini, the theme GTK apps use */
static void user_theme_init(void) {
	char path[4096];
	const char *config = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	user_theme[0] = '\0';
	if (config && *config) {
		snprintf(path, sizeof(path), "%s/gtk-3.0/settings.ini", config);
	} else if (home) {
		snprintf(path, sizeof(path), "%s/.config/gtk-3.0/settings.ini", home);
	} else {
		return;
	}
	FILE *f = fopen(path, "r");
	char line[512];
	while (f && fgets(line, sizeof(line), f)) {
		char *p = line + strspn(line, " \t");
		if (strncmp(p, "gtk-icon-theme-name", 19) != 0) {
			continue;
		}
		p += 19 + strspn(p + 19, " \t");
		if (*p != '=') {
			continue;
		}
		p += 1 + strspn(p + 1, " \t\"");
		p[strcspn(p, "\"\r\n")] = '\0';
		snprintf(user_theme, sizeof(user_theme), "%s", p);
	}
	if (f) {
		fclose(f);
	}
}

static char *trimmed(char *s) {
	s += strspn(s, " \t");
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) {
		s[--len] = '\0';
	}
	return s;
}

static void list_split(const char *value, char ***out, size_t *n) {
	char *copy = strdup(value), *save = NULL;
	for (char *w = strtok_r(copy, ",", &save); w; w = strtok_r(NULL, ",", &save)) {
		w = trimmed(w);
		if (*w) {
			*out = realloc(*out, (*n + 1) * sizeof(char *));
			(*out)[(*n)++] = strdup(w);
		}
	}
	free(copy);
}

/* index.theme of a theme in the first base directory that has one; NULL if none */
static struct icon_theme *theme_get(const char *name) {
	for (size_t i = 0; i < n_themes; i++) {
		if (strcmp(themes[i]->name, name) == 0) {
			return themes[i];
		}
	}
	FILE *f = NULL;
	for (size_t i = 0; i < n_bases && !f; i++) {
		char path[4200];
		snprintf(path, sizeof(path), "%s/%s/index.theme", bases[i], name);
		f = fopen(path, "r");
	}
	themes = realloc(themes, (n_themes + 1) * sizeof(*themes));
	struct icon_theme *t = calloc(1, sizeof(*t));
	themes[n_themes++] = t;
	*t = (struct icon_theme){ .name = strdup(name) };
	if (!f) {
		return t; /* none: stays empty, so it's not looked for again */
	}
	char **dirs = NULL;
	size_t n_dirs = 0;
	char line[8192], section[1024] = "";
	struct icon_dir *dir = NULL;
	while (fgets(line, sizeof(line), f)) {
		char *p = trimmed(line);
		if (*p == '[') {
			p[strcspn(p, "]")] = '\0';
			snprintf(section, sizeof(section), "%s", p + 1);
			dir = NULL;
			for (size_t i = 0; i < t->n_dirs && strcmp(section, "Icon Theme") != 0; i++) {
				if (strcmp(t->dirs[i].path, section) == 0) {
					dir = &t->dirs[i];
				}
			}
			continue;
		}
		char *eq = strchr(p, '=');
		if (!eq || *p == '#') {
			continue;
		}
		*eq = '\0';
		char *key = trimmed(p), *value = trimmed(eq + 1);
		if (strcmp(section, "Icon Theme") == 0) {
			if (strcmp(key, "Directories") == 0 || strcmp(key, "ScaledDirectories") == 0) {
				list_split(value, &dirs, &n_dirs);
				/* the directories' own sections come after: make room now */
				for (size_t i = t->n_dirs; i < n_dirs; i++) {
					t->dirs = realloc(t->dirs, (t->n_dirs + 1) * sizeof(*t->dirs));
					t->dirs[t->n_dirs++] = (struct icon_dir){ .path = dirs[i], .scale = 1,
						.threshold = 2, .type = DIR_THRESHOLD };
				}
			} else if (strcmp(key, "Inherits") == 0) {
				list_split(value, &t->inherits, &t->n_inherits);
			}
		} else if (dir) {
			if (strcmp(key, "Size") == 0) {
				dir->size = atoi(value);
			} else if (strcmp(key, "Scale") == 0) {
				dir->scale = atoi(value) > 0 ? atoi(value) : 1;
			} else if (strcmp(key, "MinSize") == 0) {
				dir->min = atoi(value);
			} else if (strcmp(key, "MaxSize") == 0) {
				dir->max = atoi(value);
			} else if (strcmp(key, "Threshold") == 0) {
				dir->threshold = atoi(value);
			} else if (strcmp(key, "Type") == 0) {
				dir->type = strcmp(value, "Fixed") == 0 ? DIR_FIXED :
					strcmp(value, "Scalable") == 0 ? DIR_SCALABLE : DIR_THRESHOLD;
			}
		}
	}
	fclose(f);
	free(dirs); /* the strings belong to t->dirs */
	for (size_t i = 0; i < t->n_dirs; i++) {
		struct icon_dir *d = &t->dirs[i];
		d->min = d->min ? d->min : d->size;
		d->max = d->max ? d->max : d->size;
	}
	return t;
}

/* The spec's DirectoryMatchesSize and DirectorySizeDistance */
static bool dir_matches(const struct icon_dir *d, int size, int scale) {
	if (d->scale != scale) {
		return false;
	}
	switch (d->type) {
	case DIR_FIXED:
		return d->size == size;
	case DIR_SCALABLE:
		return d->min <= size && size <= d->max;
	default:
		return d->size - d->threshold <= size && size <= d->size + d->threshold;
	}
}

static int dir_distance_spec(const struct icon_dir *d, int size, int scale);

/* The spec's distance, except that a smaller icon counts double: scaled up
 * it blurs, scaled down it stays sharp (48 px over 24 px for 32) */
static int dir_distance(const struct icon_dir *d, int size, int scale) {
	int want = size * scale;
	int biggest = (d->type == DIR_FIXED ? d->size : d->max) * d->scale;
	int distance = dir_distance_spec(d, size, scale);
	return biggest < want ? 2 * distance : distance;
}

static int dir_distance_spec(const struct icon_dir *d, int size, int scale) {
	int want = size * scale;
	switch (d->type) {
	case DIR_FIXED:
		return abs(d->size * d->scale - want);
	case DIR_SCALABLE:
		return want < d->min * d->scale ? d->min * d->scale - want :
			want > d->max * d->scale ? want - d->max * d->scale : 0;
	default:
		return want < (d->size - d->threshold) * d->scale ?
			d->min * d->scale - want :
			want > (d->size + d->threshold) * d->scale ? want - d->max * d->scale : 0;
	}
}

/* The spec's LookupIcon in one theme: an exact size first, else the closest */
static bool lookup(struct icon_theme *t, const char *icon, int size, int scale,
		char *out, size_t out_size) {
	int best = -1;
	for (int pass = 0; pass < 2; pass++) {
		for (size_t i = 0; i < t->n_dirs; i++) {
			const struct icon_dir *d = &t->dirs[i];
			int distance = pass == 1 ? dir_distance(d, size, scale) : 0;
			if (pass == 0 ? !dir_matches(d, size, scale) : (best >= 0 && distance >= best)) {
				continue;
			}
			for (size_t b = 0; b < n_bases; b++) {
				for (size_t e = 0; e < LENGTH(exts); e++) {
					char path[4096 + 1024];
					snprintf(path, sizeof(path), "%s/%s/%s/%s.%s", bases[b], t->name,
						d->path, icon, exts[e]);
					if (is_file(path)) {
						if (pass == 0) {
							snprintf(out, out_size, "%s", path);
							return true;
						}
						snprintf(out, out_size, "%s", path);
						best = distance;
						goto next_dir;
					}
				}
			}
next_dir:;
		}
		if (best >= 0) {
			return true;
		}
	}
	return false;
}

static bool find_helper(const char *theme, const char *icon, int size, int scale,
		char *out, size_t out_size, int depth) {
	struct icon_theme *t = theme_get(theme);
	if (lookup(t, icon, size, scale, out, out_size)) {
		return true;
	}
	for (size_t i = 0; depth < THEME_DEPTH && i < t->n_inherits; i++) {
		if (strcmp(t->inherits[i], "hicolor") != 0 &&
				find_helper(t->inherits[i], icon, size, scale, out, out_size, depth + 1)) {
			return true;
		}
	}
	return false;
}

/* The spec's FindIcon: the path of an icon name, or false */
static bool icon_find(const char *icon, int size, int scale, char *out, size_t out_size) {
	if (icon[0] == '/') {
		snprintf(out, out_size, "%s", icon);
		return is_file(out);
	}
	bases_init();
	const char *first[] = { forced_theme[0] ? forced_theme : user_theme[0] ? user_theme :
		"Adwaita", "hicolor" };
	for (size_t i = 0; i < LENGTH(first); i++) {
		if (find_helper(first[i], icon, size, scale, out, out_size, 0)) {
			return true;
		}
	}
	/* the old place, without themes */
	const char *pixmaps[] = { "/usr/share/pixmaps", "/usr/local/share/pixmaps" };
	for (size_t i = 0; i < LENGTH(pixmaps); i++) {
		for (size_t e = 0; e < LENGTH(exts); e++) {
			snprintf(out, out_size, "%s/%s.%s", pixmaps[i], icon, exts[e]);
			if (is_file(out)) {
				return true;
			}
		}
	}
	return false;
}

/* A bw x bh ARGB picture, the image fitted inside it, centred */
static cairo_surface_t *fit_box(cairo_surface_t *image, double w, double h, int bw, int bh,
		void (*paint)(cairo_t *cr, void *data), void *data) {
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
	cairo_t *cr = cairo_create(out);
	double s = w > 0 && h > 0 ? fmin(bw / w, bh / h) : 1;
	cairo_translate(cr, (bw - w * s) / 2, (bh - h * s) / 2);
	cairo_scale(cr, s, s);
	if (image) {
		cairo_set_source_surface(cr, image, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
	} else {
		paint(cr, data);
	}
	cairo_destroy(cr);
	return out;
}

/* A square ARGB picture of px pixels, the image fitted inside */
static cairo_surface_t *fit(cairo_surface_t *image, double w, double h, int px,
		void (*paint)(cairo_t *cr, void *data), void *data) {
	return fit_box(image, w, h, px, px, paint, data);
}

#ifdef HAVE_RSVG
static void paint_svg(cairo_t *cr, void *data) {
	RsvgHandle *svg = data;
	double w, h;
	if (!rsvg_handle_get_intrinsic_size_in_pixels(svg, &w, &h)) {
		w = h = 128;
	}
	RsvgRectangle viewport = { 0, 0, w, h };
	rsvg_handle_render_document(svg, cr, &viewport, NULL);
}

/* Any format gdk-pixbuf reads, into a cairo surface */
static cairo_surface_t *pixbuf_surface(GdkPixbuf *pb) {
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cairo_surface_flush(s);
	unsigned char *dst = cairo_image_surface_get_data(s);
	int dst_stride = cairo_image_surface_get_stride(s);
	const unsigned char *src = gdk_pixbuf_read_pixels(pb);
	int src_stride = gdk_pixbuf_get_rowstride(pb), n = gdk_pixbuf_get_n_channels(pb);
	bool alpha = gdk_pixbuf_get_has_alpha(pb);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const unsigned char *p = src + y * src_stride + x * n;
			unsigned a = alpha ? p[3] : 255;
			uint32_t pixel = a << 24 | (p[0] * a / 255) << 16 | (p[1] * a / 255) << 8 |
				(p[2] * a / 255);
			memcpy(dst + y * dst_stride + x * 4, &pixel, 4);
		}
	}
	cairo_surface_mark_dirty(s);
	return s;
}
#endif

struct png_reader {
	const unsigned char *data;
	size_t len, off;
};

static cairo_status_t png_read(void *closure, unsigned char *out, unsigned int len) {
	struct png_reader *r = closure;
	if (r->len - r->off < len) {
		return CAIRO_STATUS_READ_ERROR;
	}
	memcpy(out, r->data + r->off, len);
	r->off += len;
	return CAIRO_STATUS_SUCCESS;
}

/*
 * A shelf picture made small: bw x bh pixels, the image fitted inside. PNG
 * through cairo; jpeg, webp, gif, bmp through gdk-pixbuf (with librsvg),
 * told the type rather than guessing it. NULL if it can't be read.
 */
cairo_surface_t *image_thumbnail(const char *mime, const void *data, size_t len, int bw, int bh) {
	cairo_surface_t *image = NULL;
	if (strcmp(mime, "image/png") == 0) {
		struct png_reader r = { data, len, 0 };
		image = cairo_image_surface_create_from_png_stream(png_read, &r);
		if (cairo_surface_status(image) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(image);
			image = NULL;
		}
	}
#ifdef HAVE_RSVG
	else {
		GdkPixbufLoader *loader = gdk_pixbuf_loader_new_with_mime_type(mime, NULL);
		if (loader && gdk_pixbuf_loader_write(loader, data, len, NULL) &&
				gdk_pixbuf_loader_close(loader, NULL)) {
			GdkPixbuf *pb = gdk_pixbuf_loader_get_pixbuf(loader);
			image = pb ? pixbuf_surface(pb) : NULL;
		} else if (loader) {
			gdk_pixbuf_loader_close(loader, NULL);
		}
		if (loader) {
			g_object_unref(loader);
		}
	}
#endif
	if (!image) {
		return NULL;
	}
	cairo_surface_t *out = fit_box(image, cairo_image_surface_get_width(image),
		cairo_image_surface_get_height(image), bw, bh, NULL, NULL);
	cairo_surface_destroy(image);
	return out;
}

/* PNG through cairo (no MIME sniffing, no loaders), SVG through librsvg,
 * anything else (XPM...) through gdk-pixbuf */
static cairo_surface_t *icon_read(const char *path, int px) {
	size_t len = strlen(path);
	cairo_surface_t *out = NULL;
	if (len > 4 && strcasecmp(path + len - 4, ".png") == 0) {
		cairo_surface_t *image = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(image) == CAIRO_STATUS_SUCCESS) {
			out = fit(image, cairo_image_surface_get_width(image),
				cairo_image_surface_get_height(image), px, NULL, NULL);
		}
		cairo_surface_destroy(image);
		return out;
	}
#ifdef HAVE_RSVG
	if (len > 4 && strcasecmp(path + len - 4, ".svg") == 0) {
		RsvgHandle *svg = rsvg_handle_new_from_file(path, NULL);
		if (svg) {
			double w, h;
			if (!rsvg_handle_get_intrinsic_size_in_pixels(svg, &w, &h)) {
				w = h = 128;
			}
			out = fit(NULL, w, h, px, paint_svg, svg);
			g_object_unref(svg);
		}
		return out;
	}
	GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, NULL);
	if (pb) {
		cairo_surface_t *image = pixbuf_surface(pb);
		out = fit(image, gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb), px, NULL, NULL);
		cairo_surface_destroy(image);
		g_object_unref(pb);
	}
#endif
	return out;
}

/*
 * The picture of an icon name (or absolute path) size logical pixels wide at
 * this scale; NULL if there's none. Owned here: valid until icons_release.
 */
cairo_surface_t *icon_get(struct overlay *o, const char *icon, int size, int scale) {
	if (!icon || !*icon) {
		return NULL;
	}
	int px = size * scale;
	struct icon_entry *e = NULL;
	for (size_t i = 0; i < n_entries && !e; i++) {
		if (entries[i].size == px && strcmp(entries[i].name, icon) == 0) {
			e = &entries[i];
		}
	}
	if (!e) {
		if (n_entries == 0) {
			user_theme_init();
		}
		char path[4096 + 1024];
		bool found = icon_find(icon, size, scale, path, sizeof(path));
		entries = realloc(entries, (n_entries + 1) * sizeof(*entries));
		e = &entries[n_entries++];
		*e = (struct icon_entry){ .name = strdup(icon), .size = px,
			.path = strdup(found ? path : "") };
		if (getenv("AKASHA_OVERLAY_TRACE")) {
			fprintf(stderr, "akasha-overlay: icon %s: %s\n", icon, found ? path : "none");
		}
	}
	if (!e->tried && e->path[0]) {
		e->tried = true;
		e->surface = icon_read(e->path, px);
		if (!e->surface && getenv("AKASHA_OVERLAY_TRACE")) {
			fprintf(stderr, "akasha-overlay: icon %s: cannot read %s\n", icon, e->path);
		}
	}
	return e->surface;
}

/* The overlay hid: the pictures go, the paths stay */
void icons_release(void) {
	for (size_t i = 0; i < n_entries; i++) {
		if (entries[i].surface) {
			cairo_surface_destroy(entries[i].surface);
		}
		entries[i].surface = NULL;
		entries[i].tried = false;
	}
}

/* Apps or themes changed: look everything up again */
void icons_finish(void) {
	icons_release();
	for (size_t i = 0; i < n_entries; i++) {
		free(entries[i].name);
		free(entries[i].path);
	}
	free(entries);
	entries = NULL;
	n_entries = 0;
	for (size_t i = 0; i < n_themes; i++) {
		struct icon_theme *t = themes[i];
		for (size_t j = 0; j < t->n_dirs; j++) {
			free(t->dirs[j].path);
		}
		free(t->dirs);
		for (size_t j = 0; j < t->n_inherits; j++) {
			free(t->inherits[j]);
		}
		free(t->inherits);
		free(t->name);
		free(t);
	}
	free(themes);
	themes = NULL;
	n_themes = 0;
	n_bases = 0;
}

/* `overlay icon-theme NAME` (NULL: gtk-3.0's, else Adwaita); a change looks
 * every icon up again */
void icons_set_theme(const char *name) {
	if (strcmp(name ? name : "", forced_theme) != 0) {
		snprintf(forced_theme, sizeof(forced_theme), "%s", name ? name : "");
		icons_finish();
	}
}
