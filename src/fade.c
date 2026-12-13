/*
 * Fades (`fade on MS`): a buffer switch fades the new buffer in over the old
 * one's last frame, and the overlay fades in when it opens and out when it
 * closes, sliding while it does with `slide DIR`. The last frame is a
 * snapshot: scene buffers holding the same wlr_buffers, which outlive the
 * client's surface, take no input and go when the fade ends. Fades are
 * stepped just before each output frame, so a frame shows where they are at
 * that moment, not up to a timer step behind; a timer keeps them going, and
 * ending, when no frame comes.
 */
#include <stdio.h>
#include <stdlib.h>
#include "akasha.h"

#define FADE_STEP_MS 8

struct fade {
	struct wl_list link;
	struct akasha_server *server;
	struct wlr_scene_tree *tree;
	/* in: a live tree 0 to 1; out: a last frame 1 to 0; under: a last frame
	 * kept opaque under a buffer fading in. Last frames go at the end. */
	enum { FADE_IN, FADE_OUT, FADE_UNDER } kind;
	char what[64]; /* for `akashactl fades` */
	uint64_t start;
	float alpha;
	/* slide: NODE sits (DX, DY) times 1 - alpha away from where it rests,
	 * so it comes in from there and goes out to there */
	struct wlr_scene_node *slide;
	int rest_x, rest_y, dx, dy;
	struct wl_listener destroy;
};

static int round_px(float v) {
	return (int)(v < 0 ? v - 0.5f : v + 0.5f);
}

static void slide_apply(struct fade *fade) {
	if (fade->slide) {
		float away = 1.0f - fade->alpha;
		wlr_scene_node_set_position(fade->slide, fade->rest_x + round_px(fade->dx * away),
			fade->rest_y + round_px(fade->dy * away));
	}
}

static void fade_set_slide(struct fade *fade, struct wlr_scene_node *node, int dx, int dy) {
	if (!fade || !node || (dx == 0 && dy == 0)) {
		return;
	}
	fade->slide = node;
	fade->rest_x = node->x;
	fade->rest_y = node->y;
	fade->dx = dx;
	fade->dy = dy;
	slide_apply(fade);
}

static bool no_input(struct wlr_scene_buffer *buffer, double *sx, double *sy) {
	return false;
}

/* Copies what TREE shows into DST. Disabled trees are skipped except the
 * root (a buffer just switched away) or all of them (a surface unmapping:
 * the scene disables its tree before we hear of it). */
static void snapshot_tree(struct wlr_scene_tree *dst, struct wlr_scene_tree *tree,
		int x, int y, bool all) {
	struct wlr_scene_node *node;
	wl_list_for_each(node, &tree->children, link) {
		if (node->type == WLR_SCENE_NODE_TREE) {
			if (node->enabled || all) {
				snapshot_tree(dst, wlr_scene_tree_from_node(node),
					x + node->x, y + node->y, all);
			}
			continue;
		}
		if (node->type != WLR_SCENE_NODE_BUFFER || !node->enabled) {
			continue;
		}
		struct wlr_scene_buffer *src = wlr_scene_buffer_from_node(node);
		if (!src->buffer) {
			continue;
		}
		struct wlr_scene_buffer *copy = wlr_scene_buffer_create(dst, src->buffer);
		if (!copy) {
			continue;
		}
		wlr_scene_node_set_position(&copy->node, x + node->x, y + node->y);
		wlr_scene_buffer_set_source_box(copy, &src->src_box);
		wlr_scene_buffer_set_dest_size(copy, src->dst_width, src->dst_height);
		wlr_scene_buffer_set_transform(copy, src->transform);
		wlr_scene_buffer_set_filter_mode(copy, src->filter_mode);
		wlr_scene_buffer_set_opacity(copy, src->opacity);
		copy->point_accepts_input = no_input;
	}
}

static struct wlr_scene_tree *snapshot(struct wlr_scene_tree *tree, bool all) {
	struct wlr_scene_tree *copy = wlr_scene_tree_create(tree->node.parent);
	if (!copy) {
		return NULL;
	}
	wlr_scene_node_set_position(&copy->node, tree->node.x, tree->node.y);
	snapshot_tree(copy, tree, 0, 0, all);
	wlr_scene_node_place_below(&copy->node, &tree->node);
	return copy;
}

static void set_opacity(struct wlr_scene_buffer *buffer, int sx, int sy, void *data) {
	wlr_scene_buffer_set_opacity(buffer, *(float *)data);
}

static void fade_remove(struct fade *fade) {
	wl_list_remove(&fade->link);
	wl_list_remove(&fade->destroy.link);
	free(fade);
}

static void fade_end(struct fade *fade) {
	if (fade->kind != FADE_IN) {
		/* fade_handle_destroy frees it */
		wlr_scene_node_destroy(&fade->tree->node);
		return;
	}
	float one = 1.0f;
	wlr_scene_node_for_each_buffer(&fade->tree->node, set_opacity, &one);
	fade->alpha = 1.0f;
	slide_apply(fade); /* back where it rests */
	fade_remove(fade);
}

static void fade_handle_destroy(struct wl_listener *listener, void *data) {
	struct fade *fade = wl_container_of(listener, fade, destroy);
	fade_remove(fade);
}

/* smoothstep: starts and ends gently */
static float ease(float t) {
	return t * t * (3.0f - 2.0f * t);
}

void fade_step(struct akasha_server *server) {
	uint64_t now = now_msec();
	int ms = server->config.fade_ms > 0 ? server->config.fade_ms : 1;
	struct fade *fade, *tmp;
	wl_list_for_each_safe(fade, tmp, &server->fades, link) {
		float t = (float)(now - fade->start) / ms;
		if (t >= 1.0f) {
			fade_end(fade);
			continue;
		}
		if (fade->kind == FADE_UNDER) {
			continue;
		}
		fade->alpha = fade->kind == FADE_OUT ? 1.0f - ease(t) : ease(t);
		wlr_scene_node_for_each_buffer(&fade->tree->node, set_opacity, &fade->alpha);
		slide_apply(fade);
	}
	if (!wl_list_empty(&server->fades)) {
		wl_event_source_timer_update(server->fade_timer, FADE_STEP_MS);
	}
}

static int fade_tick(void *data) {
	fade_step(data);
	return 0;
}

static const char *const kind_names[] = { "in", "out", "under" };

static struct fade *fade_add(struct akasha_server *server, struct wlr_scene_tree *tree,
		int kind, const char *what) {
	struct fade *fade = calloc(1, sizeof(*fade));
	if (!fade) {
		if (kind != FADE_IN) {
			wlr_scene_node_destroy(&tree->node);
		}
		return NULL;
	}
	fade->server = server;
	fade->tree = tree;
	fade->kind = kind;
	snprintf(fade->what, sizeof(fade->what), "%s %s", kind_names[kind], what);
	fade->start = now_msec();
	fade->alpha = kind == FADE_IN ? 0.0f : 1.0f;
	fade->destroy.notify = fade_handle_destroy;
	wl_signal_add(&tree->node.events.destroy, &fade->destroy);
	wl_list_insert(&server->fades, &fade->link);
	wlr_scene_node_for_each_buffer(&tree->node, set_opacity, &fade->alpha);
	if (!server->fade_timer) {
		server->fade_timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(server->wl_display), fade_tick, server);
	}
	wl_event_source_timer_update(server->fade_timer, FADE_STEP_MS);
	return fade;
}

/* a fade already running on TREE (the overlay reopening mid-fade) */
static struct fade *fade_of(struct akasha_server *server, struct wlr_scene_tree *tree) {
	struct fade *fade;
	wl_list_for_each(fade, &server->fades, link) {
		if (fade->tree == tree) {
			return fade;
		}
	}
	return NULL;
}

static bool fading(struct akasha_server *server) {
	return server->config.fade && !server->shutting_down;
}

/* FROM was shown where TO is now: TO fades in over FROM's last frame */
void fade_switch(struct akasha_server *server, struct akasha_view *from,
		struct akasha_view *to) {
	if (!fading(server) || !from || !to || from == to || !from->mapped || !to->mapped) {
		return;
	}
	struct fade *running = fade_of(server, to->scene_tree);
	if (running) {
		fade_end(running);
	}
	struct wlr_scene_tree *old = snapshot(from->scene_tree, false);
	if (!old) {
		return;
	}
	wlr_scene_node_place_below(&old->node, &to->scene_tree->node);
	if (fade_add(server, old, FADE_UNDER, from->name)) {
		fade_add(server, to->scene_tree, FADE_IN, to->name);
	}
}

/* TREE fades in; with SLIDE, that node comes in from (DX, DY) away */
void fade_in(struct akasha_server *server, struct wlr_scene_tree *tree, const char *what,
		struct wlr_scene_node *slide, int dx, int dy) {
	if (!fading(server)) {
		return;
	}
	struct fade *running = fade_of(server, tree);
	if (running) {
		fade_end(running);
	}
	fade_set_slide(fade_add(server, tree, FADE_IN, what), slide, dx, dy);
}

/* TREE is going away (a surface unmapping): its last frame fades out, and
 * moves (DX, DY) away as it does */
void fade_out(struct akasha_server *server, struct wlr_scene_tree *tree, const char *what,
		int dx, int dy) {
	if (!fading(server)) {
		return;
	}
	struct fade *running = fade_of(server, tree);
	uint64_t now = now_msec();
	uint64_t ms = server->config.fade_ms > 0 ? server->config.fade_ms : 1;
	/* how far it had come in: 1 when it was all in */
	uint64_t came = running ? now - running->start : ms;
	if (came > ms) {
		came = ms;
	}
	if (running) {
		fade_end(running); /* the snapshot is taken where it rests */
	}
	struct wlr_scene_tree *old = snapshot(tree, true);
	if (!old) {
		return;
	}
	wlr_scene_node_raise_to_top(&old->node);
	struct fade *fade = fade_add(server, old, FADE_OUT, what);
	if (fade) {
		/* closed while still fading in: go back out from where it was (the
		 * easing is symmetric, so that is as far into the fade out) */
		fade->start = now - (ms - came);
		float t = (float)(ms - came) / ms;
		fade->alpha = 1.0f - ease(t);
		wlr_scene_node_for_each_buffer(&old->node, set_opacity, &fade->alpha);
		fade_set_slide(fade, &old->node, dx, dy);
	}
}

static void count_buffer(struct wlr_scene_buffer *buffer, int sx, int sy, void *data) {
	(*(int *)data)++;
}

/* `akashactl fades`: what is fading now (kind, what, opacity, scene buffers, how
 * far it is slid), for tests */
void fade_list(struct akasha_server *server,
		void (*row)(void *data, const char *const *fields, size_t n), void *data) {
	struct fade *fade;
	wl_list_for_each_reverse(fade, &server->fades, link) {
		char alpha[16];
		snprintf(alpha, sizeof(alpha), "%.2f", fade->alpha);
		int n = 0;
		wlr_scene_node_for_each_buffer(&fade->tree->node, count_buffer, &n);
		char buffers[16];
		snprintf(buffers, sizeof(buffers), "%d", n);
		char offset[32];
		snprintf(offset, sizeof(offset), "%d,%d", fade->slide ? fade->slide->x - fade->rest_x : 0,
			fade->slide ? fade->slide->y - fade->rest_y : 0);
		const char *f[] = { fade->what, alpha, buffers, offset };
		row(data, f, LENGTH(f));
	}
}

/* fade off, or a reload: everything to its end state now */
void fade_stop(struct akasha_server *server) {
	struct fade *fade, *tmp;
	wl_list_for_each_safe(fade, tmp, &server->fades, link) {
		fade_end(fade);
	}
}

void fade_finish(struct akasha_server *server) {
	fade_stop(server);
	if (server->fade_timer) {
		wl_event_source_remove(server->fade_timer);
		server->fade_timer = NULL;
	}
}
