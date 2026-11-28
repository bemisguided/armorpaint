#include "../global.h"

static any_imap_t *meta_objects = NULL; // Object uid to meta_t, mesh_object_t is an engine type

meta_t *meta_create() {
	return calloc(1, sizeof(meta_t));
}

static i32_array_t *meta_copy_i32(i32_array_t *a) {
	return a != NULL && a->length > 0 ? i32_array_create_from_array(a) : NULL;
}

meta_t *meta_copy(meta_t *m) {
	meta_t *c = meta_create();
	if (m == NULL) {
		return c;
	}
	if (m->tags != NULL && m->tags->length > 0) {
		c->tags = string_array_create(0);
		for (i32 i = 0; i < m->tags->length; ++i) {
			string_array_push(c->tags, string_copy(m->tags->buffer[i]));
		}
	}
	c->bool_keys   = meta_copy_i32(m->bool_keys);
	c->bool_values = meta_copy_i32(m->bool_values);
	c->i32_keys    = meta_copy_i32(m->i32_keys);
	c->i32_values  = meta_copy_i32(m->i32_values);
	if (m->i32_array_keys != NULL && m->i32_array_values != NULL && m->i32_array_keys->length > 0) {
		c->i32_array_keys   = i32_array_create_from_array(m->i32_array_keys);
		c->i32_array_values = any_array_create(0);
		for (i32 i = 0; i < m->i32_array_values->length; ++i) {
			i32_array_t *a = m->i32_array_values->buffer[i];
			any_array_push(c->i32_array_values, a != NULL ? i32_array_create_from_array(a) : i32_array_create(0));
		}
	}
	return c;
}

// Never for a meta decoded from a file, it points into the file blob
void meta_free(meta_t *m) {
	if (m == NULL) {
		return;
	}
	for (i32 i = 0; m->tags != NULL && i < m->tags->length; ++i) {
		free(m->tags->buffer[i]);
	}
	array_delete(m->tags);
	array_delete(m->bool_keys);
	array_delete(m->bool_values);
	array_delete(m->i32_keys);
	array_delete(m->i32_values);
	for (i32 i = 0; m->i32_array_values != NULL && i < m->i32_array_values->length; ++i) {
		array_delete(m->i32_array_values->buffer[i]);
	}
	array_delete(m->i32_array_keys);
	array_delete(m->i32_array_values);
	free(m);
}

bool meta_is_empty(meta_t *m) {
	return m == NULL || ((m->tags == NULL || m->tags->length == 0) && (m->bool_keys == NULL || m->bool_keys->length == 0) &&
	                     (m->i32_keys == NULL || m->i32_keys->length == 0) &&
	                     (m->i32_array_keys == NULL || m->i32_array_keys->length == 0));
}

meta_t *meta_copy_or_null(meta_t *m) {
	return meta_is_empty(m) ? NULL : meta_copy(m);
}

meta_t *meta_object(mesh_object_t *o) {
	return meta_objects != NULL ? any_imap_get(meta_objects, o->base->uid) : NULL;
}

// Takes ownership of m, frees the metadata the object had
void meta_object_set(mesh_object_t *o, meta_t *m) {
	meta_t *old = meta_object(o);
	if (old == m) {
		return;
	}
	meta_free(old);
	if (m == NULL) {
		if (old != NULL) {
			imap_delete(meta_objects, o->base->uid);
		}
		return;
	}
	if (meta_objects == NULL) {
		meta_objects = any_imap_create();
	}
	any_imap_set(meta_objects, o->base->uid, m);
}

void meta_objects_reset() {
	if (meta_objects == NULL) {
		return;
	}
	for (i32 i = 0; i < meta_objects->values->length; ++i) {
		meta_free(meta_objects->values->buffer[i]);
	}
	array_delete(meta_objects->keys);
	array_delete(meta_objects->values);
	free(meta_objects);
	meta_objects = NULL;
}

// Index of key in keys, only counting entries that have a value
static i32 meta_index(i32_array_t *keys, i32 values_length, i32 key) {
	for (i32 i = 0; keys != NULL && i < keys->length && i < values_length; ++i) {
		if (keys->buffer[i] == key) {
			return i;
		}
	}
	return -1;
}

static void meta_set_entry(i32_array_t **keys, i32_array_t **values, i32 key, i32 v) {
	if (*keys == NULL || *values == NULL || (*keys)->length != (*values)->length) { // Missing or broken pair, start over
		array_delete(*keys);
		array_delete(*values);
		*keys   = i32_array_create(0);
		*values = i32_array_create(0);
	}
	i32 i = meta_index(*keys, (*values)->length, key);
	if (i >= 0) {
		(*values)->buffer[i] = v;
		return;
	}
	i32_array_push(*keys, key);
	i32_array_push(*values, v);
}

static i32 meta_pair_get(i32_array_t *keys, i32_array_t *values, i32 key, i32 def) {
	i32 i = meta_index(keys, values != NULL ? values->length : 0, key);
	return i >= 0 ? values->buffer[i] : def;
}

i32 meta_get_i32(meta_t *m, i32 key, i32 def) {
	return m != NULL ? meta_pair_get(m->i32_keys, m->i32_values, key, def) : def;
}

void meta_set_i32(meta_t *m, i32 key, i32 v) {
	if (m != NULL) {
		meta_set_entry(&m->i32_keys, &m->i32_values, key, v);
	}
}

bool meta_get_bool(meta_t *m, i32 key, bool def) {
	return m != NULL ? meta_pair_get(m->bool_keys, m->bool_values, key, def ? 1 : 0) != 0 : def;
}

void meta_set_bool(meta_t *m, i32 key, bool v) {
	if (m != NULL) {
		meta_set_entry(&m->bool_keys, &m->bool_values, key, v ? 1 : 0);
	}
}

// The i32 array of a key, NULL when the key is absent. The meta keeps ownership, the array may be changed in place.
i32_array_t *meta_get_i32_array(meta_t *m, i32 key) {
	if (m == NULL) {
		return NULL;
	}
	i32 i = meta_index(m->i32_array_keys, m->i32_array_values != NULL ? m->i32_array_values->length : 0, key);
	return i >= 0 ? m->i32_array_values->buffer[i] : NULL;
}

// Sets the i32 array of a key to a copy of count values, values may point into the current array of the key
void meta_set_i32_array(meta_t *m, i32 key, i32 *values, i32 count) {
	if (m == NULL) {
		return;
	}
	if (m->i32_array_keys == NULL || m->i32_array_values == NULL || m->i32_array_keys->length != m->i32_array_values->length) {
		m->i32_array_keys   = i32_array_create(0);
		m->i32_array_values = any_array_create(0);
	}
	i32_array_t *copy = i32_array_create_from_raw(values, values != NULL ? count : 0);
	i32          i    = meta_index(m->i32_array_keys, m->i32_array_values->length, key);
	if (i >= 0) {
		i32_array_t *old               = m->i32_array_values->buffer[i];
		m->i32_array_values->buffer[i] = copy;
		array_delete(old);
		return;
	}
	i32_array_push(m->i32_array_keys, key);
	any_array_push(m->i32_array_values, copy);
}

static void meta_remove_entry(i32_array_t *keys, i32_array_t *values, i32 key) {
	i32 i = meta_index(keys, values != NULL ? values->length : 0, key);
	if (i < 0) {
		return;
	}
	i32_array_splice(keys, i, 1);
	i32_array_splice(values, i, 1);
}

static void meta_remove_i32_array(meta_t *m, i32 key) {
	i32 i = meta_index(m->i32_array_keys, m->i32_array_values != NULL ? m->i32_array_values->length : 0, key);
	if (i < 0) {
		return;
	}
	array_delete(m->i32_array_values->buffer[i]);
	array_splice(m->i32_array_values, i, 1);
	i32_array_splice(m->i32_array_keys, i, 1);
}

// Removes the key of every kind
void meta_remove(meta_t *m, i32 key) {
	if (m == NULL) {
		return;
	}
	meta_remove_entry(m->bool_keys, m->bool_values, key);
	meta_remove_entry(m->i32_keys, m->i32_values, key);
	meta_remove_i32_array(m, key);
}

char *meta_lower_tmp(char *s) {
	size_t len = strlen(s);
	char  *r   = string_tmp_alloc((int)len + 1);
	for (size_t i = 0; i < len; ++i) {
		r[i] = (char)tolower((unsigned char)s[i]);
	}
	return r;
}

static char *meta_trim(char *s) {
	if (s == NULL) {
		return "";
	}
	i32 start = 0;
	i32 end   = string_length(s);
	while (start < end && (s[start] == ' ' || s[start] == '\t' || s[start] == '\n' || s[start] == '\r')) {
		start++;
	}
	while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\n' || s[end - 1] == '\r')) {
		end--;
	}
	char *r = string_tmp_alloc(end - start + 1);
	memcpy(r, s + start, end - start);
	return r;
}

static i32 meta_tag_index(meta_t *m, char *tag) {
	char *t = meta_lower_tmp(meta_trim(tag));
	for (i32 i = 0; m != NULL && m->tags != NULL && i < m->tags->length; ++i) {
		if (string_equals(meta_lower_tmp(m->tags->buffer[i]), t)) {
			return i;
		}
	}
	return -1;
}

bool meta_has_tag(meta_t *m, char *tag) {
	return meta_tag_index(m, tag) >= 0;
}

void meta_add_tag(meta_t *m, char *tag) {
	char *t = meta_trim(tag);
	if (m == NULL || string_length(t) == 0 || meta_tag_index(m, t) >= 0) {
		return;
	}
	if (m->tags == NULL) {
		m->tags = string_array_create(0);
	}
	string_array_push(m->tags, string_copy(t));
}

void meta_remove_tag(meta_t *m, char *tag) {
	i32 i = meta_tag_index(m, tag);
	if (i < 0) {
		return;
	}
	free(m->tags->buffer[i]);
	array_splice(m->tags, i, 1);
}

i32 meta_count(meta_category_t category) {
	switch (category) {
	case META_CATEGORY_TEXTURE:
		return g_project->_->assets->length;
	case META_CATEGORY_MATERIAL:
		return g_project->_->materials->length;
	case META_CATEGORY_BRUSH:
		return g_project->_->brushes->length;
	case META_CATEGORY_FONT:
		return g_project->_->fonts->length;
	case META_CATEGORY_SOUND:
		return g_project->_->sounds->length;
	case META_CATEGORY_LAYER:
		return g_project->_->layers->length;
	case META_CATEGORY_OBJECT:
		return g_project->_->paint_objects->length;
	default:
		return 0;
	}
}

static meta_t **meta_slot(meta_category_t category, i32 index) {
	if (index < 0 || index >= meta_count(category)) {
		return NULL;
	}
	switch (category) {
	case META_CATEGORY_TEXTURE:
		return &g_project->_->assets->buffer[index]->meta;
	case META_CATEGORY_MATERIAL:
		return &g_project->_->materials->buffer[index]->meta;
	case META_CATEGORY_BRUSH:
		return &g_project->_->brushes->buffer[index]->meta;
	case META_CATEGORY_FONT:
		return &g_project->_->fonts->buffer[index]->meta;
	case META_CATEGORY_SOUND:
		return &g_project->_->sounds->buffer[index]->meta;
	case META_CATEGORY_LAYER:
		return &g_project->_->layers->buffer[index]->meta;
	default:
		return NULL;
	}
}

meta_t *meta_peek(meta_category_t category, i32 index) {
	if (category == META_CATEGORY_OBJECT) {
		return index >= 0 && index < meta_count(category) ? meta_object(g_project->_->paint_objects->buffer[index]) : NULL;
	}
	meta_t **slot = meta_slot(category, index);
	return slot != NULL ? *slot : NULL;
}

meta_t *meta_get(meta_category_t category, i32 index) {
	meta_t **slot = meta_slot(category, index);
	if (slot == NULL) {
		return NULL;
	}
	if (*slot == NULL) {
		*slot = meta_create();
	}
	return *slot;
}

void meta_swap(meta_category_t category, i32 index, meta_t **other) {
	meta_t **slot = meta_slot(category, index);
	if (slot != NULL) {
		meta_t *t = *slot;
		*slot     = *other;
		*other    = t;
	}
}

void *meta_item(meta_category_t category, i32 index) {
	if (index < 0 || index >= meta_count(category)) {
		return NULL;
	}
	switch (category) {
	case META_CATEGORY_TEXTURE:
		return g_project->_->assets->buffer[index];
	case META_CATEGORY_MATERIAL:
		return g_project->_->materials->buffer[index];
	case META_CATEGORY_BRUSH:
		return g_project->_->brushes->buffer[index];
	case META_CATEGORY_FONT:
		return g_project->_->fonts->buffer[index];
	case META_CATEGORY_SOUND:
		return g_project->_->sounds->buffer[index];
	case META_CATEGORY_LAYER:
		return g_project->_->layers->buffer[index];
	case META_CATEGORY_OBJECT:
		return g_project->_->paint_objects->buffer[index];
	default:
		return NULL;
	}
}

i32 meta_item_index(meta_category_t category, void *item) {
	if (item == NULL) {
		return -1;
	}
	i32 count = meta_count(category);
	for (i32 i = 0; i < count; ++i) {
		if (meta_item(category, i) == item) {
			return i;
		}
	}
	return -1;
}

char *meta_item_name(meta_category_t category, i32 index) {
	void *item = meta_item(category, index);
	if (item == NULL) {
		return "";
	}
	char *name = NULL;
	switch (category) {
	case META_CATEGORY_TEXTURE:
		name = ((asset_t *)item)->name;
		break;
	case META_CATEGORY_MATERIAL:
		name = ((slot_material_t *)item)->canvas != NULL ? ((slot_material_t *)item)->canvas->name : NULL;
		break;
	case META_CATEGORY_BRUSH:
		name = ((slot_brush_t *)item)->canvas != NULL ? ((slot_brush_t *)item)->canvas->name : NULL;
		break;
	case META_CATEGORY_FONT:
		name = ((slot_font_t *)item)->name;
		break;
	case META_CATEGORY_SOUND:
		name = ((slot_sound_t *)item)->name;
		break;
	case META_CATEGORY_LAYER:
		name = ((slot_layer_t *)item)->name;
		break;
	case META_CATEGORY_OBJECT:
		name = ((mesh_object_t *)item)->base->name;
		break;
	default:
		break;
	}
	return name != NULL ? name : "";
}

static i32 asset_bake_types[] = {BTP_AO,         BTP_CURVATURE, BTP_THICKNESS, BTP_HEIGHT,       BTP_NORMAL,    BTP_NORMAL_OBJECT, BTP_BENT_NORMAL,
                                 BTP_DERIVATIVE, BTP_POSITION,  BTP_TEXCOORD,  BTP_MATERIAL_ID,  BTP_OBJECT_ID, BTP_VERTEX_COLOR,  BTP_LIGHTMAP,  BTP_CAVITY};

i32 asset_bake_type_count() {
	return sizeof(asset_bake_types) / sizeof(asset_bake_types[0]);
}

// Built-in bake type at display position i, BTP_NONE when out of range
i32 asset_bake_type_at(i32 i) {
	return i >= 0 && i < asset_bake_type_count() ? asset_bake_types[i] : BTP_NONE;
}

// Encoding a bake of this type is usually read with, unknown types have none
i32 asset_bake_default_encoding(i32 btp) {
	switch (btp) {
	case BTP_AO:
	case BTP_CURVATURE:
	case BTP_THICKNESS:
	case BTP_CAVITY:
	case BTP_HEIGHT:
	case BTP_DERIVATIVE:
	case BTP_POSITION:
	case BTP_TEXCOORD:
		return AE_LINEAR;
	case BTP_NORMAL:
	case BTP_NORMAL_OBJECT:
	case BTP_BENT_NORMAL:
		return AE_NORMAL;
	case BTP_MATERIAL_ID:
	case BTP_OBJECT_ID:
	case BTP_VERTEX_COLOR:
	case BTP_LIGHTMAP:
		return AE_COLOR;
	}
	return AE_NONE;
}

char *asset_unknown_label(i32 id) {
	any_map_t *vars = any_map_create();
	any_map_set(vars, "n", string_tmp("%d", id));
	char *s = vtr("Unknown ({n})", vars);
	map_free(vars);
	return s;
}

char *asset_bake_type_label(i32 btp) {
	switch (btp) {
	case BTP_NONE:
		return tr("None");
	case BTP_AO:
		return tr("Ambient Occlusion");
	case BTP_CURVATURE:
		return tr("Curvature");
	case BTP_NORMAL:
		return tr("Normal");
	case BTP_NORMAL_OBJECT:
		return tr("Object Normal");
	case BTP_HEIGHT:
		return tr("Height");
	case BTP_DERIVATIVE:
		return tr("Derivative");
	case BTP_POSITION:
		return tr("Position");
	case BTP_TEXCOORD:
		return tr("TexCoord");
	case BTP_MATERIAL_ID:
		return tr("Material ID");
	case BTP_OBJECT_ID:
		return tr("Object ID");
	case BTP_VERTEX_COLOR:
		return tr("Vertex Color");
	case BTP_LIGHTMAP:
		return tr("Lightmap");
	case BTP_BENT_NORMAL:
		return tr("Bent Normal");
	case BTP_THICKNESS:
		return tr("Thickness");
	case BTP_CAVITY:
		return tr("Cavity");
	}
	return asset_unknown_label(btp);
}

char *asset_encoding_label(i32 enc) {
	switch (enc) {
	case AE_NONE:
		return tr("None");
	case AE_COLOR:
		return tr("Color");
	case AE_LINEAR:
		return tr("Linear");
	case AE_NORMAL:
		return tr("Normal");
	}
	return asset_unknown_label(enc);
}

// Sets the bake properties, object (paint_id) or tile -1 = any (key removed). BTP_NONE clears them all.
void meta_set_bake(meta_t *m, i32 btp, i32 enc, i32 object_paint_id, i32 tile) {
	if (m == NULL) {
		return;
	}
	if (btp == BTP_NONE) {
		meta_clear_bake(m);
		return;
	}
	meta_set_i32(m, META_BAKE_TYPE, btp);
	meta_set_i32(m, META_ENCODING, enc);
	object_paint_id >= 0 ? meta_set_i32(m, META_OBJECT, object_paint_id) : meta_remove(m, META_OBJECT);
	tile >= 0 ? meta_set_i32(m, META_TILE, tile) : meta_remove(m, META_TILE);
}

void meta_clear_bake(meta_t *m) {
	meta_remove(m, META_BAKE_TYPE);
	meta_remove(m, META_ENCODING);
	meta_remove(m, META_OBJECT);
	meta_remove(m, META_TILE);
}
