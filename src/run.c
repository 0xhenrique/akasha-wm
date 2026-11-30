/*
 * Starting things: the terminal (MOD+Return, and the launcher's Terminal=true
 * apps) and run-or-raise (the launcher's Enter on an app, and bindings).
 */
#define _GNU_SOURCE
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "akasha.h"

/* How a terminal is told to run a command: "foot htop", "alacritty -e htop" */
static const struct {
	const char *name;
	const char *flag; /* "" : the command follows directly */
} terminal_flags[] = {
	{ "xdg-terminal-exec", "" },
	{ "foot", "" },
	{ "footclient", "" },
	{ "kitty", "" },
	{ "wezterm", "start --" },
	{ "gnome-terminal", "--" },
	{ "kgx", "--" },
	{ "ptyxis", "--" },
	{ "xfce4-terminal", "-x" },
	{ "mate-terminal", "-x" },
	{ "tilix", "-x" },
};

static bool on_path(const char *prog) {
	if (strchr(prog, '/')) {
		return access(prog, X_OK) == 0;
	}
	const char *path = getenv("PATH");
	while (path && *path) {
		size_t len = strcspn(path, ":");
		char full[4096];
		if (len > 0 && snprintf(full, sizeof(full), "%.*s/%s", (int)len, path, prog) <
				(int)sizeof(full) && access(full, X_OK) == 0) {
			return true;
		}
		path += len + (path[len] == ':');
	}
	return false;
}

/* The program of a command line ("kitty --single-instance" -> kitty), on PATH */
static bool command_found(const char *cmd, char *prog, size_t size) {
	cmd += strspn(cmd, " \t");
	snprintf(prog, size, "%.*s", (int)strcspn(cmd, " \t"), cmd);
	return prog[0] && on_path(prog);
}

/*
 * The terminal: the config's `terminal` line, else $TERMINAL, else
 * xdg-terminal-exec, else the first of config.h's list that's installed.
 * Looked up each time, so installing one needs no reload. NULL: none.
 */
const char *terminal_command(struct akasha_server *server) {
	char prog[256];
	if (server->config.terminal) {
		return server->config.terminal;
	}
	const char *env = getenv("TERMINAL");
	if (env && command_found(env, prog, sizeof(prog))) {
		return env;
	}
	if (on_path("xdg-terminal-exec")) {
		return "xdg-terminal-exec";
	}
	for (size_t i = 0; terminals[i]; i++) {
		if (command_found(terminals[i], prog, sizeof(prog))) {
			return terminals[i];
		}
	}
	return NULL;
}

/* What goes between the terminal and a command it runs; "-e" for unknown ones */
static const char *terminal_flag(const char *term) {
	char prog[256];
	term += strspn(term, " \t");
	snprintf(prog, sizeof(prog), "%.*s", (int)strcspn(term, " \t"), term);
	const char *base = strrchr(prog, '/') ? strrchr(prog, '/') + 1 : prog;
	for (size_t i = 0; i < LENGTH(terminal_flags); i++) {
		if (strcmp(base, terminal_flags[i].name) == 0) {
			return terminal_flags[i].flag;
		}
	}
	return "-e";
}

/* terminal [CMD]: a terminal, running CMD if given */
void terminal(struct akasha_server *server, const Arg *arg) {
	const char *term = terminal_command(server);
	if (!term) {
		action_fail(server, "terminal: none found (set $TERMINAL or a `terminal` line)");
		return;
	}
	const char *cmd = arg && arg->s ? arg->s + strspn(arg->s, " \t") : "";
	if (!*cmd) {
		Arg a = { .s = term };
		spawn(server, &a);
		return;
	}
	const char *flag = terminal_flag(term);
	size_t len = strlen(term) + strlen(flag) + strlen(cmd) + 3;
	char *line = malloc(len);
	snprintf(line, len, "%s%s%s %s", term, *flag ? " " : "", flag, cmd);
	Arg a = { .s = line };
	spawn(server, &a);
	free(line);
}

/* APP_ID: one or more globs, comma separated, case ignored */
static bool app_id_matches(const char *ids, const char *app_id) {
	if (!app_id || !*app_id) {
		return false;
	}
	char buf[512];
	snprintf(buf, sizeof(buf), "%s", ids);
	char *save = NULL;
	for (char *id = strtok_r(buf, ",", &save); id; id = strtok_r(NULL, ",", &save)) {
		if (*id && fnmatch(id, app_id, FNM_CASEFOLD) == 0) {
			return true;
		}
	}
	return false;
}

/*
 * run-or-raise APP_ID [CMD]: the most recent buffer whose app id matches, else
 * run CMD. Again on a matching buffer goes round them all (the least recent
 * next), like StumpWM's run-or-raise.
 */
void run_or_raise(struct akasha_server *server, const Arg *arg) {
	const char *s = arg && arg->s ? arg->s + strspn(arg->s, " \t") : "";
	size_t id_len = strcspn(s, " \t");
	if (id_len == 0 || id_len >= 512) {
		action_fail(server, "run-or-raise: which app id? (run-or-raise APP_ID CMD)");
		return;
	}
	char ids[512];
	snprintf(ids, sizeof(ids), "%.*s", (int)id_len, s);
	const char *cmd = s + id_len + strspn(s + id_len, " \t");

	struct akasha_view *current = buffer_current(server);
	bool on_match = current && app_id_matches(ids, view_app_id(current));
	struct akasha_view *view, *found = NULL;
	wl_list_for_each(view, &server->buffers, link) {
		if (view == current || !app_id_matches(ids, view_app_id(view))) {
			continue;
		}
		found = view;
		if (!on_match) {
			break; /* the most recent */
		}
	}
	if (found) {
		buffer_show(found);
		return;
	}
	if (on_match) {
		return; /* the only one, already here */
	}
	if (!*cmd) {
		action_fail(server, "run-or-raise: no buffer of %s, and no command to start", ids);
		return;
	}
	Arg a = { .s = cmd };
	spawn(server, &a);
}
