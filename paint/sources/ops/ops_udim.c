
#include "../global.h"

// Project tile list (g_project->_->udim_tiles): sorted, distinct, never empty, {1001} by default.
// Slots are the positions in the list, the atlas has stride x stride slots (see ops_udim_stride).
// The configured project resolution (base_res_x/y) is per tile, layers and targets use the atlas size config_get_texture_res_x/y.

// Side of the atlas of a project with several tiles, the per tile resolution is lowered to fit. One tile keeps the configured size.
#define OPS_UDIM_MAX_SIDE 8192

#define OPS_UDIM_FIRST_TILE 1001
#define OPS_UDIM_LAST_TILE  2000

int ops_udim_compare_i32(const void *a, const void *b) {
	i32 x = *(i32 *)a;
	i32 y = *(i32 *)b;
	return (x > y) - (x < y);
}

i32 ops_udim_count() {
	i32_array_t *t = g_project->_->udim_tiles;
	return t != NULL && t->length > 0 ? t->length : 1;
}

i32 ops_udim_tile(i32 slot) {
	i32_array_t *t = g_project->_->udim_tiles;
	if (t == NULL || t->length == 0) {
		return slot == 0 ? 1001 : -1;
	}
	return slot >= 0 && slot < t->length ? t->buffer[slot] : -1;
}

i32 ops_udim_slot(i32 tile) {
	i32_array_t *t = g_project->_->udim_tiles;
	if (t == NULL || t->length == 0) {
		return tile == 1001 ? 0 : -1;
	}
	return i32_array_index_of(t, tile);
}

// Smallest s with s * s >= count
i32 ops_udim_stride() {
	i32 count = ops_udim_count();
	i32 s     = 1;
	while (s * s < count) {
		++s;
	}
	return s;
}

bool ops_udim_active() {
	return ops_udim_count() > 1 || ops_udim_tile(0) != 1001;
}

// A requested per tile side, lowered when the atlas (side x stride) would pass max_side
i32 ops_udim_tile_side(i32 res, i32 max_side) {
	i32 max = max_side / ops_udim_stride();
	return res < max ? res : max;
}

// Per tile resolution, the configured one unless the atlas of several tiles would pass the max side
static i32 _ops_udim_fit(i32 res) {
	return ops_udim_count() < 2 ? res : ops_udim_tile_side(res, OPS_UDIM_MAX_SIDE);
}

i32 ops_udim_tile_res_x() {
	return _ops_udim_fit(config_get_tile_res_x());
}

i32 ops_udim_tile_res_y() {
	return _ops_udim_fit(config_get_tile_res_y());
}

// The per tile resolution was lowered to fit the atlas
bool ops_udim_clamped() {
	return ops_udim_tile_res_x() < config_get_tile_res_x() || ops_udim_tile_res_y() < config_get_tile_res_y();
}

// Bytes of the layer textures (3 per layer) at the atlas size
f64 ops_udim_memory_estimate() {
	i32 layers = g_project->_->layers != NULL && g_project->_->layers->length > 0 ? g_project->_->layers->length : 1;
	i32 bytes  = base_bits == TEXTURE_BITS_BITS8 ? 4 : base_bits == TEXTURE_BITS_BITS16 ? 8 : 16;
	return (f64)layers * 3.0 * (f64)config_get_texture_res_x() * (f64)config_get_texture_res_y() * (f64)bytes;
}

// Sets the project tile list (copied, sorted, distinct, ids outside 1001..2000 dropped, NULL or empty gives {1001}), the layout is not changed
void ops_udim_set_tiles(i32_array_t *ids) {
	i32_array_t *t = i32_array_create(0);
	for (i32 i = 0; ids != NULL && i < ids->length; ++i) {
		i32 id = ids->buffer[i];
		if (id >= OPS_UDIM_FIRST_TILE && id <= OPS_UDIM_LAST_TILE && i32_array_index_of(t, id) < 0) {
			i32_array_push(t, ids->buffer[i]);
		}
	}
	if (t->length == 0) {
		i32_array_push(t, 1001);
	}
	i32_array_sort(t, ops_udim_compare_i32);
	array_delete(g_project->_->udim_tiles);
	g_project->_->udim_tiles = t;
}

// Atlas layout of the mesh uvs. The "tex" vertex array (what the gpu and every cpu reader uses) is in atlas space:
// (slot xy + local) / stride in the short encoding, the slot being the position of the tile in the project list.
// md->_->udim_tex keeps the tile-local uvs and md->_->udim_tile the tile index (id - 1001), files store those.
// A project with the single tile 1001 has tex == local and no tile data, nothing here runs for it.
// Meshes made by tools that do not carry the tile data get it back from the atlas uvs (ops_udim_ensure).

// Kept strictly inside the cell, so floor(uv * stride) in shaders and _ops_udim_cell give the cell back even on tile borders
static i16 _ops_udim_to_atlas(i16 local, i32 cell, i32 stride) {
	f32 step = 32767.0f / stride;
	f32 v    = local / (f32)stride + cell * step;
	f32 lo   = ceilf(cell * step);
	f32 hi   = cell >= stride - 1 ? 32767.0f : ceilf((cell + 1) * step) - 1.0f;
	v        = v < lo ? lo : v > hi ? hi : v;
	return (i16)(v + 0.5f > hi ? hi : v + 0.5f);
}

static i16 _ops_udim_from_atlas(i16 atlas, i32 cell, i32 stride) {
	f32 local = (atlas - cell * (32767.0f / stride)) * stride;
	return local < 0.0f ? 0 : local > 32767.0f ? 32767 : (i16)(local + 0.5f);
}

// Atlas cell (column or row) of an atlas uv coordinate
static i32 _ops_udim_cell(f32 atlas, i32 stride) {
	i32 c = (i32)(atlas * stride / 32767.0f);
	return c < 0 ? 0 : c >= stride ? stride - 1 : c;
}

// tex from udim_tex and udim_tile in the current layout, the gpu buffer is left as it is
static void _ops_udim_layout_tex(mesh_data_t *md) {
	vertex_array_t *va     = mesh_data_get_vertex_array(md, "tex");
	i32             stride = ops_udim_stride();
	i32             n      = md->_->udim_tile->length;
	for (i32 i = 0; i < n; ++i) {
		i32 slot                      = ops_udim_slot(1001 + md->_->udim_tile->buffer[i]);
		slot                          = slot < 0 ? 0 : slot; // Tile missing from the list
		va->values->buffer[i * 2]     = _ops_udim_to_atlas(md->_->udim_tex->buffer[i * 2], slot % stride, stride);
		va->values->buffer[i * 2 + 1] = _ops_udim_to_atlas(md->_->udim_tex->buffer[i * 2 + 1], slot / stride, stride);
	}
}

void ops_udim_apply_layout(mesh_data_t *md) {
	if (!ops_udim_has_tiles(md)) {
		return;
	}
	_ops_udim_layout_tex(md);
	if (md->_->vertex_buffer != NULL) {
		mesh_data_build_vertices(md->_->vertex_buffer, md->vertex_arrays);
	}
	ops_mesh_changed();
}

// Tile data from the atlas uvs in the current layout. A triangle takes the slot under its uv centroid, its vertices that slot.
// A vertex shared by triangles of different slots (or used by none) takes the slot under its own uv instead (quantised).
static void _ops_udim_derive(mesh_data_t *md) {
	ops_udim_clear(md);
	vertex_array_t *va = mesh_data_get_vertex_array(md, "tex");
	if (va == NULL) {
		return;
	}
	i16_array_t *uv     = va->values;
	i32          n      = uv->length / 2;
	i32          stride = ops_udim_stride();
	i32         *slots  = malloc((n > 0 ? n : 1) * sizeof(i32));
	for (i32 i = 0; i < n; ++i) {
		slots[i] = -1;
	}
	u32_array_t *ind = md->index_array;
	for (i32 t = 0; ind != NULL && t + 2 < ind->length; t += 3) {
		u32 a = ind->buffer[t];
		u32 b = ind->buffer[t + 1];
		u32 c = ind->buffer[t + 2];
		if (a >= (u32)n || b >= (u32)n || c >= (u32)n) {
			continue;
		}
		f32 cu   = (uv->buffer[a * 2] + uv->buffer[b * 2] + uv->buffer[c * 2]) / 3.0f;
		f32 cv   = (uv->buffer[a * 2 + 1] + uv->buffer[b * 2 + 1] + uv->buffer[c * 2 + 1]) / 3.0f;
		i32 slot = _ops_udim_cell(cu, stride) + _ops_udim_cell(cv, stride) * stride;
		for (i32 k = 0; k < 3; ++k) {
			u32 v    = ind->buffer[t + k];
			slots[v] = slots[v] == -1 || slots[v] == slot ? slot : -2;
		}
	}
	i16_array_t *tex  = i16_array_create(n * 2);
	i16_array_t *tile = i16_array_create(n);
	for (i32 i = 0; i < n; ++i) {
		i32 slot = slots[i];
		if (slot < 0) {
			slot = _ops_udim_cell(uv->buffer[i * 2], stride) + _ops_udim_cell(uv->buffer[i * 2 + 1], stride) * stride;
		}
		i32 id                 = ops_udim_tile(slot);
		id                     = id < 0 ? ops_udim_tile(0) : id; // Empty atlas cell
		tex->buffer[i * 2]     = _ops_udim_from_atlas(uv->buffer[i * 2], slot % stride, stride);
		tex->buffer[i * 2 + 1] = _ops_udim_from_atlas(uv->buffer[i * 2 + 1], slot / stride, stride);
		tile->buffer[i]        = id - 1001;
	}
	free(slots);
	md->_->udim_tex  = tex;
	md->_->udim_tile = tile;
}

// Tile data for a mesh built without it (mesh tools, mesh nodes, sculpt), call before reading udim_tex or udim_tile
void ops_udim_ensure(mesh_data_t *md) {
	if (md != NULL && ops_udim_active() && !ops_udim_has_tiles(md)) {
		_ops_udim_derive(md);
	}
}

// A mesh with no tile data is in 1001, tex must still be tile-local
void ops_udim_set_default(mesh_data_t *md) {
	vertex_array_t *va = mesh_data_get_vertex_array(md, "tex");
	if (va == NULL || ops_udim_has_tiles(md)) {
		return;
	}
	i16_array_t *tile = i16_array_create(va->values->length / 2);
	for (i32 i = 0; i < (i32)tile->length; ++i) {
		tile->buffer[i] = 0; // Every vertex in 1001
	}
	ops_udim_set(md, tile);
}

// Same vertices in the same order (data duplicate, sculpt repack)
void ops_udim_copy(mesh_data_t *dst, mesh_data_t *src) {
	ops_udim_clear(dst);
	vertex_array_t *va = mesh_data_get_vertex_array(dst, "tex");
	if (ops_udim_has_tiles(src) && va != NULL && va->values->length == src->_->udim_tex->length) {
		dst->_->udim_tex  = i16_array_create_from_array(src->_->udim_tex);
		dst->_->udim_tile = i16_array_create_from_array(src->_->udim_tile);
	}
}

// dst holds the vertices of objects one after the other (join), tex copied as is
void ops_udim_concat(mesh_data_t *dst, mesh_object_t_array_t *objects) {
	ops_udim_clear(dst);
	i32 n = 0;
	for (i32 i = 0; i < objects->length; ++i) {
		mesh_data_t *md = objects->buffer[i]->data;
		ops_udim_ensure(md);
		if (!ops_udim_has_tiles(md)) {
			return; // Single tile 1001 project, or derived later
		}
		n += md->_->udim_tile->length;
	}
	vertex_array_t *va = mesh_data_get_vertex_array(dst, "tex");
	if (va == NULL || va->values->length != n * 2) {
		return;
	}
	i16_array_t *tex  = i16_array_create(n * 2);
	i16_array_t *tile = i16_array_create(n);
	i32          off  = 0;
	for (i32 i = 0; i < objects->length; ++i) {
		mesh_data_t *md = objects->buffer[i]->data;
		i32          m  = md->_->udim_tile->length;
		memcpy(tex->buffer + off * 2, md->_->udim_tex->buffer, m * 2 * sizeof(i16));
		memcpy(tile->buffer + off, md->_->udim_tile->buffer, m * sizeof(i16));
		off += m;
	}
	dst->_->udim_tex  = tex;
	dst->_->udim_tile = tile;
}

// Uv unwrap wrote new 0..1 uvs into tex: in a udim project they go to tile 1001, call before the mesh is built
static bool ops_udim_unwrap_missing = false;

void ops_udim_unwrapped(mesh_data_t *md) {
	ops_udim_clear(md);
	if (!ops_udim_active()) {
		return;
	}
	ops_udim_set_default(md);
	if (!ops_udim_has_tiles(md)) {
		return;
	}
	if (ops_udim_slot(1001) >= 0) {
		_ops_udim_layout_tex(md);
	}
	else {
		ops_udim_unwrap_missing = true;
	}
}

// After the unwrapped meshes are built, adds 1001 to the list when it was missing
void ops_udim_unwrap_done() {
	if (ops_udim_unwrap_missing) {
		ops_udim_unwrap_missing = false;
		i32_array_t *ids         = i32_array_create(0);
		i32_array_push(ids, 1001);
		ops_udim_tiles_add(ids);
		array_delete(ids);
	}
}

// Mesh datas laid out in the atlas: paint objects and the original meshes mesh nodes keep, caller frees
static any_array_t *_ops_udim_meshes() {
	any_array_t *ar = nodes_mesh_held_inputs();
	for (i32 i = 0; i < g_project->_->paint_objects->length; ++i) {
		mesh_data_t *md = g_project->_->paint_objects->buffer[i]->data;
		if (md != NULL && array_index_of(ar, md) < 0) {
			any_array_push(ar, md);
		}
	}
	return ar;
}

bool ops_udim_tile_used(i32 tile) {
	any_array_t *mds  = _ops_udim_meshes();
	bool         used = false;
	for (i32 i = 0; i < mds->length && !used; ++i) {
		mesh_data_t *md = mds->buffer[i];
		ops_udim_ensure(md);
		if (!ops_udim_has_tiles(md)) {
			used = tile == 1001; // Single tile 1001 project
			continue;
		}
		for (i32 j = 0; j < md->_->udim_tile->length && !used; ++j) {
			used = md->_->udim_tile->buffer[j] + 1001 == tile;
		}
	}
	array_delete(mds);
	return used;
}

// Adds tiles to the project list (union, the list never shrinks here), the layout changes when the list does
void ops_udim_tiles_add(i32_array_t *ids) {
	i32_array_t *tiles = i32_array_create(0);
	for (i32 i = 0; i < ops_udim_count(); ++i) {
		i32_array_push(tiles, ops_udim_tile(i));
	}
	for (i32 i = 0; ids != NULL && i < ids->length; ++i) {
		if (ids->buffer[i] > 1000 && i32_array_index_of(tiles, ids->buffer[i]) < 0) {
			i32_array_push(tiles, ids->buffer[i]);
		}
	}
	if (tiles->length != ops_udim_count()) {
		ops_udim_relayout(tiles);
	}
	array_delete(tiles);
}

// Removes an unused tile from the project list (Meshes tab), its pixels are dropped
void ops_udim_tile_remove(i32 tile) {
	if (ops_udim_count() < 2 || ops_udim_slot(tile) < 0 || ops_udim_tile_used(tile)) {
		return;
	}
	i32_array_t *tiles = i32_array_create(0);
	for (i32 i = 0; i < ops_udim_count(); ++i) {
		if (ops_udim_tile(i) != tile) {
			i32_array_push(tiles, ops_udim_tile(i));
		}
	}
	ops_udim_relayout(tiles);
	array_delete(tiles);
}

// Console message when the tile resolution was lowered to keep the atlas within the max side
void ops_udim_warn_clamped() {
	if (ops_udim_count() < 2 || !ops_udim_clamped()) {
		return;
	}
	any_map_t *vars = any_map_create();
	any_map_set(vars, "tiles", i32_to_string(ops_udim_count()));
	any_map_set(vars, "res", i32_to_string(ops_udim_tile_res_x()));
	any_map_set(vars, "atlas", i32_to_string(config_get_texture_res_x()));
	console_info(vtr("UDIM atlas too large: {tiles} tiles use {res} px per tile ({atlas} px atlas)", vars));
	map_free(vars);
}

static void _ops_udim_update_fill_layers(void *_) {
	layers_update_fill_layers();
}

// Mesh uvs, merged mesh, uv maps and materials follow a changed layout
static void _ops_udim_layout_changed(any_array_t *mds) {
	for (i32 i = 0; i < mds->length; ++i) {
		ops_udim_apply_layout(mds->buffer[i]);
	}
	ops_mesh_changed();
	if (g_context->merged_object != NULL) {
		ops_mesh_remove_merged();
	}
	if (g_context->layer != NULL) {
		layers_update_paint_set(); // Merges the painted objects again
	}
	else if (g_project->_->paint_objects->length > 1) {
		ops_mesh_merge(NULL);
	}
	ops_uv_uvmap_cached       = false;
	ops_uv_trianglemap_cached = false;
	ops_uv_seammap_cached     = false;
	ops_uv_dilatemap_cached   = false;
	render_path_raytrace_ready = false;
	nodes_mesh_request_refresh();
	make_material_parse_paint_material(false); // Materials repeat per tile only with more than one slot
	make_material_parse_mesh_material();
	g_context->ddirty = 2;
}

// Sets the project tile list to tiles and moves meshes and layer textures to the new layout.
// Tiles in both lists keep their pixels, new tiles start empty, removed tiles are dropped. Undo history is cleared.
void ops_udim_relayout(i32_array_t *tiles) {
	// Tile data of every mesh, read under the old layout
	any_array_t *mds = _ops_udim_meshes();
	for (i32 i = 0; i < mds->length; ++i) {
		if (!ops_udim_has_tiles(mds->buffer[i])) {
			_ops_udim_derive(mds->buffer[i]);
		}
	}
	i32_array_t *old_tiles  = i32_array_create(0);
	i32          old_stride = ops_udim_stride();
	for (i32 i = 0; i < ops_udim_count(); ++i) {
		i32_array_push(old_tiles, ops_udim_tile(i));
	}
	ops_udim_set_tiles(tiles);

	gpu_texture_t *current = _draw_current;
	bool           in_use  = gpu_in_use;
	if (in_use) {
		draw_end();
	}
	layers_udim_relayout(old_tiles, old_stride);
	if (in_use) {
		draw_begin(current, false, 0);
	}

	_ops_udim_layout_changed(mds);
	if (!ops_udim_active()) {
		// Back to the single tile 1001, tex is local again and the tile data is dropped
		for (i32 i = 0; i < mds->length; ++i) {
			ops_udim_clear(mds->buffer[i]);
		}
	}
	array_delete(mds);
	array_delete(old_tiles);

	history_reset();
	sys_notify_on_next_frame(&_ops_udim_update_fill_layers, NULL);
	console_info(tr("Tile layout changed, undo history was cleared"));
	ops_udim_warn_clamped();
}

// Meshes just imported (tex tile-local, tile data or none for all in 1001) join the project layout.
// fresh: the import replaced the project and cleared its layers, the list becomes exactly the imported tiles.
void ops_udim_import_meshes(any_array_t *mds, bool fresh) {
	i32_array_t *ids = i32_array_create(0);
	for (i32 i = 0; i < mds->length; ++i) {
		mesh_data_t *md = mds->buffer[i];
		if (!ops_udim_has_tiles(md)) {
			if (i32_array_index_of(ids, 1001) < 0) {
				i32_array_push(ids, 1001);
			}
			continue;
		}
		for (i32 j = 0; j < md->_->udim_tile->length; ++j) {
			i32 id = md->_->udim_tile->buffer[j] + 1001;
			if (i32_array_index_of(ids, id) < 0) {
				i32_array_push(ids, id);
			}
		}
	}

	// The list the import leads to, meshes without tiles need tile data unless it is the single tile 1001
	bool active = false;
	if (fresh) {
		active = ids->length > 1 || (ids->length == 1 && ids->buffer[0] != 1001);
	}
	else {
		active = ops_udim_active();
		for (i32 i = 0; i < ids->length && !active; ++i) {
			active = ids->buffer[i] != 1001;
		}
	}
	if (active) {
		for (i32 i = 0; i < mds->length; ++i) {
			ops_udim_set_default(mds->buffer[i]);
		}
	}

	if (fresh) {
		ops_udim_set_tiles(ids);
		if (ops_udim_count() > 1) {
			base_res = TEXTURE_RES_RES2048; // New udim projects default to 2k per tile
			config_set_texture_res(TEXTURE_RES_RES2048);
		}
		// The layers were just cleared to a single color, resizing them loses nothing
		slot_layer_t *l0 = g_project->_->layers->length > 0 ? g_project->_->layers->buffer[0] : NULL;
		if (l0 != NULL && l0->texpaint != NULL && (l0->texpaint->width != config_get_texture_res_x() || l0->texpaint->height != config_get_texture_res_y())) {
			gpu_texture_t *current = _draw_current;
			bool           in_use  = gpu_in_use;
			if (in_use) {
				draw_end();
			}
			layers_resize();
			if (in_use) {
				draw_begin(current, false, 0);
			}
		}
		for (i32 i = 0; i < mds->length; ++i) {
			ops_udim_apply_layout(mds->buffer[i]);
		}
		ops_udim_warn_clamped();
	}
	else {
		i32 count = ops_udim_count();
		ops_udim_tiles_add(ids);
		if (ops_udim_count() == count) {
			for (i32 i = 0; i < mds->length; ++i) { // Relayout lays out every mesh
				ops_udim_apply_layout(mds->buffer[i]);
			}
		}
	}
	array_delete(ids);
}

// Load: meshes have their saved tile data and tile-local tex, the list is already the saved one
void ops_udim_apply_layout_loaded() {
	if (!ops_udim_active()) {
		return;
	}
	mesh_object_t_array_t *objects = ops_mesh_get_unique_data();
	for (i32 i = 0; i < objects->length; ++i) {
		ops_udim_set_default(objects->buffer[i]->data); // Saved without tiles, in 1001
		ops_udim_apply_layout(objects->buffer[i]->data);
	}
	array_delete(objects);
}

// Tile extraction at import (obj, fbx). A triangle takes the tile under its uv centroid (u in 0..10, v >= 0, outside clamps),
// its corners get uvs local to that tile. Corners outside the tile (by more than OPS_UDIM_EPS) cross a tile border and are clamped.
// Uvs are per corner and vertices are not shared yet, so a vertex on a tile border becomes one vertex per tile.

#define OPS_UDIM_EPS 1e-4f

static i32  ops_udim_scan_first     = -1;
static bool ops_udim_scan_multi     = false;
static i32  ops_udim_scan_straddles = 0;

static void _ops_udim_triangle_tile(f32 *uv, i32 *tu, i32 *tv) {
	f32 cu = (uv[0] + uv[2] + uv[4]) / 3.0f;
	f32 cv = (uv[1] + uv[3] + uv[5]) / 3.0f;
	*tu    = !(cu >= 0.0f) ? 0 : cu >= 10.0f ? 9 : (i32)cu;
	*tv    = !(cv >= 0.0f) ? 0 : cv >= 100.0f ? 99 : (i32)cv;
}

static bool _ops_udim_triangle_straddles(f32 *uv, i32 tu, i32 tv) {
	for (i32 k = 0; k < 3; ++k) {
		f32 u = uv[k * 2] - tu;
		f32 v = uv[k * 2 + 1] - tv;
		if (!(u >= -OPS_UDIM_EPS && u <= 1.0f + OPS_UDIM_EPS && v >= -OPS_UDIM_EPS && v <= 1.0f + OPS_UDIM_EPS)) {
			return true;
		}
	}
	return false;
}

// Tiles are decided over a whole imported file: begin, scan the uvs of every mesh, end
void ops_udim_scan_begin() {
	ops_udim_scan_first     = -1;
	ops_udim_scan_multi     = false;
	ops_udim_scan_straddles = 0;
}

// uv: per corner, three corners per triangle
void ops_udim_scan(f32 *uv, i32 corners) {
	for (i32 i = 0; uv != NULL && i + 2 < corners; i += 3) {
		i32 tu;
		i32 tv;
		_ops_udim_triangle_tile(uv + i * 2, &tu, &tv);
		i32 tile = tu + tv * 10;
		if (ops_udim_scan_first < 0) {
			ops_udim_scan_first = tile;
		}
		else if (tile != ops_udim_scan_first) {
			ops_udim_scan_multi = true;
		}
		if (_ops_udim_triangle_straddles(uv + i * 2, tu, tv)) {
			ops_udim_scan_straddles++;
		}
	}
}

// Whether the scanned file is imported with tiles (UDIM tiles import option)
bool ops_udim_scan_end() {
	udim_import_t mode  = g_context->udim_import;
	bool          tiles = mode == UDIM_IMPORT_ON || (mode == UDIM_IMPORT_AUTO && ops_udim_scan_multi && ops_udim_scan_straddles == 0);
	if (tiles && ops_udim_scan_straddles > 0) {
		any_map_t *vars = any_map_create();
		any_map_set(vars, "count", i32_to_string(ops_udim_scan_straddles));
		console_info(vtr("{count} triangles cross UDIM tile borders and were clamped", vars));
		map_free(vars);
	}
	return tiles;
}

// Writes raw->texa from per corner uvs (three corners per triangle, vertices not shared yet).
// With tiles texa is tile-local and raw->tilea holds the tile index per vertex (NULL when every triangle is in 1001),
// without tiles uvs above 1 wrap into 0..1 as the obj importer always did.
void ops_udim_split_raw(raw_mesh_t *raw, f32 *uv, i32 corners, bool tiles) {
	if (uv == NULL) {
		return;
	}
	i16_array_t *texa = i16_array_create(corners * 2);
	if (!tiles) {
		for (i32 i = 0; i < corners; ++i) {
			float uvx = uv[i * 2];
			if (uvx > 1.0) {
				uvx = uvx - (int)(uvx);
			}
			float uvy = uv[i * 2 + 1];
			if (uvy > 1.0) {
				uvy = uvy - (int)(uvy);
			}
			texa->buffer[i * 2]     = (int)(uvx * 32767);
			texa->buffer[i * 2 + 1] = (int)((1.0 - uvy) * 32767);
		}
	}
	else {
		i16_array_t *tilea = i16_array_create(corners);
		bool         any   = false;
		for (i32 i = 0; i < corners; i += 3) {
			i32 n  = corners - i < 3 ? corners - i : 3;
			i32 tu = 0;
			i32 tv = 0;
			if (n == 3) {
				_ops_udim_triangle_tile(uv + i * 2, &tu, &tv);
			}
			for (i32 k = i; k < i + n; ++k) {
				f32 u                   = uv[k * 2] - tu;
				f32 v                   = uv[k * 2 + 1] - tv;
				u                       = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
				v                       = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
				texa->buffer[k * 2]     = (int)(u * 32767);
				texa->buffer[k * 2 + 1] = (int)((1.0 - v) * 32767);
				tilea->buffer[k]        = tu + tv * 10;
			}
			any = any || tu + tv * 10 != 0;
		}
		array_delete(raw->tilea);
		raw->tilea = NULL;
		if (any) {
			raw->tilea = tilea;
		}
		else {
			array_delete(tilea);
		}
	}
	array_delete(raw->texa);
	raw->texa = texa;
}

// Tile data of a mesh: tile-local uvs (udim_tex) and the tile index per vertex (udim_tile), both or neither
bool ops_udim_has_tiles(mesh_data_t *md) {
	if (md == NULL || md->_ == NULL || md->_->udim_tex == NULL || md->_->udim_tile == NULL) {
		return false;
	}
	vertex_array_t *tex = mesh_data_get_vertex_array(md, "tex");
	return tex != NULL && md->_->udim_tex->length == tex->values->length && md->_->udim_tile->length * 2 == tex->values->length;
}

void ops_udim_clear(mesh_data_t *md) {
	array_delete(md->_->udim_tex);
	array_delete(md->_->udim_tile);
	md->_->udim_tex  = NULL;
	md->_->udim_tile = NULL;
}

// Takes ownership of tile, tex must still be tile-local (imported or loaded mesh before ops_udim_apply_layout)
void ops_udim_set(mesh_data_t *md, i16_array_t *tile) {
	ops_udim_clear(md);
	vertex_array_t *tex = mesh_data_get_vertex_array(md, "tex");
	if (tile == NULL || tex == NULL || tile->length * 2 != tex->values->length) {
		array_delete(tile);
		return;
	}
	md->_->udim_tile = tile;
	md->_->udim_tex  = i16_array_create_from_array(tex->values);
}

// Moves the tile data of an imported mesh into its runtime
void ops_udim_take_raw(mesh_data_t *md, raw_mesh_t *raw) {
	if (raw->tilea != NULL) {
		ops_udim_set(md, raw->tilea);
		raw->tilea = NULL;
	}
}

// tex was edited in place (uv editor), the tile data is taken again from the atlas uvs
void ops_udim_tex_changed(mesh_data_t *md) {
	ops_udim_clear(md);
	ops_udim_ensure(md);
}

// Udim uv of vertex i for mesh export (tile-local uv + tile offset, v up as in obj), the mesh must have tile data
void ops_udim_vertex_uv(mesh_data_t *md, i32 i, f32 *u, f32 *v) {
	f32 inv  = 1 / 32767.0;
	i32 tile = md->_->udim_tile->buffer[i];
	*u       = md->_->udim_tex->buffer[i * 2] * inv + tile % 10;
	*v       = 1.0 - md->_->udim_tex->buffer[i * 2 + 1] * inv + tile / 10;
}

// Uv overlap between a covered and an uncovered object (DECISIONS item 5): a texture can not tell them apart, so exports
// and path tracing apply the layer to both. A bbox test per object and slot first, then a low res raster of the slot.

#define OPS_UDIM_OVERLAP_RES 64

static i32_array_t *_layer_overlap_key     = NULL;
static i32          _layer_overlap_version = -1;
static i32          _layer_overlap_a       = 0;
static i32          _layer_overlap_b       = 0;
static i32          _layer_overlap_tile    = 0;

// Slot of a triangle from its atlas uv centroid, -1 on an empty atlas cell
static i32 _ops_udim_triangle_slot(i16 *tex, u32 *ind, i32 t, i32 stride) {
	f32 u = (tex[ind[t * 3] * 2] + tex[ind[t * 3 + 1] * 2] + tex[ind[t * 3 + 2] * 2]) / 3.0f;
	f32 v = (tex[ind[t * 3] * 2 + 1] + tex[ind[t * 3 + 1] * 2 + 1] + tex[ind[t * 3 + 2] * 2 + 1]) / 3.0f;
	i32 s = _ops_udim_cell(v, stride) * stride + _ops_udim_cell(u, stride);
	return s < ops_udim_count() ? s : -1;
}

// Uv bounds (min u, min v, max u, max v, atlas short units) of each object's triangles per slot, min > max when empty
static f32 *_ops_udim_object_bounds(mesh_object_t *o, i32 count, i32 stride) {
	f32 *b = malloc(sizeof(f32) * 4 * count);
	for (i32 s = 0; s < count; ++s) {
		b[s * 4]     = 32767.0f;
		b[s * 4 + 1] = 32767.0f;
		b[s * 4 + 2] = -1.0f;
		b[s * 4 + 3] = -1.0f;
	}
	vertex_array_t *va = o->data != NULL ? mesh_data_get_vertex_array(o->data, "tex") : NULL;
	if (va == NULL) {
		return b;
	}
	i16 *tex = va->values->buffer;
	u32 *ind = o->data->index_array->buffer;
	i32  n   = o->data->index_array->length / 3;
	for (i32 t = 0; t < n; ++t) {
		i32 s = _ops_udim_triangle_slot(tex, ind, t, stride);
		if (s < 0) {
			continue;
		}
		for (i32 k = 0; k < 3; ++k) {
			f32 u        = tex[ind[t * 3 + k] * 2];
			f32 v        = tex[ind[t * 3 + k] * 2 + 1];
			b[s * 4]     = u < b[s * 4] ? u : b[s * 4];
			b[s * 4 + 1] = v < b[s * 4 + 1] ? v : b[s * 4 + 1];
			b[s * 4 + 2] = u > b[s * 4 + 2] ? u : b[s * 4 + 2];
			b[s * 4 + 3] = v > b[s * 4 + 3] ? v : b[s * 4 + 3];
		}
	}
	return b;
}

// Marks (or with test, looks for marked) raster cells whose centre is strictly inside the object's triangles on the slot.
// Strict, so objects that only touch along an edge do not count.
static bool _ops_udim_raster_object(u8 *bits, mesh_object_t *o, i32 slot, i32 stride, bool test) {
	vertex_array_t *va   = mesh_data_get_vertex_array(o->data, "tex");
	i16            *tex  = va->values->buffer;
	u32            *ind  = o->data->index_array->buffer;
	i32             n    = o->data->index_array->length / 3;
	f32             step = 32767.0f / stride;
	f32             ox   = (slot % stride) * step;
	f32             oy   = (slot / stride) * step;
	f32             f    = OPS_UDIM_OVERLAP_RES / step;
	for (i32 t = 0; t < n; ++t) {
		if (_ops_udim_triangle_slot(tex, ind, t, stride) != slot) {
			continue;
		}
		f32 x[3];
		f32 y[3];
		for (i32 k = 0; k < 3; ++k) {
			x[k] = (tex[ind[t * 3 + k] * 2] - ox) * f;
			y[k] = (tex[ind[t * 3 + k] * 2 + 1] - oy) * f;
		}
		f32 area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
		if (area == 0.0f) {
			continue;
		}
		f32 sign = area > 0.0f ? 1.0f : -1.0f;
		i32 x0   = (i32)floorf(fminf(x[0], fminf(x[1], x[2])));
		i32 x1   = (i32)ceilf(fmaxf(x[0], fmaxf(x[1], x[2])));
		i32 y0   = (i32)floorf(fminf(y[0], fminf(y[1], y[2])));
		i32 y1   = (i32)ceilf(fmaxf(y[0], fmaxf(y[1], y[2])));
		x0       = x0 < 0 ? 0 : x0;
		y0       = y0 < 0 ? 0 : y0;
		x1       = x1 > OPS_UDIM_OVERLAP_RES ? OPS_UDIM_OVERLAP_RES : x1;
		y1       = y1 > OPS_UDIM_OVERLAP_RES ? OPS_UDIM_OVERLAP_RES : y1;
		for (i32 py = y0; py < y1; ++py) {
			for (i32 px = x0; px < x1; ++px) {
				f32 cx = px + 0.5f;
				f32 cy = py + 0.5f;
				f32 e0 = ((x[1] - x[0]) * (cy - y[0]) - (y[1] - y[0]) * (cx - x[0])) * sign;
				f32 e1 = ((x[2] - x[1]) * (cy - y[1]) - (y[2] - y[1]) * (cx - x[1])) * sign;
				f32 e2 = ((x[0] - x[2]) * (cy - y[2]) - (y[0] - y[2]) * (cx - x[2])) * sign;
				if (e0 <= 0.0f || e1 <= 0.0f || e2 <= 0.0f) {
					continue;
				}
				u8 *c = &bits[py * OPS_UDIM_OVERLAP_RES + px];
				if (test && *c) {
					return true;
				}
				if (!test) {
					*c = 1;
				}
			}
		}
	}
	return false;
}

// Covered live ids, covered tiles, live ids and the project tile list, each list prefixed with its length
static i32_array_t *_layer_overlap_make_key(slot_layer_t *l) {
	i32_array_t *covered = i32_array_create(0);
	i32_array_t *live    = i32_array_create(0);
	for (i32 i = 0; i < g_project->_->paint_objects->length; ++i) {
		mesh_object_t *o = g_project->_->paint_objects->buffer[i];
		i32_array_push(live, o->paint_id);
		if (layer_covers_object(l, o)) {
			i32_array_push(covered, o->paint_id);
		}
	}
	i32_array_sort(covered, ops_udim_compare_i32);
	i32_array_sort(live, ops_udim_compare_i32);
	i32_array_t *key = i32_array_create(0);
	i32_array_push(key, covered->length);
	for (i32 i = 0; i < covered->length; ++i) {
		i32_array_push(key, covered->buffer[i]);
	}
	i32_array_push(key, live->length);
	for (i32 i = 0; i < live->length; ++i) {
		i32_array_push(key, live->buffer[i]);
	}
	i32 count = ops_udim_count();
	i32_array_push(key, count);
	for (i32 s = 0; s < count; ++s) {
		i32_array_push(key, ops_udim_tile(s));
		i32_array_push(key, layer_covers_tile(l, ops_udim_tile(s)) ? 1 : 0);
	}
	array_delete(covered);
	array_delete(live);
	return key;
}

static bool _layer_overlap_key_equals(i32_array_t *a, i32_array_t *b) {
	if (a == NULL || b == NULL || a->length != b->length) {
		return false;
	}
	for (i32 i = 0; i < a->length; ++i) {
		if (a->buffer[i] != b->buffer[i]) {
			return false;
		}
	}
	return true;
}

static void _layer_overlap_find(slot_layer_t *l) {
	_layer_overlap_a               = 0;
	_layer_overlap_b               = 0;
	_layer_overlap_tile            = 0;
	mesh_object_t_array_t *objects = g_project->_->paint_objects;
	i32                    count   = ops_udim_count();
	i32                    stride  = ops_udim_stride();
	f32                  **bounds  = malloc(sizeof(f32 *) * (objects->length > 0 ? objects->length : 1));
	for (i32 i = 0; i < objects->length; ++i) {
		bounds[i] = _ops_udim_object_bounds(objects->buffer[i], count, stride);
	}
	u8 *bits = malloc(OPS_UDIM_OVERLAP_RES * OPS_UDIM_OVERLAP_RES);
	for (i32 i = 0; i < objects->length && _layer_overlap_a == 0; ++i) {
		mesh_object_t *a = objects->buffer[i];
		if (a->paint_id <= 0 || !layer_covers_object(l, a)) {
			continue;
		}
		for (i32 s = 0; s < count && _layer_overlap_a == 0; ++s) {
			f32 *ba = &bounds[i][s * 4];
			if (ba[0] > ba[2] || !layer_covers_tile(l, ops_udim_tile(s))) {
				continue;
			}
			bool drawn = false;
			for (i32 j = 0; j < objects->length; ++j) {
				mesh_object_t *b  = objects->buffer[j];
				f32           *bb = &bounds[j][s * 4];
				if (b->paint_id <= 0 || layer_covers_object(l, b) || bb[0] > bb[2]) {
					continue;
				}
				if (ba[2] <= bb[0] || bb[2] <= ba[0] || ba[3] <= bb[1] || bb[3] <= ba[1]) {
					continue;
				}
				if (!drawn) {
					memset(bits, 0, OPS_UDIM_OVERLAP_RES * OPS_UDIM_OVERLAP_RES);
					_ops_udim_raster_object(bits, a, s, stride, false);
					drawn = true;
				}
				if (_ops_udim_raster_object(bits, b, s, stride, true)) {
					_layer_overlap_a    = a->paint_id;
					_layer_overlap_b    = b->paint_id;
					_layer_overlap_tile = ops_udim_tile(s);
					break;
				}
			}
		}
	}
	free(bits);
	for (i32 i = 0; i < objects->length; ++i) {
		free(bounds[i]);
	}
	free(bounds);
}

// First covered object that shares uv space with an uncovered live object on a tile the layer covers (paint ids, udim id).
// Only object restricted layers, cached by coverage, live objects, ops_mesh_version and the tile list.
bool layer_uv_overlap(slot_layer_t *l, i32 *object, i32 *other, i32 *tile) {
	if (!layer_objects_restricted(l)) {
		return false;
	}
	i32_array_t *key = _layer_overlap_make_key(l);
	if (_layer_overlap_version != ops_mesh_version || !_layer_overlap_key_equals(key, _layer_overlap_key)) {
		_layer_overlap_find(l);
		array_delete(_layer_overlap_key);
		_layer_overlap_key     = key;
		_layer_overlap_version = ops_mesh_version;
	}
	else {
		array_delete(key);
	}
	*object = _layer_overlap_a;
	*other  = _layer_overlap_b;
	*tile   = _layer_overlap_tile;
	return _layer_overlap_a != 0;
}
