/* Launcher: installed applications (.desktop files) in the overlay list */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "overlay.h"

#define APPS_DEPTH 3

static void app_free(struct app *app) {
	free(app->id);
	free(app->name);
	free(app->comment);
	free(app->exec);
	free(app->wmclass);
}

static void apps_clear(struct overlay *o) {
	for (size_t i = 0; i < o->n_apps; i++) {
		app_free(&o->apps[i]);
	}
	free(o->apps);
	o->apps = NULL;
	o->n_apps = 0;
}

/* Escapes of string values: \s \n \t \r \\ */
static char *unescape(const char *v) {
	char *out = malloc(strlen(v) + 1), *p = out;
	for (; *v; v++) {
		if (*v != '\\' || !v[1]) {
			*p++ = *v;
			continue;
		}
		v++;
		*p++ = *v == 's' ? ' ' : *v == 'n' ? '\n' : *v == 't' ? '\t' :
			*v == 'r' ? '\r' : *v;
	}
	*p = '\0';
	return out;
}

/* Exec without field codes (%f %U ...): those need files or URLs we don't have */
static char *exec_command(const char *exec) {
	char *out = malloc(strlen(exec) + 1), *p = out;
	for (; *exec; exec++) {
		if (*exec != '%') {
			*p++ = *exec;
		} else if (exec[1] == '%') {
			*p++ = '%';
			exec++;
		} else if (exec[1]) {
			exec++;
		}
	}
	*p = '\0';
	return out;
}

static bool in_path(const char *prog) {
	if (strchr(prog, '/')) {
		return access(prog, X_OK) == 0;
	}
	const char *path = getenv("PATH");
	if (!path) {
		return false;
	}
	char *dirs = strdup(path), *save = NULL;
	bool found = false;
	for (char *d = strtok_r(dirs, ":", &save); d && !found; d = strtok_r(NULL, ":", &save)) {
		char full[4096];
		snprintf(full, sizeof(full), "%s/%s", *d ? d : ".", prog);
		found = access(full, X_OK) == 0;
	}
	free(dirs);
	return found;
}

static bool seen(struct overlay *o, const char *id) {
	for (size_t i = 0; i < o->n_apps; i++) {
		if (strcmp(o->apps[i].id, id) == 0) {
			return true;
		}
	}
	return false;
}

/* One .desktop file. Hidden entries are kept (without a name) so they hide
 * the same id in later directories, as the spec says. */
static void app_load(struct overlay *o, const char *path, const char *id) {
	if (seen(o, id)) {
		return;
	}
	FILE *f = fopen(path, "r");
	if (!f) {
		return;
	}
	struct app app = { .id = strdup(id) };
	bool in_entry = false, application = false, hide = false, terminal = false;
	char line[4096];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == '[') {
			in_entry = strcmp(line, "[Desktop Entry]") == 0;
			continue;
		}
		char *eq = strchr(line, '=');
		if (!in_entry || line[0] == '#' || !eq) {
			continue;
		}
		char *key = line, *value = eq + 1, *end = eq;
		while (end > key && isspace((unsigned char)end[-1])) {
			end--;
		}
		*end = '\0';
		value += strspn(value, " \t");
		char **field = NULL;
		if (strcmp(key, "Type") == 0) {
			application = strcmp(value, "Application") == 0;
		} else if (strcmp(key, "NoDisplay") == 0 || strcmp(key, "Hidden") == 0) {
			hide |= strcmp(value, "true") == 0;
		} else if (strcmp(key, "Terminal") == 0) {
			terminal = strcmp(value, "true") == 0;
		} else if (strcmp(key, "OnlyShowIn") == 0) {
			hide |= *value != '\0'; /* meant for some other desktop */
		} else if (strcmp(key, "TryExec") == 0) {
			char *prog = unescape(value);
			hide |= !in_path(prog);
			free(prog);
		} else if (strcmp(key, "Name") == 0) {
			field = &app.name;
		} else if (strcmp(key, "Comment") == 0) {
			field = &app.comment;
		} else if (strcmp(key, "Exec") == 0) {
			field = &app.exec;
		} else if (strcmp(key, "StartupWMClass") == 0) {
			field = &app.wmclass;
		}
		if (field && !*field) {
			*field = unescape(value);
		}
	}
	fclose(f);
	if (app.exec) {
		char *cmd = exec_command(app.exec);
		free(app.exec);
		app.exec = cmd;
	}
	/* run in the terminal MOD+Return opens (akasha's `terminal` action) */
	app.terminal = terminal;
	if (hide || !application || !app.name || !app.exec || !*app.exec) {
		free(app.name);
		app.name = NULL; /* only blocks the id */
	}
	o->apps = realloc(o->apps, (o->n_apps + 1) * sizeof(*o->apps));
	o->apps[o->n_apps++] = app;
}

/* Desktop file ids are paths below applications/ with / turned into - */
static void apps_scan(struct overlay *o, const char *dir, const char *prefix, int depth) {
	DIR *d = opendir(dir);
	if (!d) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') {
			continue;
		}
		char path[4096], id[1024];
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		snprintf(id, sizeof(id), "%s%s", prefix, e->d_name);
		struct stat st;
		if (stat(path, &st) < 0) {
			continue;
		}
		size_t len = strlen(id);
		if (S_ISDIR(st.st_mode) && depth > 0) {
			char sub[1024];
			snprintf(sub, sizeof(sub), "%s-", id);
			apps_scan(o, path, sub, depth - 1);
		} else if (S_ISREG(st.st_mode) && len > 8 && strcmp(id + len - 8, ".desktop") == 0) {
			id[len - 8] = '\0';
			app_load(o, path, id);
		}
	}
	closedir(d);
}

/* The applications directories, most important first */
static size_t app_dirs(char dirs[][4096], size_t max) {
	size_t n = 0;
	const char *home = getenv("XDG_DATA_HOME");
	if (home && *home) {
		snprintf(dirs[n++], 4096, "%s/applications", home);
	} else if (getenv("HOME")) {
		snprintf(dirs[n++], 4096, "%s/.local/share/applications", getenv("HOME"));
	}
	const char *env = getenv("XDG_DATA_DIRS");
	char *list = strdup(env && *env ? env : "/usr/local/share:/usr/share"), *save = NULL;
	for (char *d = strtok_r(list, ":", &save); d && n < max; d = strtok_r(NULL, ":", &save)) {
		snprintf(dirs[n++], 4096, "%s/applications", d);
	}
	free(list);
	return n;
}

/* Rescans when a directory changed since last time (installing an app
 * touches it); cheap enough to call on every overlay open. */
void apps_load(struct overlay *o) {
	char dirs[32][4096];
	size_t n = app_dirs(dirs, 32);
	char stamp[sizeof(o->apps_stamp)] = "";
	size_t len = 0;
	for (size_t i = 0; i < n; i++) {
		struct stat st;
		if (stat(dirs[i], &st) == 0 && len < sizeof(stamp)) {
			len += snprintf(stamp + len, sizeof(stamp) - len, "%zu:%lld.%ld;", i,
				(long long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
		}
	}
	if (o->apps && strcmp(stamp, o->apps_stamp) == 0) {
		return;
	}
	snprintf(o->apps_stamp, sizeof(o->apps_stamp), "%s", stamp);
	apps_clear(o);
	for (size_t i = 0; i < n; i++) {
		apps_scan(o, dirs[i], "", APPS_DEPTH);
	}
	if (!o->apps) {
		o->apps = calloc(1, sizeof(*o->apps)); /* loaded, none found */
	}
}

/* Is p a case-insensitive prefix of a word of s? Words: runs of letters and digits. */
static bool word_prefix(const char *s, const char *p, size_t plen) {
	for (const char *w = s; *w; w++) {
		bool start = w == s || !isalnum((unsigned char)w[-1]);
		if (start && strncasecmp(w, p, plen) == 0) {
			return true;
		}
	}
	return false;
}

/* Every word of the query starts a word of the name or the id. Prefixes
 * rather than the buffers' fuzzy match, so a command typed to run ("vi")
 * isn't taken for an app that merely contains its letters ("Evince"). */
static int app_score(const struct app *app, const char *q) {
	bool any = false;
	for (const char *w = q; *w;) {
		w += strspn(w, " ");
		size_t len = strcspn(w, " ");
		if (len == 0) {
			break;
		}
		if (!word_prefix(app->name, w, len) && !word_prefix(app->id, w, len)) {
			return -1;
		}
		any = true;
		w += len;
	}
	if (!any) {
		return -1;
	}
	return strncasecmp(app->name, q + strspn(q, " "), strcspn(q + strspn(q, " "), " ")) == 0 ? 0 : 1;
}

void apps_match(struct overlay *o) {
	free(o->app_matches);
	o->app_matches = NULL;
	o->n_app_matches = 0;
	if (!o->query[0] || o->commands || o->other || o->renaming) {
		return;
	}
	o->app_matches = calloc(o->n_apps + 1, sizeof(size_t));
	int *scores = calloc(o->n_apps + 1, sizeof(int));
	for (size_t i = 0; i < o->n_apps; i++) {
		int s = o->apps[i].name ? app_score(&o->apps[i], o->query) : -1;
		if (s < 0) {
			continue;
		}
		/* name start first, then alphabetical */
		size_t j = o->n_app_matches++;
		while (j > 0 && (scores[j - 1] > s || (scores[j - 1] == s &&
				strcasecmp(o->apps[o->app_matches[j - 1]].name, o->apps[i].name) > 0))) {
			o->app_matches[j] = o->app_matches[j - 1];
			scores[j] = scores[j - 1];
			j--;
		}
		o->app_matches[j] = i;
		scores[j] = s;
	}
	free(scores);
}

/* A buffer of this app: its app id is the desktop file id or StartupWMClass */
static const char *app_buffer(struct overlay *o, const struct app *app) {
	for (size_t i = 0; i < o->n_names; i++) {
		const char *id = o->app_ids[i];
		if (*id && (strcasecmp(id, app->id) == 0 ||
				(app->wmclass && strcasecmp(id, app->wmclass) == 0))) {
			return o->names[i];
		}
	}
	return NULL;
}

/* Enter: akasha's run-or-raise, by the desktop file id or StartupWMClass:
 * the app's most recent buffer if it has one (the next one if it's already
 * there), else start it. new_window (Shift+Enter): start it anyway.
 * Terminal=true apps always start, in akasha's terminal. */
void app_open(struct overlay *o, size_t app_index, bool new_window, char *cmd, size_t size) {
	const struct app *app = &o->apps[app_index];
	if (app->terminal) {
		snprintf(cmd, size, "terminal %s", app->exec);
	} else if (new_window) {
		snprintf(cmd, size, "spawn %s", app->exec);
	} else {
		snprintf(cmd, size, "run-or-raise %s%s%s %s", app->id, app->wmclass ? "," : "",
			app->wmclass ? app->wmclass : "", app->exec);
	}
}

bool app_running(struct overlay *o, size_t app_index) {
	return app_buffer(o, &o->apps[app_index]) != NULL;
}

void apps_finish(struct overlay *o) {
	apps_clear(o);
	free(o->app_matches);
}
