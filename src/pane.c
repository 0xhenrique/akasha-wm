#include <stdlib.h>
#include <string.h>
#include "akasha.h"

static struct akasha_pane *pane_new(struct akasha_output *output, struct akasha_pane *parent) {
	struct akasha_pane *pane = calloc(1, sizeof(*pane));
	pane->output = output;
	pane->parent = parent;
	pane->ratio = 0.5f;
	return pane;
}

static void pane_set_view(struct akasha_pane *pane, struct akasha_view *view) {
	if (pane->view) {
		pane->view->pane = NULL;
	}
	if (view && view->pane) {
		view->pane->view = NULL;
	}
	pane->view = view;
	if (view) {
		view->pane = pane;
	}
}

static void pane_hide_all(struct akasha_pane *pane) {
	if (!pane) {
		return;
	}
	if (pane->split == SPLIT_NONE) {
		pane_set_view(pane, NULL);
		return;
	}
	pane_hide_all(pane->first);
	pane_hide_all(pane->second);
}

static void pane_free(struct akasha_pane *pane) {
	if (!pane) {
		return;
	}
	pane_free(pane->first);
	pane_free(pane->second);
	free(pane);
}

struct akasha_pane *pane_first_leaf(struct akasha_pane *pane) {
	while (pane && pane->split != SPLIT_NONE) {
		pane = pane->first;
	}
	return pane;
}

static struct akasha_pane *pane_next_leaf(struct akasha_server *server, struct akasha_pane *pane) {
	struct akasha_pane *p = pane;
	while (p->parent && p == p->parent->second) {
		p = p->parent;
	}
	if (p->parent) {
		return pane_first_leaf(p->parent->second);
	}
	struct wl_list *link = &p->output->link;
	for (;;) {
		link = link->next;
		if (link == &server->outputs) {
			continue;
		}
		struct akasha_output *next = wl_container_of(link, next, link);
		if (next->root) {
			return pane_first_leaf(next->root);
		}
	}
}

void pane_layout(struct akasha_pane *pane, struct wlr_box box) {
	pane->box = box;
	if (pane->split == SPLIT_NONE) {
		return;
	}
	struct wlr_box a = box, b = box;
	if (pane->split == SPLIT_HORIZONTAL) {
		a.width = box.width * pane->ratio;
		b.x = box.x + a.width;
		b.width = box.width - a.width;
	} else {
		a.height = box.height * pane->ratio;
		b.y = box.y + a.height;
		b.height = box.height - a.height;
	}
	pane_layout(pane->first, a);
	pane_layout(pane->second, b);
}

struct akasha_pane *pane_at(struct akasha_server *server, double lx, double ly) {
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		struct akasha_pane *p = output->root;
		if (!p || !wlr_box_contains_point(&p->box, lx, ly)) {
			continue;
		}
		while (p->split != SPLIT_NONE) {
			p = wlr_box_contains_point(&p->first->box, lx, ly) ? p->first : p->second;
		}
		return p;
	}
	return NULL;
}

static void layout_history_clear(struct akasha_output *output);
static void layout_record(struct akasha_server *server, bool resize);
static void registers_finish(struct akasha_server *server);

/* most recently used buffer that no pane shows */
struct akasha_view *buffer_first_hidden(struct akasha_server *server) {
	struct akasha_view *view;
	wl_list_for_each(view, &server->buffers, link) {
		if (!view->pane) {
			return view;
		}
	}
	return NULL;
}

void pane_display(struct akasha_pane *pane, struct akasha_view *view) {
	pane_set_view(pane, view);
}

/*
 * Outputs that go away (unplugged, disabled) leave their pane tree behind, by
 * output name. When the output comes back it gets the same panes, showing the
 * same buffers where those are still around and not shown elsewhere.
 */
#define MAX_SAVED_LAYOUTS 8

static void saved_layout_free(struct saved_layout *saved) {
	wl_list_remove(&saved->link);
	pane_free(saved->root);
	free(saved->name);
	free(saved);
}

static void pane_save_views(struct akasha_pane *pane) {
	pane->output = NULL;
	if (pane->split == SPLIT_NONE) {
		pane->saved_view = pane->view;
		pane_set_view(pane, NULL);
		return;
	}
	pane_save_views(pane->first);
	pane_save_views(pane->second);
}

static void pane_restore_views(struct akasha_pane *pane, struct akasha_output *output) {
	pane->output = output;
	if (pane->split == SPLIT_NONE) {
		struct akasha_view *view = pane->saved_view;
		pane->saved_view = NULL;
		if (view && !view->pane) {
			pane_set_view(pane, view);
		} else {
			pane->dedicated = false;
		}
		return;
	}
	pane_restore_views(pane->first, output);
	pane_restore_views(pane->second, output);
}

static void pane_forget(struct akasha_pane *pane, struct akasha_view *view) {
	if (!pane) {
		return;
	}
	if (pane->saved_view == view) {
		pane->saved_view = NULL;
	}
	pane_forget(pane->first, view);
	pane_forget(pane->second, view);
}

/* the view stops being a buffer (closed, or became a dialog) */
void pane_forget_view(struct akasha_server *server, struct akasha_view *view) {
	struct saved_layout *saved;
	wl_list_for_each(saved, &server->saved_layouts, link) {
		pane_forget(saved->root, view);
	}
	for (size_t i = 0; i < LENGTH(server->registers); i++) {
		if (server->registers[i]) {
			pane_forget(server->registers[i]->root, view);
		}
	}
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		for (size_t i = 0; i < output->n_undo; i++) {
			pane_forget(output->undo[i]->root, view);
		}
		for (size_t i = 0; i < output->n_redo; i++) {
			pane_forget(output->redo[i]->root, view);
		}
	}
}

void pane_saved_finish(struct akasha_server *server) {
	registers_finish(server);
	struct saved_layout *saved, *tmp;
	wl_list_for_each_safe(saved, tmp, &server->saved_layouts, link) {
		saved_layout_free(saved);
	}
}

static struct saved_layout *saved_layout_take(struct akasha_server *server, const char *name) {
	struct saved_layout *saved;
	wl_list_for_each(saved, &server->saved_layouts, link) {
		if (strcmp(saved->name, name) == 0) {
			wl_list_remove(&saved->link);
			wl_list_init(&saved->link);
			return saved;
		}
	}
	return NULL;
}

void pane_output_add(struct akasha_output *output) {
	struct akasha_server *server = output->server;
	struct saved_layout *saved = saved_layout_take(server, output->wlr_output->name);
	struct akasha_pane *focus = NULL;
	if (saved) {
		output->root = saved->root;
		pane_restore_views(output->root, output);
		focus = saved->focused ? saved->focused : pane_first_leaf(output->root);
		saved->root = NULL;
		saved_layout_free(saved);
	} else {
		output->root = pane_new(output, NULL);
		focus = output->root;
	}
	/* hotplug doesn't move focus, unless there was nowhere else to be */
	if (!server->focused_pane) {
		server->focused_pane = focus;
		if (!focus->view) {
			pane_display(focus, buffer_first_hidden(server));
		}
	}
}

void pane_output_remove(struct akasha_output *output) {
	struct akasha_server *server = output->server;
	bool had_focus = server->focused_pane && server->focused_pane->output == output;
	layout_history_clear(output);
	if (server->shutting_down) {
		pane_hide_all(output->root);
		pane_free(output->root);
	} else {
		struct saved_layout *old = saved_layout_take(server, output->wlr_output->name);
		if (old) {
			saved_layout_free(old);
		}
		struct saved_layout *saved = calloc(1, sizeof(*saved));
		saved->name = strdup(output->wlr_output->name);
		saved->root = output->root;
		saved->focused = had_focus ? server->focused_pane : NULL;
		pane_save_views(output->root);
		wl_list_insert(&server->saved_layouts, &saved->link);
		if (wl_list_length(&server->saved_layouts) > MAX_SAVED_LAYOUTS) {
			saved_layout_free(wl_container_of(server->saved_layouts.prev, saved, link));
		}
	}
	output->root = NULL;
	if (had_focus) {
		server->focused_pane = NULL;
		struct akasha_output *other;
		wl_list_for_each(other, &server->outputs, link) {
			if (other != output && other->root) {
				server->focused_pane = pane_first_leaf(other->root);
				break;
			}
		}
	}
}


/*
 * layout-undo / layout-redo, like Emacs' winner-mode: each output keeps the
 * pane trees it had before its last changes (splits, closes, swaps, resizes),
 * with the buffers they showed.
 */

/* A copy of a tree, from the live one (buffers in view) or a saved one (in saved_view) */
static struct akasha_pane *pane_clone(const struct akasha_pane *src, struct akasha_pane *parent,
		bool live, const struct akasha_pane *focus, struct akasha_pane **focus_out) {
	struct akasha_pane *pane = pane_new(NULL, parent);
	pane->split = src->split;
	pane->ratio = src->ratio;
	pane->box = src->box;
	pane->dedicated = src->dedicated;
	if (src->split == SPLIT_NONE) {
		pane->saved_view = live ? src->view : src->saved_view;
	} else {
		pane->first = pane_clone(src->first, pane, live, focus, focus_out);
		pane->second = pane_clone(src->second, pane, live, focus, focus_out);
	}
	if (src == focus) {
		*focus_out = pane;
	}
	return pane;
}

static struct layout *layout_take(struct akasha_output *output) {
	struct layout *layout = calloc(1, sizeof(*layout));
	struct akasha_pane *focus = output->server->focused_pane;
	layout->root = pane_clone(output->root, NULL, true,
		focus && focus->output == output ? focus : NULL, &layout->focused);
	return layout;
}

static void layout_free(struct layout *layout) {
	if (layout) {
		pane_free(layout->root);
		free(layout);
	}
}

static void layout_push(struct layout **stack, size_t *n, struct layout *layout) {
	if (*n == LAYOUT_HISTORY) {
		layout_free(stack[0]);
		memmove(stack, stack + 1, (LAYOUT_HISTORY - 1) * sizeof(*stack));
		(*n)--;
	}
	stack[(*n)++] = layout;
}

static void layout_history_clear(struct akasha_output *output) {
	while (output->n_undo > 0) {
		layout_free(output->undo[--output->n_undo]);
	}
	while (output->n_redo > 0) {
		layout_free(output->redo[--output->n_redo]);
	}
}

/* Before a change to the focused output's panes; a run of resizes counts once */
static void layout_record(struct akasha_server *server, bool resize) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || (resize && server->resizing)) {
		return;
	}
	server->resizing = resize;
	struct akasha_output *output = pane->output;
	layout_push(output->undo, &output->n_undo, layout_take(output));
	while (output->n_redo > 0) {
		layout_free(output->redo[--output->n_redo]);
	}
}

static void pane_fill_empty(struct akasha_server *server, struct akasha_pane *pane) {
	if (pane->split != SPLIT_NONE) {
		pane_fill_empty(server, pane->first);
		pane_fill_empty(server, pane->second);
	} else if (!pane->view) {
		pane_set_view(pane, buffer_first_hidden(server));
	}
}

/* The output gets a copy of the layout: buffers since closed or shown on
 * another output are replaced by hidden ones */
static void layout_apply(struct akasha_output *output, const struct layout *layout) {
	struct akasha_server *server = output->server;
	pane_hide_all(output->root);
	pane_free(output->root);
	struct akasha_pane *focus = NULL;
	output->root = pane_clone(layout->root, NULL, false, layout->focused, &focus);
	pane_restore_views(output->root, output);
	pane_fill_empty(server, output->root);
	server->focused_pane = focus ? focus : pane_first_leaf(output->root);
	server->resizing = false;
	refocus(server);
}

static void layout_step(struct akasha_server *server, bool undo) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane) {
		return;
	}
	struct akasha_output *output = pane->output;
	struct layout **from = undo ? output->undo : output->redo;
	size_t *n_from = undo ? &output->n_undo : &output->n_redo;
	if (*n_from == 0) {
		alog("no further layout %s", undo ? "undo" : "redo");
		return;
	}
	layout_push(undo ? output->redo : output->undo, undo ? &output->n_redo : &output->n_undo,
		layout_take(output));
	struct layout *layout = from[--*n_from];
	layout_apply(output, layout);
	layout_free(layout);
}

void layout_undo(struct akasha_server *server, const Arg *arg) {
	layout_step(server, true);
}

void layout_redo(struct akasha_server *server, const Arg *arg) {
	layout_step(server, false);
}

/*
 * Layout registers, like Emacs' window-configuration-to-register: save the
 * focused output's panes under a key, put them back later (on whichever
 * output has focus then). Without an argument, the next key names it.
 */
static void layout_register(struct akasha_server *server, int what, char reg) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane) {
		return;
	}
	struct akasha_output *output = pane->output;
	if (what == 1) {
		layout_free(server->registers[(int)reg]);
		server->registers[(int)reg] = layout_take(output);
		alog("layout saved to register %c", reg);
		return;
	}
	const struct layout *layout = server->registers[(int)reg];
	if (!layout) {
		alog("register %c is empty", reg);
		return;
	}
	layout_record(server, false);
	layout_apply(output, layout);
	alog("layout loaded from register %c", reg);
}

static void layout_register_action(struct akasha_server *server, const Arg *arg, int what) {
	if (arg && arg->s) {
		if (strlen(arg->s) == 1 && arg->s[0] > ' ' && arg->s[0] < 0x7f) {
			layout_register(server, what, arg->s[0]);
		} else {
			alog("a register is one printable character, not \"%s\"", arg->s);
		}
		return;
	}
	server->register_pending = what;
	const char *f[] = { "chord", what == 1 ? "Save layout to register:" : "Load layout from register:" };
	ipc_event(server, f, 2);
}

void layout_save(struct akasha_server *server, const Arg *arg) {
	layout_register_action(server, arg, 1);
}

void layout_load(struct akasha_server *server, const Arg *arg) {
	layout_register_action(server, arg, 2);
}

/* A key while a register is asked for: false for modifiers, which wait */
bool layout_register_key(struct akasha_server *server, xkb_keysym_t sym) {
	uint32_t c = xkb_keysym_to_utf32(sym);
	bool modifier = (sym >= XKB_KEY_Shift_L && sym <= XKB_KEY_Hyper_R) ||
		(sym >= XKB_KEY_ISO_Lock && sym <= XKB_KEY_ISO_Level5_Lock);
	if (modifier) {
		return false;
	}
	int what = server->register_pending;
	server->register_pending = 0;
	const char *f[] = { "chord-end" };
	ipc_event(server, f, 1);
	if (c > ' ' && c < 0x7f) {
		layout_register(server, what, (char)c);
	}
	return true;
}

static void registers_finish(struct akasha_server *server) {
	for (size_t i = 0; i < LENGTH(server->registers); i++) {
		layout_free(server->registers[i]);
		server->registers[i] = NULL;
	}
}
static void pane_focus(struct akasha_server *server, struct akasha_pane *pane) {
	if (!pane) {
		return;
	}
	server->focused_pane = pane;
	if (pane->view) {
		buffer_show(pane->view);
	} else {
		refocus(server);
	}
}

static void pane_split(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane) {
		return;
	}
	layout_record(server, false);
	struct akasha_view *view = pane->view;
	pane_set_view(pane, NULL);
	pane->split = arg && arg->i ? SPLIT_VERTICAL : SPLIT_HORIZONTAL;
	pane->ratio = 0.5f;
	pane->first = pane_new(pane->output, pane);
	pane->second = pane_new(pane->output, pane);
	pane_set_view(pane->first, view);
	pane->first->dedicated = pane->dedicated;
	pane->dedicated = false;
	pane_set_view(pane->second, buffer_first_hidden(server));
	server->focused_pane = pane->first;
	refocus(server);
}


/*
 * Like Emacs' switch-to-buffer-other-window: the buffer goes to the next pane
 * (split off if there is just one) and that pane gets focus. Already shown:
 * its pane gets focus. Without a buffer name, the overlay asks for one.
 */
void other_pane(struct akasha_server *server, const Arg *arg) {
	if (!arg || !arg->s) {
		overlay_toggle(server, &(Arg){ .s = "other" });
		return;
	}
	struct akasha_view *view = buffer_by_name(server, arg->s);
	struct akasha_pane *pane = server->focused_pane;
	if (!view) {
		alog("other-pane: no buffer %s", arg->s);
		return;
	}
	if (view->pane || !pane) {
		buffer_show(view);
		return;
	}
	struct akasha_pane *other = pane_next_leaf(server, pane);
	while (other != pane && other->dedicated) {
		other = pane_next_leaf(server, other);
	}
	if (other == pane) {
		pane_split(server, &(Arg){ .i = pane->box.width < pane->box.height });
		other = pane->second;
	} else {
		layout_record(server, false);
	}
	server->focused_pane = other;
	buffer_show(view);
}

/* Like Emacs' dedicated windows: the pane keeps its buffer */
void pane_dedicate(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->view) {
		return;
	}
	pane->dedicated = !pane->dedicated;
	alog(pane->dedicated ? "pane dedicated to %s" : "pane no longer dedicated to %s",
		pane->view->name);
}

/* Where a buffer being shown goes: the focused pane, unless it's dedicated */
struct akasha_pane *pane_for_buffer(struct akasha_server *server) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->dedicated || !pane->view) {
		return pane;
	}
	for (struct akasha_pane *p = pane_next_leaf(server, pane); p != pane;
			p = pane_next_leaf(server, p)) {
		if (!p->dedicated) {
			return p;
		}
	}
	return NULL;
}
void split_right(struct akasha_server *server, const Arg *arg) {
	pane_split(server, &(Arg){ .i = 0 });
}

void split_below(struct akasha_server *server, const Arg *arg) {
	pane_split(server, &(Arg){ .i = 1 });
}

/* Takes a leaf out of its split; its sibling fills the space. Focus stays
 * where it was, or goes to the sibling if it was in the pane that went. */
static void pane_remove(struct akasha_server *server, struct akasha_pane *pane) {
	struct akasha_pane *parent = pane->parent;
	struct akasha_pane *sibling = parent->first == pane ? parent->second : parent->first;
	bool refocus_sibling = server->focused_pane == pane || server->focused_pane == sibling;
	pane_set_view(pane, NULL);

	struct akasha_view *view = sibling->view;
	if (view) {
		pane_set_view(sibling, NULL);
	}
	parent->split = sibling->split;
	parent->ratio = sibling->ratio;
	parent->dedicated = sibling->dedicated;
	parent->first = sibling->first;
	parent->second = sibling->second;
	if (parent->first) {
		parent->first->parent = parent;
		parent->second->parent = parent;
	}
	pane_set_view(parent, view);
	free(pane);
	free(sibling);
	if (refocus_sibling) {
		server->focused_pane = pane_first_leaf(parent);
	}
}

void pane_close(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->parent) {
		return;
	}
	layout_record(server, false);
	pane_remove(server, pane);
	refocus(server);
}

/* The buffer of a pane closed (or stopped being a buffer): a dedicated pane
 * goes with it, like in Emacs; others show the next hidden buffer */
void pane_buffer_gone(struct akasha_server *server, struct akasha_pane *pane) {
	if (pane->dedicated && pane->parent) {
		pane_remove(server, pane);
		return;
	}
	pane->dedicated = false;
	pane_display(pane, buffer_first_hidden(server));
}

void pane_only(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->parent) {
		return;
	}
	layout_record(server, false);
	struct akasha_pane *root = pane->output->root;
	struct akasha_view *view = pane->view;
	bool dedicated = pane->dedicated;
	pane_set_view(pane, NULL);
	pane_hide_all(root);
	pane_free(root->first);
	pane_free(root->second);
	root->first = root->second = NULL;
	root->split = SPLIT_NONE;
	pane_set_view(root, view);
	root->dedicated = dedicated;
	server->focused_pane = root;
	refocus(server);
}

void pane_next(struct akasha_server *server, const Arg *arg) {
	if (server->focused_pane) {
		pane_focus(server, pane_next_leaf(server, server->focused_pane));
	}
}

void pane_swap(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *a = server->focused_pane;
	struct akasha_pane *b = a ? pane_next_leaf(server, a) : NULL;
	if (!b || a == b) {
		return;
	}
	layout_record(server, false);
	struct akasha_view *va = a->view, *vb = b->view;
	pane_set_view(a, NULL);
	pane_set_view(b, NULL);
	pane_set_view(a, vb);
	pane_set_view(b, va);
	bool dedicated = a->dedicated;
	a->dedicated = b->dedicated;
	b->dedicated = dedicated;
	pane_focus(server, b);
}

static void pane_resize(struct akasha_server *server, float delta) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->parent) {
		return;
	}
	layout_record(server, true);
	struct akasha_pane *parent = pane->parent;
	float r = parent->ratio + (parent->first == pane ? delta : -delta);
	parent->ratio = r < 0.1f ? 0.1f : r > 0.9f ? 0.9f : r;
	arrange(server);
}

void pane_grow(struct akasha_server *server, const Arg *arg) {
	pane_resize(server, 0.05f);
}

void pane_shrink(struct akasha_server *server, const Arg *arg) {
	pane_resize(server, -0.05f);
}

static void collect_leaves(struct akasha_pane *pane, struct akasha_pane **out, size_t *n, size_t max) {
	if (!pane || *n >= max) {
		return;
	}
	if (pane->split == SPLIT_NONE) {
		out[(*n)++] = pane;
		return;
	}
	collect_leaves(pane->first, out, n, max);
	collect_leaves(pane->second, out, n, max);
}

/* arg->i: 0 left, 1 down, 2 up, 3 right. Crosses outputs too. */
static void pane_focus_dir(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *from = server->focused_pane;
	if (!from) {
		return;
	}
	struct akasha_pane *leaves[256];
	size_t n = 0;
	struct akasha_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->root) {
			collect_leaves(output->root, leaves, &n, LENGTH(leaves));
		}
	}
	struct wlr_box f = from->box;
	double fx = f.x + f.width / 2.0, fy = f.y + f.height / 2.0;
	struct akasha_pane *best = NULL;
	double best_d = 0;
	for (size_t i = 0; i < n; i++) {
		struct wlr_box c = leaves[i]->box;
		bool ok;
		switch (arg->i) {
		case 0: ok = c.x + c.width <= f.x; break;
		case 1: ok = c.y >= f.y + f.height; break;
		case 2: ok = c.y + c.height <= f.y; break;
		default: ok = c.x >= f.x + f.width; break;
		}
		if (!ok || leaves[i] == from) {
			continue;
		}
		double dx = c.x + c.width / 2.0 - fx, dy = c.y + c.height / 2.0 - fy;
		double d = dx * dx + dy * dy;
		if (!best || d < best_d) {
			best = leaves[i];
			best_d = d;
		}
	}
	pane_focus(server, best);
}

void focus_left(struct akasha_server *server, const Arg *arg) {
	pane_focus_dir(server, &(Arg){ .i = 0 });
}

void focus_down(struct akasha_server *server, const Arg *arg) {
	pane_focus_dir(server, &(Arg){ .i = 1 });
}

void focus_up(struct akasha_server *server, const Arg *arg) {
	pane_focus_dir(server, &(Arg){ .i = 2 });
}

void focus_right(struct akasha_server *server, const Arg *arg) {
	pane_focus_dir(server, &(Arg){ .i = 3 });
}
