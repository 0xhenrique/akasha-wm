#include <stdlib.h>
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

void pane_output_add(struct akasha_output *output) {
	struct akasha_server *server = output->server;
	output->root = pane_new(output, NULL);
	if (!server->focused_pane) {
		server->focused_pane = output->root;
		pane_display(output->root, buffer_first_hidden(server));
	}
}

void pane_output_remove(struct akasha_output *output) {
	struct akasha_server *server = output->server;
	bool had_focus = server->focused_pane && server->focused_pane->output == output;
	pane_hide_all(output->root);
	pane_free(output->root);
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
	struct akasha_view *view = pane->view;
	pane_set_view(pane, NULL);
	pane->split = arg && arg->i ? SPLIT_VERTICAL : SPLIT_HORIZONTAL;
	pane->ratio = 0.5f;
	pane->first = pane_new(pane->output, pane);
	pane->second = pane_new(pane->output, pane);
	pane_set_view(pane->first, view);
	pane_set_view(pane->second, buffer_first_hidden(server));
	server->focused_pane = pane->first;
	refocus(server);
}

void split_right(struct akasha_server *server, const Arg *arg) {
	pane_split(server, &(Arg){ .i = 0 });
}

void split_below(struct akasha_server *server, const Arg *arg) {
	pane_split(server, &(Arg){ .i = 1 });
}

void pane_close(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->parent) {
		return;
	}
	struct akasha_pane *parent = pane->parent;
	struct akasha_pane *sibling = parent->first == pane ? parent->second : parent->first;
	pane_set_view(pane, NULL);

	struct akasha_view *view = sibling->view;
	if (view) {
		pane_set_view(sibling, NULL);
	}
	parent->split = sibling->split;
	parent->ratio = sibling->ratio;
	parent->first = sibling->first;
	parent->second = sibling->second;
	if (parent->first) {
		parent->first->parent = parent;
		parent->second->parent = parent;
	}
	pane_set_view(parent, view);
	free(pane);
	free(sibling);
	server->focused_pane = pane_first_leaf(parent);
	refocus(server);
}

void pane_only(struct akasha_server *server, const Arg *arg) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->parent) {
		return;
	}
	struct akasha_pane *root = pane->output->root;
	struct akasha_view *view = pane->view;
	pane_set_view(pane, NULL);
	pane_hide_all(root);
	pane_free(root->first);
	pane_free(root->second);
	root->first = root->second = NULL;
	root->split = SPLIT_NONE;
	pane_set_view(root, view);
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
	struct akasha_view *va = a->view, *vb = b->view;
	pane_set_view(a, NULL);
	pane_set_view(b, NULL);
	pane_set_view(a, vb);
	pane_set_view(b, va);
	pane_focus(server, b);
}

static void pane_resize(struct akasha_server *server, float delta) {
	struct akasha_pane *pane = server->focused_pane;
	if (!pane || !pane->parent) {
		return;
	}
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
