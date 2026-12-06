#include "../global.h"

// Hidden map of the UV Islands node: white inside the uv islands of the objects and tiles the layer covers, black elsewhere.
// R8 at the atlas size (layer size), so it is what a fill layer is evaluated over, one slot per udim tile like the Slot Texture atlas.
// Like Slot Texture it is composed for the layer about to be painted (uv_islands_prepare, before each fill layer paint), cached by the
// coverage it was composed for (key), and rebuilt from an update (never inside a draw) when the tile list, layout, size or meshes change.
// The Island ID map (R32 float, same size and key) is labelled and rasterised on the CPU when a node asks for it: an island is a set of
// triangles joined by shared vertex indices (seams duplicate vertices, so islands that only touch in uv are different islands), ids run over
// all paint objects and are the same for every layer, a texel holds uv_islands_id_value(n, count) (n = order of the island: object order, then discovery
// order), 0 where no island is. An image node that captures the node renders again: its shader text does not change with the mesh, so the versions are bumped.

#define UV_ISLANDS_CACHE 4 // Maps kept, the bound one is never dropped

typedef struct uv_islands_cached {
	u64            key; // Coverage the maps were composed for, 0 = unrestricted
	gpu_texture_t *map;
	gpu_texture_t *id;   // Island ID map, NULL until a node asks for it
	u64            used; // uv_islands_tick when last bound
} uv_islands_cached_t;

static uv_islands_cached_t uv_islands_cached[UV_ISLANDS_CACHE];
static i32                 uv_islands_count     = 0;
static gpu_texture_t      *uv_islands_bound     = NULL; // One of cached[], NULL until built
static gpu_texture_t      *uv_islands_bound_id  = NULL;
static u64                 uv_islands_key       = 0; // Coverage of the bound map
static u64                 uv_islands_sig       = 0;
static u64                 uv_islands_tick      = 0;
static bool                uv_islands_wanted    = false; // A UV Islands node was parsed
static bool                uv_islands_wanted_id = false; // Its Island ID output was parsed
static bool                uv_islands_pending   = false; // Map changed, fill layers and previews still show the old one

static u64 uv_islands_hash(u64 h, i32 v) {
	return (h ^ (u64)(u32)v) * 1099511628211ULL;
}

static u64 uv_islands_hash_ptr(u64 h, void *p) {
	u64 v = (u64)(uintptr_t)p;
	return uv_islands_hash(uv_islands_hash(h, (i32)(v & 0xffffffff)), (i32)(v >> 32));
}

// ---- UV island labelling (pure, host tested: host/uv_islands) ----

// Labels the triangles of one mesh: triangles that share a vertex index are one island. tri_label gets 0..count-1 in the order of the
// first triangle of each island, returns the island count (0 when the arrays are unusable).
static i32 uv_islands_label(const u32 *index, i32 tri_count, i32 vert_count, i32 *tri_label) {
	if (tri_count <= 0 || vert_count <= 0) {
		return 0;
	}
	i32 *parent = (i32 *)malloc(sizeof(i32) * vert_count);
	i32 *label  = (i32 *)malloc(sizeof(i32) * vert_count);
	if (parent == NULL || label == NULL) {
		free(parent);
		free(label);
		return 0;
	}
	for (i32 i = 0; i < vert_count; ++i) {
		parent[i] = i;
		label[i]  = -1;
	}
	for (i32 t = 0; t < tri_count; ++t) {
		i32 root[3];
		for (i32 k = 0; k < 3; ++k) {
			i32 v = (i32)index[t * 3 + k];
			v     = v < vert_count ? v : 0;
			while (parent[v] != v) {
				parent[v] = parent[parent[v]];
				v         = parent[v];
			}
			root[k] = v;
		}
		parent[root[1]] = root[0];
		parent[root[2]] = root[0];
	}
	i32 count = 0;
	for (i32 t = 0; t < tri_count; ++t) {
		i32 v = (i32)index[t * 3];
		v     = v < vert_count ? v : 0;
		while (parent[v] != v) {
			v = parent[v];
		}
		if (label[v] < 0) {
			label[v] = count++;
		}
		tri_label[t] = label[v];
	}
	free(parent);
	free(label);
	return count;
}

// Value of island number id (1 to count) of count in the Island ID map: id / count, so the first island is lowest, the last is 1.0 and the
// background is 0. Exact for count up to 2^20 (id = round(value * count)).
static f32 uv_islands_id_value(i32 id, i32 count) {
	return count > 0 ? (f32)((f64)id / (f64)count) : 0.0f;
}

// Fills the pixels whose centre is inside the triangle (corners in pixels, x y x y x y) with value, either winding
static void uv_islands_raster_tri(f32 *px, i32 w, i32 h, const f32 *c, f32 value) {
	f32 min_x = fminf(c[0], fminf(c[2], c[4]));
	f32 max_x = fmaxf(c[0], fmaxf(c[2], c[4]));
	f32 min_y = fminf(c[1], fminf(c[3], c[5]));
	f32 max_y = fmaxf(c[1], fmaxf(c[3], c[5]));
	i32 x0    = (i32)fmaxf(0.0f, floorf(min_x - 0.5f));
	i32 x1    = (i32)fminf((f32)w - 1.0f, ceilf(max_x - 0.5f));
	i32 y0    = (i32)fmaxf(0.0f, floorf(min_y - 0.5f));
	i32 y1    = (i32)fminf((f32)h - 1.0f, ceilf(max_y - 0.5f));
	f32 area  = (c[2] - c[0]) * (c[5] - c[1]) - (c[4] - c[0]) * (c[3] - c[1]);
	if (area == 0.0f) {
		return;
	}
	f32 sign = area > 0.0f ? 1.0f : -1.0f;
	for (i32 y = y0; y <= y1; ++y) {
		for (i32 x = x0; x <= x1; ++x) {
			f32 qx = x + 0.5f;
			f32 qy = y + 0.5f;
			f32 e0 = ((c[2] - c[0]) * (qy - c[1]) - (c[3] - c[1]) * (qx - c[0])) * sign;
			f32 e1 = ((c[4] - c[2]) * (qy - c[3]) - (c[5] - c[3]) * (qx - c[2])) * sign;
			f32 e2 = ((c[0] - c[4]) * (qy - c[5]) - (c[1] - c[5]) * (qx - c[4])) * sign;
			if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) {
				px[y * w + x] = value;
			}
		}
	}
}

// ---- end of the pure part ----

// A UV Islands node was parsed or bound, the map is kept up to date from now on
void uv_islands_want() {
	uv_islands_wanted = true;
}

// The Island ID output was parsed: the maps built so far have no id map, compose them again
void uv_islands_want_id() {
	uv_islands_wanted = true;
	if (!uv_islands_wanted_id) {
		uv_islands_wanted_id = true;
		uv_islands_sig       = 0;
	}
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

// Island ID map of the objects and tiles the layer covers (NULL layer: all). Labels every paint object so an island keeps its number in every
// layer: numbers run over the objects in project order, inside an object in the order the islands are found (first triangle).
static gpu_texture_t *uv_islands_new_id_map(slot_layer_t *l) {
	i32   w       = config_get_texture_res_x();
	i32   h       = config_get_texture_res_y();
	i32   objects = g_project->_->paint_objects->length;
	i32  *counts  = (i32 *)calloc(objects > 0 ? objects : 1, sizeof(i32));
	i32 **labels  = (i32 **)calloc(objects > 0 ? objects : 1, sizeof(i32 *));
	i32   total   = 0;
	for (i32 i = 0; i < objects; ++i) {
		mesh_object_t  *o   = g_project->_->paint_objects->buffer[i];
		vertex_array_t *tex = o->data != NULL ? mesh_data_get_vertex_array(o->data, "tex") : NULL;
		if (tex == NULL || o->data->index_array == NULL) {
			continue;
		}
		i32 tri_count = o->data->index_array->length / 3;
		labels[i]     = (i32 *)malloc(sizeof(i32) * (tri_count > 0 ? tri_count : 1));
		counts[i]     = labels[i] != NULL ? uv_islands_label((const u32 *)o->data->index_array->buffer, tri_count, tex->values->length / 2, labels[i]) : 0;
		total += counts[i];
	}
	buffer_t *bytes = buffer_create(w * h * 4);
	f32      *px    = (f32 *)bytes->buffer;
	memset(bytes->buffer, 0, (size_t)w * h * 4);
	i32 stride = util_udim_stride();
	i32 base   = 0;
	for (i32 i = 0; i < objects; ++i) {
		mesh_object_t *o       = g_project->_->paint_objects->buffer[i];
		bool           covered = counts[i] > 0 && (l == NULL || layer_covers_object(l, o));
		for (i32 t = 0; covered && t < o->data->index_array->length / 3; ++t) {
			vertex_array_t *tex   = mesh_data_get_vertex_array(o->data, "tex");
			i32             verts = tex->values->length / 2;
			f32             c[6];
			f32             mu = 0.0f;
			f32             mv = 0.0f;
			for (i32 k = 0; k < 3; ++k) {
				i32 v        = (i32)o->data->index_array->buffer[t * 3 + k];
				v            = v < verts ? v : 0;
				f32 u        = tex->values->buffer[v * 2] / 32767.0f;
				f32 y        = tex->values->buffer[v * 2 + 1] / 32767.0f;
				c[k * 2]     = u * w;
				c[k * 2 + 1] = y * h;
				mu += u / 3.0f;
				mv += y / 3.0f;
			}
			i32 cx   = (i32)fminf(fmaxf(floorf(mu * stride), 0.0f), (f32)stride - 1.0f);
			i32 cy   = (i32)fminf(fmaxf(floorf(mv * stride), 0.0f), (f32)stride - 1.0f);
			i32 slot = cy * stride + cx;
			if (slot < util_udim_count() && (l == NULL || layer_covers_tile(l, util_udim_tile(slot)))) {
				uv_islands_raster_tri(px, w, h, c, uv_islands_id_value(base + labels[i][t] + 1, total));
			}
		}
		base += counts[i];
		free(labels[i]);
	}
	free(labels);
	free(counts);
	gpu_texture_t *map = gpu_create_texture_from_bytes_raw(bytes, w, h, GPU_TEXTURE_FORMAT_R32);
	array_free(bytes);
	free(bytes);
	return map;
}

static void uv_islands_free(uv_islands_cached_t *c) {
	gpu_delete_texture(c->map);
	if (c->id != NULL) {
		gpu_delete_texture(c->id);
	}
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
	uv_islands_free(&uv_islands_cached[victim]);
	uv_islands_cached[victim] = uv_islands_cached[--uv_islands_count];
	return true;
}

static void uv_islands_bind_entry(uv_islands_cached_t *c, u64 key) {
	c->used             = ++uv_islands_tick;
	uv_islands_bound    = c->map;
	uv_islands_bound_id = c->id;
	uv_islands_key      = key;
}

// Binds the maps composed for the coverage of l: the cached ones, else new ones that are composed now. Not inside a draw.
static void uv_islands_bind(slot_layer_t *l, u64 key) {
	for (i32 i = 0; i < uv_islands_count; ++i) {
		if (uv_islands_cached[i].key == key) {
			uv_islands_bind_entry(&uv_islands_cached[i], key);
			return;
		}
	}
	while (uv_islands_count >= UV_ISLANDS_CACHE && uv_islands_evict()) {
	}
	gpu_texture_t *map = uv_islands_new_map();
	layers_islands_draw(l, map);
	uv_islands_cached[uv_islands_count++] = (uv_islands_cached_t){key, map, uv_islands_wanted_id ? uv_islands_new_id_map(l) : NULL, 0};
	uv_islands_bind_entry(&uv_islands_cached[uv_islands_count - 1], key);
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

// Per frame from base_update: recomposes the maps when the layout or meshes changed, then refreshes the layers and previews once.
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
				uv_islands_free(&uv_islands_cached[i]);
			}
			else if (uv_islands_cached[i].id != NULL) {
				gpu_delete_texture(uv_islands_cached[i].id);
			}
		}
		uv_islands_count    = 0;
		uv_islands_bound    = NULL;
		uv_islands_bound_id = NULL;
		u64 key             = uv_islands_key_of(g_context->layer);
		if (keep == NULL) {
			uv_islands_bind(g_context->layer, key);
		}
		else {
			layers_islands_draw(g_context->layer, keep);
			uv_islands_cached[uv_islands_count++] = (uv_islands_cached_t){key, keep, uv_islands_wanted_id ? uv_islands_new_id_map(g_context->layer) : NULL, 0};
			uv_islands_bind_entry(&uv_islands_cached[uv_islands_count - 1], key);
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

// Texture bound to _texuvislandid: the Island ID map, black until it is built
gpu_texture_t *uv_islands_resolve_id() {
	if (uv_islands_bound_id != NULL) {
		return uv_islands_bound_id;
	}
	render_target_t *rt = any_map_get(render_path_render_targets, "empty_black");
	return rt->_image;
}
