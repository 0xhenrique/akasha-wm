#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include "akasha.h"

static void binding_free(struct binding *b) {
	free(b->owned);
	b->owned = NULL;
}

static void status_slots_clear(struct akasha_config *c) {
	for (size_t i = 0; i < c->n_status; i++) {
		free(c->status[i].name);
		free(c->status[i].arg);
	}
	free(c->status);
	c->status = NULL;
	c->n_status = 0;
}

static void config_clear(struct akasha_config *c) {
	for (size_t i = 0; i < c->n_bindings; i++) {
		binding_free(&c->bindings[i]);
	}
	free(c->bindings);
	for (size_t i = 0; i < c->n_outputs; i++) {
		free(c->outputs[i].name);
	}
	free(c->outputs);
	for (size_t i = 0; i < c->n_inputs; i++) {
		free(c->inputs[i].selector);
	}
	free(c->inputs);
	for (size_t i = 0; i < c->n_autostart; i++) {
		free(c->autostart[i]);
	}
	free(c->autostart);
	for (size_t i = 0; i < c->n_rules; i++) {
		free(c->rules[i].app_id);
		free(c->rules[i].title);
	}
	free(c->rules);
	status_slots_clear(c);
	free(c->xkb_layout);
	free(c->xkb_variant);
	free(c->xkb_options);
	free(c->xkb_model);
	free(c->cursor_theme);
	free(c->terminal);
	for (size_t i = 0; i < c->n_overlay_theme; i++) {
		free(c->overlay_theme[i]);
	}
	free(c->overlay_theme);
	free(c->wallpaper);
	memset(c, 0, sizeof(*c));
}

static void config_defaults(struct akasha_config *c) {
	c->modkey = default_modkey;
	memcpy(c->bgcolor, bgcolor, sizeof(c->bgcolor));
	memcpy(c->border_color, border_color, sizeof(c->border_color));
	c->border_width = border_width;
	c->repeat_rate = repeat_rate;
	c->repeat_delay = repeat_delay;
	c->fade = default_fade;
	c->fade_ms = default_fade_ms;
	c->shelf_budget_mb = default_shelf_budget_mb;
	c->wallpaper_mode = "fill";
	c->wallpaper_behind_overlay = default_wallpaper_behind_overlay;
	c->bindings = calloc(keys_len, sizeof(struct binding));
	for (size_t i = 0; i < keys_len; i++) {
		c->bindings[i] = (struct binding){ .keys = { { keys[i].mods, keys[i].keysym } },
			.n_keys = 1, .func = keys[i].func, .arg = keys[i].arg };
	}
	c->n_bindings = keys_len;
	for (size_t i = 0; autostart[i]; i++) {
		c->autostart = realloc(c->autostart, (c->n_autostart + 1) * sizeof(char *));
		c->autostart[c->n_autostart++] = strdup(autostart[i]);
	}
}

static bool parse_mod(const char *s, uint32_t *mod) {
	static const struct { const char *name; uint32_t mod; } mods[] = {
		{ "MOD", MOD }, { "Super", WLR_MODIFIER_LOGO }, { "Logo", WLR_MODIFIER_LOGO },
		{ "Mod4", WLR_MODIFIER_LOGO }, { "Alt", WLR_MODIFIER_ALT }, { "Mod1", WLR_MODIFIER_ALT },
		{ "Ctrl", WLR_MODIFIER_CTRL }, { "Control", WLR_MODIFIER_CTRL },
		{ "Shift", WLR_MODIFIER_SHIFT },
	};
	for (size_t i = 0; i < LENGTH(mods); i++) {
		if (strcasecmp(s, mods[i].name) == 0) {
			*mod = mods[i].mod;
			return true;
		}
	}
	return false;
}

/* "MOD+Shift+q" -> modifiers and keysym. Shifted letters become uppercase, as xkb reports them. */
static bool parse_combo(char *combo, uint32_t *mods, xkb_keysym_t *sym) {
	*mods = 0;
	char *save, *tok = strtok_r(combo, "+", &save), *last = NULL;
	while (tok) {
		if (last) {
			uint32_t m;
			if (!parse_mod(last, &m)) {
				return false;
			}
			*mods |= m;
		}
		last = tok;
		tok = strtok_r(NULL, "+", &save);
	}
	if (!last) {
		return false;
	}
	*sym = xkb_keysym_from_name(last, XKB_KEYSYM_NO_FLAGS);
	if (*sym == XKB_KEY_NoSymbol) {
		*sym = xkb_keysym_from_name(last, XKB_KEYSYM_CASE_INSENSITIVE);
	}
	if (*sym != XKB_KEY_NoSymbol && (*mods & WLR_MODIFIER_SHIFT)) {
		*sym = xkb_keysym_to_upper(*sym);
	}
	return *sym != XKB_KEY_NoSymbol;
}

static bool parse_color(const char *s, float out[4]) {
	if (*s == '#') {
		s++;
	}
	size_t len = strlen(s);
	if (len != 6 && len != 8) {
		return false;
	}
	unsigned long v = strtoul(s, NULL, 16);
	if (len == 6) {
		v = (v << 8) | 0xff;
	}
	for (int i = 0; i < 4; i++) {
		out[i] = ((v >> (24 - 8 * i)) & 0xff) / 255.0f;
	}
	return true;
}

/*
 * Keys are matched from the last binding back, so a later line wins even when
 * it spells the modifier differently (Super+x over the default MOD+x). With no
 * action (unbind), the key is left to the client.
 */
static struct binding *bind_set(struct akasha_config *c, const struct key_combo *keys, size_t n_keys,
		const struct action *action, const char *arg) {
	for (size_t i = 0; i < c->n_bindings; i++) {
		if (c->bindings[i].n_keys == n_keys &&
				memcmp(c->bindings[i].keys, keys, n_keys * sizeof(*keys)) == 0) {
			binding_free(&c->bindings[i]);
			memmove(&c->bindings[i], &c->bindings[i + 1],
				(c->n_bindings - i - 1) * sizeof(struct binding));
			c->n_bindings--;
			break;
		}
	}
	c->bindings = realloc(c->bindings, (c->n_bindings + 1) * sizeof(struct binding));
	struct binding *b = &c->bindings[c->n_bindings++];
	*b = (struct binding){ .n_keys = n_keys, .func = action ? action->func : NULL,
		.owned = arg ? strdup(arg) : NULL };
	memcpy(b->keys, keys, n_keys * sizeof(*keys));
	b->arg.s = b->owned;
	return b;
}

/* Whole-string numbers within bounds: atoi/sscanf took "99999999999" (undefined
 * behaviour), and floats like 1e20 or inf, as values */
static bool parse_int(const char *s, long min, long max, int *out) {
	char *end;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (end == s || *end || errno || v < min || v > max) {
		return false;
	}
	*out = v;
	return true;
}

static bool parse_float(const char *s, float min, float max, float *out) {
	char *end;
	errno = 0;
	float v = strtof(s, &end);
	if (end == s || *end || errno || !isfinite(v) || v < min || v > max) {
		return false;
	}
	*out = v;
	return true;
}

/* WxH or WxH@Hz */
static bool parse_mode(char *s, struct output_config *oc) {
	char *at = strchr(s, '@'), *x = strchr(s, 'x');
	float hz = 0;
	if (at) {
		*at++ = '\0';
		if (!parse_float(at, 1, 1000, &hz)) {
			return false;
		}
	}
	if (!x) {
		return false;
	}
	*x++ = '\0';
	if (!parse_int(s, 1, OUTPUT_SIZE_MAX, &oc->width) ||
			!parse_int(x, 1, OUTPUT_SIZE_MAX, &oc->height)) {
		return false;
	}
	oc->refresh_mhz = (int)(hz * 1000);
	return true;
}

/* X,Y */
static bool parse_position(char *s, struct output_config *oc) {
	char *comma = strchr(s, ',');
	if (!comma) {
		return false;
	}
	*comma++ = '\0';
	return parse_int(s, -OUTPUT_POS_MAX, OUTPUT_POS_MAX, &oc->x) &&
		parse_int(comma, -OUTPUT_POS_MAX, OUTPUT_POS_MAX, &oc->y);
}

static struct output_config *output_config_get(struct akasha_config *c, const char *name) {
	for (size_t i = 0; i < c->n_outputs; i++) {
		if (strcmp(c->outputs[i].name, name) == 0) {
			return &c->outputs[i];
		}
	}
	c->outputs = realloc(c->outputs, (c->n_outputs + 1) * sizeof(struct output_config));
	struct output_config *oc = &c->outputs[c->n_outputs++];
	*oc = (struct output_config){ .name = strdup(name), .transform = -1 };
	return oc;
}

static bool parse_transform(const char *s, int *out) {
	static const char *names[] = {
		"normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270",
	};
	for (int i = 0; i < (int)LENGTH(names); i++) {
		if (strcmp(s, names[i]) == 0) {
			*out = i;
			return true;
		}
	}
	return false;
}

/* output NAME [disable] [mode WxH[@Hz]] [scale S] [position X,Y] [transform T] */
static bool parse_output(struct akasha_config *c, char *rest) {
	char *save, *name = strtok_r(rest, " \t", &save);
	if (!name) {
		return false;
	}
	struct output_config *oc = output_config_get(c, name);
	char *key;
	while ((key = strtok_r(NULL, " \t", &save))) {
		if (strcmp(key, "disable") == 0) {
			oc->disable = true;
			continue;
		}
		if (strcmp(key, "enable") == 0) {
			oc->disable = false;
			continue;
		}
		char *val = strtok_r(NULL, " \t", &save);
		if (!val) {
			return false;
		}
		if (strcmp(key, "mode") == 0) {
			if (!parse_mode(val, oc)) {
				return false;
			}
		} else if (strcmp(key, "scale") == 0) {
			if (!parse_float(val, 0.1f, OUTPUT_SCALE_MAX, &oc->scale)) {
				return false;
			}
		} else if (strcmp(key, "position") == 0) {
			if (!parse_position(val, oc)) {
				return false;
			}
			oc->has_position = true;
		} else if (strcmp(key, "transform") == 0) {
			if (!parse_transform(val, &oc->transform)) {
				return false;
			}
		} else {
			return false;
		}
	}
	return true;
}

static bool parse_bool(const char *s, int *out) {
	if (strcmp(s, "on") == 0 || strcmp(s, "enabled") == 0 || strcmp(s, "yes") == 0) {
		*out = 1;
	} else if (strcmp(s, "off") == 0 || strcmp(s, "disabled") == 0 || strcmp(s, "no") == 0) {
		*out = 0;
	} else {
		return false;
	}
	return true;
}

/* index + 1 of s in names, 0 if missing */
static int parse_choice(const char *s, const char *const *names, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (strcmp(s, names[i]) == 0) {
			return i + 1;
		}
	}
	return 0;
}

static struct input_config *input_config_get(struct akasha_config *c, const char *selector) {
	for (size_t i = 0; i < c->n_inputs; i++) {
		if (strcmp(c->inputs[i].selector, selector) == 0) {
			return &c->inputs[i];
		}
	}
	c->inputs = realloc(c->inputs, (c->n_inputs + 1) * sizeof(struct input_config));
	struct input_config *ic = &c->inputs[c->n_inputs++];
	*ic = (struct input_config){
		.selector = strdup(selector),
		.tap = -1, .natural_scroll = -1, .dwt = -1, .left_handed = -1, .middle_emulation = -1,
	};
	return ic;
}

/* input SELECTOR KEY VALUE [KEY VALUE]... */
static bool parse_input(struct akasha_config *c, char *rest) {
	static const char *const accel[] = { "flat", "adaptive" };
	static const char *const scroll[] = { "none", "two-finger", "edge", "on-button-down" };
	static const char *const click[] = { "none", "button-areas", "clickfinger" };
	char *save, *selector = strtok_r(rest, " \t", &save);
	if (!selector) {
		return false;
	}
	/* parse into a copy so a bad line changes nothing */
	struct input_config *ic = input_config_get(c, selector);
	struct input_config next = *ic;
	char *key;
	bool any = false;
	while ((key = strtok_r(NULL, " \t", &save))) {
		char *val = strtok_r(NULL, " \t", &save);
		if (!val) {
			return false;
		}
		bool ok;
		if (strcmp(key, "tap") == 0) {
			ok = parse_bool(val, &next.tap);
		} else if (strcmp(key, "natural-scroll") == 0) {
			ok = parse_bool(val, &next.natural_scroll);
		} else if (strcmp(key, "dwt") == 0) {
			ok = parse_bool(val, &next.dwt);
		} else if (strcmp(key, "left-handed") == 0) {
			ok = parse_bool(val, &next.left_handed);
		} else if (strcmp(key, "middle-emulation") == 0) {
			ok = parse_bool(val, &next.middle_emulation);
		} else if (strcmp(key, "accel-profile") == 0) {
			ok = (next.accel_profile = parse_choice(val, accel, LENGTH(accel))) != 0;
		} else if (strcmp(key, "scroll-method") == 0) {
			ok = (next.scroll_method = parse_choice(val, scroll, LENGTH(scroll))) != 0;
		} else if (strcmp(key, "click-method") == 0) {
			ok = (next.click_method = parse_choice(val, click, LENGTH(click))) != 0;
		} else if (strcmp(key, "accel-speed") == 0) {
			char *end;
			next.accel_speed = strtod(val, &end);
			next.has_accel_speed = true;
			ok = *end == '\0' && next.accel_speed >= -1.0 && next.accel_speed <= 1.0;
		} else {
			ok = false;
		}
		if (!ok) {
			return false;
		}
		any = true;
	}
	*ic = next;
	return any;
}

static bool parse_keyboard(struct akasha_config *c, char *rest) {
	char *save, *tok = strtok_r(rest, " \t", &save);
	for (; tok; tok = strtok_r(NULL, " \t", &save)) {
		char *eq = strchr(tok, '=');
		if (!eq) {
			return false;
		}
		*eq++ = '\0';
		char **field = strcmp(tok, "layout") == 0 ? &c->xkb_layout :
			strcmp(tok, "variant") == 0 ? &c->xkb_variant :
			strcmp(tok, "options") == 0 ? &c->xkb_options :
			strcmp(tok, "model") == 0 ? &c->xkb_model : NULL;
		if (!field) {
			return false;
		}
		free(*field);
		*field = strdup(eq);
	}
	return true;
}

/* Next word of *s, "double quoted" if it has spaces; NULL at the end */
static char *next_word(char **s) {
	char *p = *s + strspn(*s, " \t");
	if (!*p) {
		return NULL;
	}
	char *start = p, *out = p;
	bool quoted = false;
	for (; *p && (quoted || (*p != ' ' && *p != '\t')); p++) {
		if (*p == '"') {
			quoted = !quoted;
		} else {
			*out++ = *p;
		}
	}
	if (*p) {
		p++;
	}
	*out = '\0';
	*s = p;
	if (quoted) {
		*start = '\0'; /* unterminated: a word nothing accepts */
	}
	return start;
}

/* rule [app_id=GLOB] [title=GLOB] float|background... */
static bool parse_rule(struct akasha_config *c, char *rest) {
	struct window_rule r = { 0 };
	bool action = false, ok = true;
	char *word;
	while (ok && (word = next_word(&rest))) {
		if (strncmp(word, "app_id=", 7) == 0 && !r.app_id) {
			r.app_id = strdup(word + 7);
		} else if (strncmp(word, "title=", 6) == 0 && !r.title) {
			r.title = strdup(word + 6);
		} else if (strcmp(word, "float") == 0) {
			r.floating = action = true;
		} else if (strcmp(word, "background") == 0) {
			r.background = action = true;
		} else {
			ok = false;
		}
	}
	ok = ok && action && (r.app_id || r.title);
	if (!ok) {
		free(r.app_id);
		free(r.title);
		return false;
	}
	c->rules = realloc(c->rules, (c->n_rules + 1) * sizeof(*c->rules));
	c->rules[c->n_rules++] = r;
	return true;
}

/*
 * status [left|right] SLOT [ARG], or status none. The first status line of the
 * config drops the defaults, so the config says everything that's shown and
 * in what order. user: from the config file rather than config.h.
 */
static bool parse_status(struct akasha_config *c, char *rest, bool user) {
	if (user && !c->status_user) {
		status_slots_clear(c);
		c->status_user = true;
	}
	if (strcmp(rest, "none") == 0) {
		status_slots_clear(c);
		return true;
	}
	bool right = false;
	char *name = rest + strspn(rest, " \t");
	char *arg = name + strcspn(name, " \t");
	if (*arg) {
		*arg++ = '\0';
		arg += strspn(arg, " \t");
	}
	if (strcmp(name, "left") == 0 || strcmp(name, "right") == 0) {
		right = name[0] == 'r';
		name = arg;
		arg = name + strcspn(name, " \t");
		if (*arg) {
			*arg++ = '\0';
			arg += strspn(arg, " \t");
		}
	}
	int interval_ms = 0;
	if (strcmp(name, "cpu") == 0 || strcmp(name, "ram") == 0 ||
			strcmp(name, "gpu") == 0 || strcmp(name, "bat") == 0) {
		if (*arg) {
			return false;
		}
	} else if (strcmp(name, "disk") == 0) {
		arg = *arg ? arg : "/";
		if (*arg != '/') {
			return false;
		}
	} else if (strcmp(name, "time") == 0) {
		arg = *arg ? arg : "%H:%M";
	} else if (strcmp(name, "exec") == 0) {
		/* exec SECONDS CMD */
		char *cmd = arg + strcspn(arg, " \t");
		if (*cmd) {
			*cmd++ = '\0';
			cmd += strspn(cmd, " \t");
		}
		float seconds;
		if (!parse_float(arg, 0.1f, 86400.0f, &seconds) || !*cmd) {
			return false;
		}
		interval_ms = (int)(seconds * 1000);
		arg = cmd;
	} else {
		return false;
	}
	if (c->n_status == STATUS_SLOTS_MAX) {
		return false;
	}
	c->status = realloc(c->status, (c->n_status + 1) * sizeof(*c->status));
	c->status[c->n_status++] = (struct status_slot){ .right = right, .name = strdup(name),
		.arg = strdup(arg), .interval_ms = interval_ms };
	return true;
}

/* Why the line parse_line just refused is wrong, when "cannot parse" isn't
 * enough; NULL otherwise */
static char parse_why_buf[512];
static const char *parse_why;

static bool on_path(const char *cmd) {
	const char *path = getenv("PATH");
	while (path && *path) {
		size_t len = strcspn(path, ":");
		char full[4096];
		if (len > 0 && snprintf(full, sizeof(full), "%.*s/%s", (int)len, path, cmd) <
				(int)sizeof(full) && access(full, X_OK) == 0) {
			return true;
		}
		path += len + (path[len] == ':');
	}
	return false;
}

/* #rrggbb or #rrggbbaa, nothing else */
static bool is_color(const char *s) {
	if (*s != '#') {
		return false;
	}
	size_t len = strspn(s + 1, "0123456789abcdefABCDEF");
	return (len == 6 || len == 8) && !s[1 + len];
}

/*
 * overlay KEY VALUE: the overlay's look. font FAMILY [SIZE] (the list's
 * size, 6-72; the prompt and small text follow), icon-theme NAME, and the
 * colours: background, background-wallpaper, text, dim, selection, panel,
 * error.
 */
static bool parse_overlay_theme(struct akasha_config *c, char *rest) {
	static const char *const colors[] = { "background", "background-wallpaper", "text",
		"dim", "selection", "panel", "error" };
	char *value = rest + strcspn(rest, " \t");
	if (*value) {
		*value++ = '\0';
		value += strspn(value, " \t");
	}
	if (!*value) {
		return false;
	}
	bool ok = false;
	for (size_t i = 0; i < LENGTH(colors) && !ok; i++) {
		ok = strcmp(rest, colors[i]) == 0 && is_color(value);
	}
	if (strcmp(rest, "font") == 0) {
		/* a size at the end, if the last word is a number */
		const char *last = strrchr(value, ' ');
		last = last ? last + 1 : NULL;
		int size;
		ok = !last || strspn(last, "0123456789") != strlen(last) ||
			parse_int(last, 6, 72, &size);
	} else if (strcmp(rest, "icon-theme") == 0) {
		ok = !strchr(value, '/') && strcmp(value, ".") != 0 && strcmp(value, "..") != 0;
	}
	if (!ok) {
		return false;
	}
	size_t len = strlen(rest) + strlen(value) + 2;
	char *line = malloc(len);
	snprintf(line, len, "%s\t%s", rest, value);
	c->overlay_theme = realloc(c->overlay_theme, (c->n_overlay_theme + 1) * sizeof(char *));
	c->overlay_theme[c->n_overlay_theme++] = line;
	return true;
}

/* wallpaper PATH [MODE] | none | behind-overlay on|off: MODE as desktops name
 * it, swaybg's in the end */
static bool parse_wallpaper(struct akasha_config *c, char *rest) {
	static const char *const modes[][2] = {
		{ "fill", "fill" }, { "cover", "fill" }, { "zoom", "fill" },
		{ "fit", "fit" }, { "contain", "fit" },
		{ "stretch", "stretch" }, { "center", "center" }, { "tile", "tile" },
	};
	if (strncmp(rest, "behind-overlay", 14) == 0 && isspace((unsigned char)rest[14])) {
		int on;
		if (!parse_bool(rest + 15 + strspn(rest + 15, " \t"), &on)) {
			return false;
		}
		c->wallpaper_behind_overlay = on;
		return true;
	}
	if (strcmp(rest, "none") == 0) {
		free(c->wallpaper);
		c->wallpaper = NULL;
		return true;
	}
	const char *mode = "fill";
	char *last = rest + strlen(rest);
	while (last > rest && !isspace((unsigned char)last[-1])) {
		last--;
	}
	for (size_t i = 0; last > rest && i < LENGTH(modes); i++) {
		if (strcmp(last, modes[i][0]) == 0) {
			mode = modes[i][1];
			while (last > rest && isspace((unsigned char)last[-1])) {
				last--;
			}
			*last = '\0';
			break;
		}
	}
	/* the path may have spaces: everything before the mode */
	char path[4096];
	const char *home = getenv("HOME");
	if (strncmp(rest, "~/", 2) == 0 && home) {
		snprintf(path, sizeof(path), "%s%s", home, rest + 1);
	} else if (rest[0] == '/') {
		snprintf(path, sizeof(path), "%s", rest);
	} else {
		parse_why = "the image needs a full path";
		return false;
	}
	if (access(path, R_OK) != 0) {
		parse_why = strerror(errno);
		return false;
	}
	if (!on_path(wallpaper_command)) {
		snprintf(parse_why_buf, sizeof(parse_why_buf), "%s isn't installed", wallpaper_command);
		parse_why = parse_why_buf;
		return false;
	}
	free(c->wallpaper);
	c->wallpaper = strdup(path);
	c->wallpaper_mode = mode;
	return true;
}

static bool parse_line(struct akasha_server *server, struct akasha_config *c, char *line) {
	char *cmd = line + strspn(line, " \t");
	char *rest = cmd + strcspn(cmd, " \t");
	if (*rest) {
		*rest++ = '\0';
		rest += strspn(rest, " \t");
	}
	char *end = rest + strlen(rest);
	while (end > rest && isspace((unsigned char)end[-1])) {
		*--end = '\0';
	}

	if (strcmp(cmd, "modkey") == 0) {
		uint32_t m;
		if (!parse_mod(rest, &m) || m == MOD || m == WLR_MODIFIER_SHIFT) {
			return false;
		}
		c->modkey = m;
		return true;
	}
	if (strcmp(cmd, "bind") == 0 || strcmp(cmd, "unbind") == 0) {
		/* bind [--locked] [--repeat] KEY [KEY...] ACTION [ARG]: the keys end
		 * at the first action name */
		bool locked = false, repeat = false;
		char *word = rest, *arg = NULL;
		while (strcmp(cmd, "bind") == 0 && strncmp(word, "--", 2) == 0) {
			char *end = word + strcspn(word, " \t");
			char *next = *end ? end + 1 + strspn(end + 1, " \t") : end;
			*end = '\0';
			if (strcmp(word, "--locked") == 0) {
				locked = true;
			} else if (strcmp(word, "--repeat") == 0) {
				repeat = true;
			} else {
				return false;
			}
			word = next;
		}
		struct key_combo keys[CHORD_MAX];
		size_t n_keys = 0;
		const struct action *action = NULL;
		while (*word) {
			char *end = word + strcspn(word, " \t");
			char *next = *end ? end + 1 + strspn(end + 1, " \t") : end;
			*end = '\0';
			if (strcmp(cmd, "bind") == 0 && n_keys > 0 && (action = action_find(word))) {
				arg = next;
				break;
			}
			if (n_keys == CHORD_MAX ||
					!parse_combo(word, &keys[n_keys].mods, &keys[n_keys].sym)) {
				return false;
			}
			n_keys++;
			word = next;
		}
		if (strcmp(cmd, "unbind") == 0) {
			if (n_keys == 0) {
				return false;
			}
			bind_set(c, keys, n_keys, NULL, NULL);
			return true;
		}
		/* only single keys repeat or work while locked */
		if (!action || (action->func == spawn && !*arg) || ((locked || repeat) && n_keys > 1)) {
			return false;
		}
		struct binding *b = bind_set(c, keys, n_keys, action, *arg ? arg : NULL);
		b->locked = locked;
		b->repeat = repeat;
		return true;
	}
	if (strcmp(cmd, "autostart") == 0 && *rest) {
		c->autostart = realloc(c->autostart, (c->n_autostart + 1) * sizeof(char *));
		c->autostart[c->n_autostart++] = strdup(rest);
		return true;
	}
	if (strcmp(cmd, "background") == 0) {
		return parse_color(rest, c->bgcolor);
	}
	if (strcmp(cmd, "border") == 0) {
		char *color = rest + strcspn(rest, " \t");
		if (*color) {
			*color++ = '\0';
		}
		if (!parse_int(rest, 0, 64, &c->border_width)) {
			return false;
		}
		return !*color || parse_color(color + strspn(color, " \t"), c->border_color);
	}
	if (strcmp(cmd, "xwayland") == 0) {
		if (strcmp(rest, "lazy") == 0) {
			c->xwayland = XWAYLAND_LAZY;
		} else if (strcmp(rest, "eager") == 0) {
			c->xwayland = XWAYLAND_EAGER;
		} else if (strcmp(rest, "off") == 0) {
			c->xwayland = XWAYLAND_OFF;
		} else {
			return false;
		}
		return true;
	}
	if (strcmp(cmd, "overlay") == 0) {
		return parse_overlay_theme(c, rest);
	}
	if (strcmp(cmd, "terminal") == 0) {
		/* terminal CMD: what MOD+Return and Terminal=true apps run */
		if (!*rest) {
			return false;
		}
		free(c->terminal);
		c->terminal = strdup(rest);
		return true;
	}
	if (strcmp(cmd, "cursor") == 0) {
		/* cursor THEME [SIZE] */
		char *size = rest + strcspn(rest, " \t");
		if (*size) {
			*size++ = '\0';
			size += strspn(size, " \t");
		}
		char *end;
		long n = *size ? strtol(size, &end, 10) : 0;
		if (!*rest || (*size && (*end || n <= 0 || n > 512))) {
			return false;
		}
		free(c->cursor_theme);
		c->cursor_theme = strdup(rest);
		c->cursor_size = n;
		return true;
	}
	if (strcmp(cmd, "fade") == 0) {
		/* fade on|off [MS] */
		char *ms = rest + strcspn(rest, " \t");
		if (*ms) {
			*ms++ = '\0';
			ms += strspn(ms, " \t");
		}
		int n = c->fade_ms;
		if ((strcmp(rest, "on") != 0 && strcmp(rest, "off") != 0) ||
				(*ms && !parse_int(ms, 1, 2000, &n))) {
			return false;
		}
		c->fade = strcmp(rest, "on") == 0;
		c->fade_ms = n;
		return true;
	}
	if (strcmp(cmd, "slide") == 0) {
		/* slide off|up|down|left|right [PX]: the way the overlay moves as it
		 * opens (back the other way as it closes), while it fades */
		static const struct { const char *name; int x, y; } dirs[] = {
			{ "off", 0, 0 }, { "up", 0, 1 }, { "down", 0, -1 },
			{ "left", 1, 0 }, { "right", -1, 0 },
		};
		char *px = rest + strcspn(rest, " \t");
		if (*px) {
			*px++ = '\0';
			px += strspn(px, " \t");
		}
		int n = default_slide_px;
		if (*px && !parse_int(px, 1, 2000, &n)) {
			return false;
		}
		for (size_t i = 0; i < LENGTH(dirs); i++) {
			if (strcmp(rest, dirs[i].name) == 0) {
				c->slide_x = dirs[i].x * n;
				c->slide_y = dirs[i].y * n;
				return true;
			}
		}
		return false;
	}
	if (strcmp(cmd, "shelf") == 0) {
		/* shelf keep-on-lock | clear-on-lock | budget MB */
		if (strncmp(rest, "budget", 6) == 0 && (rest[6] == ' ' || rest[6] == '\t')) {
			return parse_int(rest + 7 + strspn(rest + 7, " \t"), 1, 4096, &c->shelf_budget_mb);
		}
		if (strcmp(rest, "keep-on-lock") != 0 && strcmp(rest, "clear-on-lock") != 0) {
			return false;
		}
		c->shelf_keep_on_lock = strcmp(rest, "keep-on-lock") == 0;
		return true;
	}
	if (strcmp(cmd, "repeat") == 0) {
		/* repeat RATE DELAY: per second (0: no repeat), milliseconds */
		char *delay = rest + strcspn(rest, " \t");
		if (*delay) {
			*delay++ = '\0';
			delay += strspn(delay, " \t");
		}
		int rate, ms;
		if (!parse_int(rest, 0, 1000, &rate) || !parse_int(delay, 1, 10000, &ms)) {
			return false;
		}
		c->repeat_rate = rate;
		c->repeat_delay = ms;
		return true;
	}
	if (strcmp(cmd, "wallpaper") == 0) {
		return parse_wallpaper(c, rest);
	}
	if (strcmp(cmd, "rule") == 0) {
		return parse_rule(c, rest);
	}
	if (strcmp(cmd, "status") == 0) {
		return parse_status(c, rest, true);
	}
	if (strcmp(cmd, "keyboard") == 0) {
		return parse_keyboard(c, rest);
	}
	if (strcmp(cmd, "output") == 0) {
		return parse_output(c, rest);
	}
	if (strcmp(cmd, "input") == 0) {
		return parse_input(c, rest);
	}
	return false;
}

static FILE *config_open(char *path, size_t size) {
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && *xdg) {
		snprintf(path, size, "%s/akasha/config", xdg);
	} else if (home) {
		snprintf(path, size, "%s/.config/akasha/config", home);
	} else {
		return NULL;
	}
	return fopen(path, "r");
}

/* "value  # comment": a # after a space and before a space (or the end) starts a
 * comment, so colors (#3a6ccc) and words like a#b are left alone */
static void strip_comment(char *line) {
	for (char *h = strchr(line, '#'); h; h = strchr(h + 1, '#')) {
		if (h > line && (h[-1] == ' ' || h[-1] == '\t') &&
				(h[1] == '\0' || h[1] == ' ' || h[1] == '\t')) {
			*h = '\0';
			return;
		}
	}
}

static void config_errors_clear(struct akasha_server *server) {
	for (size_t i = 0; i < server->n_config_errors; i++) {
		free(server->config_errors[i]);
	}
	free(server->config_errors);
	server->config_errors = NULL;
	server->n_config_errors = 0;
}

/* FNV-1a of the file, 0 when there's none: hot reload skips a file that
 * didn't change (an editor's backup, or akashactl reload got there first) */
static uint64_t hash_add(uint64_t h, const char *s, size_t len) {
	for (size_t i = 0; i < len; i++) {
		h = (h ^ (unsigned char)s[i]) * 1099511628211ULL;
	}
	return h;
}

/*
 * Reads the config. At startup bad lines are skipped and the rest applies
 * (akasha has to start); on a reload (keep_on_error) a config with any bad
 * line changes nothing. Either way the errors are kept for the overlay.
 */
bool config_load(struct akasha_server *server, bool keep_on_error) {
	struct akasha_config c = { 0 };
	config_defaults(&c);
	for (size_t i = 0; default_binds[i]; i++) {
		char *line = strdup(default_binds[i]);
		if (!parse_line(server, &c, line)) {
			alog("config.h: cannot parse: %s", default_binds[i]);
		}
		free(line);
	}
	for (size_t i = 0; status_slots[i]; i++) {
		char *line = strdup(status_slots[i]);
		if (!parse_status(&c, line, false)) {
			alog("config.h: cannot parse status: %s", status_slots[i]);
		}
		free(line);
	}
	char **errors = NULL;
	size_t n_errors = 0;
	uint64_t hash = 0;
	char path[4096];
	FILE *f = config_open(path, sizeof(path));
	if (f) {
		hash = 14695981039346656037ULL;
		char *line = NULL;
		size_t cap = 0;
		ssize_t len;
		int lineno = 0;
		while ((len = getline(&line, &cap, f)) > 0) {
			hash = hash_add(hash, line, len);
			lineno++;
			line[strcspn(line, "\n")] = '\0';
			char *p = line + strspn(line, " \t");
			if (*p == '\0' || *p == '#') {
				continue;
			}
			char *copy = strdup(p);
			strip_comment(p);
			parse_why = NULL;
			if (!parse_line(server, &c, p)) {
				char *msg = NULL;
				if (asprintf(&msg, "%s:%d: cannot parse: %s%s%s%s", path, lineno, copy,
						parse_why ? " (" : "", parse_why ? parse_why : "",
						parse_why ? ")" : "") >= 0) {
					alog("%s", msg);
					errors = realloc(errors, (n_errors + 1) * sizeof(*errors));
					errors[n_errors++] = msg;
				}
			}
			free(copy);
		}
		free(line);
		fclose(f);
	}
	config_errors_clear(server);
	server->config_errors = errors;
	server->n_config_errors = n_errors;
	server->config_hash = hash;
	server->config_rejected = keep_on_error && n_errors > 0;
	if (server->config_rejected) {
		alog("config has errors: old settings kept");
		config_clear(&c);
		return false;
	}
	/* the bindings are about to be freed */
	bind_repeat_stop(server);
	server->bind_ran = NULL;
	config_clear(&server->config);
	server->config = c;
	if (!server->modkey_forced) {
		server->modkey = c.modkey;
	}
	return true;
}

uint64_t config_file_hash(void) {
	char path[4096];
	FILE *f = config_open(path, sizeof(path));
	if (!f) {
		return 0;
	}
	uint64_t hash = 14695981039346656037ULL;
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
		hash = hash_add(hash, buf, n);
	}
	fclose(f);
	return hash;
}

/* the config directory, to watch */
bool config_dir(char *path, size_t size) {
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	int n;
	if (xdg && *xdg) {
		n = snprintf(path, size, "%s/akasha", xdg);
	} else if (home) {
		n = snprintf(path, size, "%s/.config/akasha", home);
	} else {
		return false;
	}
	return n > 0 && (size_t)n < size;
}

void config_finish(struct akasha_server *server) {
	config_clear(&server->config);
	config_errors_clear(server);
}

const struct output_config *config_output(struct akasha_server *server, const char *name) {
	const struct output_config *wildcard = NULL;
	for (size_t i = 0; i < server->config.n_outputs; i++) {
		if (strcmp(server->config.outputs[i].name, name) == 0) {
			return &server->config.outputs[i];
		}
		if (strcmp(server->config.outputs[i].name, "*") == 0) {
			wildcard = &server->config.outputs[i];
		}
	}
	return wildcard;
}

/* The unbind action: an unbind line, until the next reload */
bool config_unbind(struct akasha_server *server, const char *keys) {
	char line[512];
	if (snprintf(line, sizeof(line), "unbind %s", keys) >= (int)sizeof(line)) {
		return false;
	}
	/* the bindings may move */
	bind_repeat_stop(server);
	server->bind_ran = NULL;
	return parse_line(server, &server->config, line);
}
