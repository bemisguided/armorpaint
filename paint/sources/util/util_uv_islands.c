#include "../global.h"

// Hidden map of the UV Islands node: white inside the uv islands of the objects and tiles the layer covers, black elsewhere.
// R8 at the atlas size (layer size), so it is what a fill layer is evaluated over, one slot per udim tile like the Slot Texture atlas.
// Like Slot Texture it is composed for the layer about to be painted (uv_islands_prepare, before each fill layer paint), cached by the
// coverage it was composed for (key), and rebuilt from an update (never inside a draw) when the tile list, layout, size or meshes change.
// An image node that captures the node renders again: its shader text does not change with the mesh, so the versions are bumped.

#define UV_ISLANDS_CACHE 4 // Maps kept, the bound one is never dropped

typedef struct uv_islands_cached {
	u64            key; // Coverage the map was composed for, 0 = unrestricted
	gpu_texture_t *map;
	u64            used; // uv_islands_tick when last bound
} uv_islands_cached_t;

static uv_islands_cached_t uv_islands_cached[UV_ISLANDS_CACHE];
static i32                 uv_islands_count   = 0;
static gpu_texture_t      *uv_islands_bound   = NULL; // One of cached[], NULL until built
static u64                 uv_islands_key     = 0;    // Coverage of the bound map
static u64                 uv_islands_sig     = 0;
static u64                 uv_islands_tick    = 0;
static bool                uv_islands_wanted  = false; // A UV Islands node was parsed
static bool                uv_islands_pending = false; // Map changed, fill layers and previews still show the old one

static u64 uv_islands_hash(u64 h, i32 v) {
	return (h ^ (u64)(u32)v) * 1099511628211ULL;
}

static u64 uv_islands_hash_ptr(u64 h, void *p) {
	u64 v = (u64)(uintptr_t)p;
	return uv_islands_hash(uv_islands_hash(h, (i32)(v & 0xffffffff)), (i32)(v >> 32));
}

// A UV Islands node was parsed or bound, the map is kept up to date from now on
void uv_islands_want() {
	uv_islands_wanted = true;
}

// Everything that decides the content of a map apart from the layer coverage
static u64 uv_islands_signature() {
	u64 h     = 14695981039346656037ULL;
	i32 count = util_udim_count();
	h         = uv_islands_hash(h, count);
	for (i32 s = 0; s < count; ++s) {
		h = uv_islands_hash(h, util_udim_tile(s));
	}
	h = uv_islands_hash(h, config_get_texture_res_x());
	h = uv_islands_hash(h, config_get_texture_res_y());
	h = uv_islands_hash(h, util_udim_stride());
	h = uv_islands_hash(h, util_udim_tile_res_x());
	h = uv_islands_hash(h, util_udim_tile_res_y());
	h = uv_islands_hash(h, util_mesh_version);
	for (i32 i = 0; i < g_project->_->paint_objects->length; ++i) {
		mesh_object_t *o = g_project->_->paint_objects->buffer[i];
		h                = uv_islands_hash(h, o->paint_id);
		h                = uv_islands_hash_ptr(h, o->data != NULL ? (void *)o->data->_->vertex_buffer : NULL);
		h                = uv_islands_hash_ptr(h, o->data != NULL ? (void *)o->data->_->index_buffer : NULL);
	}
	return h != 0 ? h : 1;
}

// Key of the objects and tiles a layer covers: 0 for a layer without restriction
static u64 uv_islands_key_of(slot_layer_t *l) {
	if (l == NULL || !layer_is_restricted(l)) {
		return 0;
	}
	u64 h = 14695981039346656037ULL;
	for (i32 i = 0; i < g_project->_->paint_objects->length; ++i) {
		mesh_object_t *o = g_project->_->paint_objects->buffer[i];
		h                = uv_islands_hash(h, layer_covers_object(l, o) ? o->paint_id : -1);
	}
	for (i32 s = 0; s < util_udim_count(); ++s) {
		h = uv_islands_hash(h, layer_covers_tile(l, util_udim_tile(s)) ? 1 : 0);
	}
	return h != 0 ? h : 1;
}

static gpu_texture_t *uv_islands_new_map() {
	return gpu_create_render_target(config_get_texture_res_x(), config_get_texture_res_y(), GPU_TEXTURE_FORMAT_R8);
}

// Drops the least recently used map that is not bound, false when there is none
static bool uv_islands_evict() {
	i32 victim = -1;
	for (i32 i = 0; i < uv_islands_count; ++i) {
		if (uv_islands_cached[i].map != uv_islands_bound && (victim < 0 || uv_islands_cached[i].used < uv_islands_cached[victim].used)) {
			victim = i;
		}
	}
	if (victim < 0) {
		return false;
	}
	gpu_delete_texture(uv_islands_cached[victim].map);
	uv_islands_cached[victim] = uv_islands_cached[--uv_islands_count];
	return true;
}

// Binds the map composed for the coverage of l: the cached one, else a new one that is composed now. Not inside a draw.
static void uv_islands_bind(slot_layer_t *l, u64 key) {
	for (i32 i = 0; i < uv_islands_count; ++i) {
		if (uv_islands_cached[i].key == key) {
			uv_islands_cached[i].used = ++uv_islands_tick;
			uv_islands_bound          = uv_islands_cached[i].map;
			uv_islands_key            = key;
			return;
		}
	}
	while (uv_islands_count >= UV_ISLANDS_CACHE && uv_islands_evict()) {
	}
	gpu_texture_t *map = uv_islands_new_map();
	layers_islands_draw(l, map);
	uv_islands_cached[uv_islands_count++] = (uv_islands_cached_t){key, map, ++uv_islands_tick};
	uv_islands_bound                      = map;
	uv_islands_key                        = key;
}

// Composes the map of the layer about to be painted. Not inside a draw.
void uv_islands_prepare(slot_layer_t *l) {
	if (!uv_islands_wanted || gpu_in_use || _draw_current != NULL) {
		return;
	}
	u64 key = uv_islands_key_of(l);
	if (uv_islands_bound == NULL || uv_islands_key != key) {
		uv_islands_bind(l, key);
	}
}

static void uv_islands_invalidate() {
	util_version_assets_bump(); // Captures of the node render again, their shader text is the same
	util_version_graph_bump(NULL);
	make_material_parse_paint_material(true);
	if (layers_is_fill_material()) {
		layers_update_fill_layers();
	}
	if (layers_is_path_material()) {
		layers_update_path_layers();
	}
	util_render_make_material_preview();
	ui_dock_redraw(TAB_AREA_SIDEBAR1);
}

// Per frame from base_update: recomposes the map when the layout or meshes changed, then refreshes the layers and previews once.
// One check when no UV Islands node was ever parsed.
void uv_islands_update() {
	if (!uv_islands_wanted || gpu_in_use || _draw_current != NULL) {
		return;
	}
	u64 sig = uv_islands_signature();
	if (sig != uv_islands_sig) {
		uv_islands_sig = sig;
		// The bound map is composed again in place (the GPU may still read it), the others are stale
		gpu_texture_t *keep = uv_islands_bound;
		if (keep != NULL && (keep->width != config_get_texture_res_x() || keep->height != config_get_texture_res_y())) {
			keep = NULL;
		}
		for (i32 i = 0; i < uv_islands_count; ++i) {
			if (uv_islands_cached[i].map != keep) {
				gpu_delete_texture(uv_islands_cached[i].map);
			}
		}
		uv_islands_count = 0;
		uv_islands_bound = NULL;
		u64 key          = uv_islands_key_of(g_context->layer);
		if (keep == NULL) {
			uv_islands_bind(g_context->layer, key);
		}
		else {
			layers_islands_draw(g_context->layer, keep);
			uv_islands_cached[uv_islands_count++] = (uv_islands_cached_t){key, keep, ++uv_islands_tick};
			uv_islands_bound                      = keep;
			uv_islands_key                        = key;
		}
		uv_islands_pending = true;
	}
	if (uv_islands_pending && !bake_texture_node_baking && !render_path_paint_baking) {
		uv_islands_pending = false;
		uv_islands_invalidate();
	}
}

// Texture bound to _texuvislands: the map, black until it is built
gpu_texture_t *uv_islands_resolve() {
	if (uv_islands_bound != NULL) {
		return uv_islands_bound;
	}
	render_target_t *rt = any_map_get(render_path_render_targets, "empty_black");
	return rt->_image;
}
