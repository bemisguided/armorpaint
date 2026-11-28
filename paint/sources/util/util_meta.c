#include "../global.h"

// Metadata (meta_t): user tags and typed app keys (meta_key_t) of an item of a category (meta_category_t).
// Keys are parallel key / value arrays of i32. NULL arrays are empty.
// The metadata lives on the runtime item (asset_t, slot_font_t, slot_sound_t, slot_material_t, slot_brush_t) so it follows deletes,
// reorders and duplicates; a NULL meta pointer means empty. All helpers accept NULL.
// Ownership: a live item owns its meta and frees it when it leaves its list (a duplicate gets a meta_copy, never a shared pointer).
// A history step owns a private meta of its own or none: material and brush slots hand their meta over to the step when they are
// removed and take it back when the step puts the slot back, edits swap the two pointers (meta_swap), history_step_free frees what is left.
// Saved as the entries of project_t.metas by io/project_format.c, decoded entries point into the file blob, so copy them (meta_copy)
// and never free them.

meta_t *meta_create() {
	return calloc(1, sizeof(meta_t));
}

static i32_array_t *meta_copy_i32(i32_array_t *a) {
	return a != NULL && a->length > 0 ? i32_array_create_from_array(a) : NULL;
}

// Deep copy of the tags and keys, category and index are left at 0. NULL gives an empty meta.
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
	c->i32_keys   = meta_copy_i32(m->i32_keys);
	c->i32_values = meta_copy_i32(m->i32_values);
	return c;
}

// Frees a meta made by meta_create or meta_copy, never one decoded from a file
void meta_free(meta_t *m) {
	if (m == NULL) {
		return;
	}
	for (i32 i = 0; m->tags != NULL && i < m->tags->length; ++i) {
		free(m->tags->buffer[i]);
	}
	array_delete(m->tags);
	array_delete(m->i32_keys);
	array_delete(m->i32_values);
	free(m);
}

bool meta_is_empty(meta_t *m) {
	return m == NULL || ((m->tags == NULL || m->tags->length == 0) && (m->i32_keys == NULL || m->i32_keys->length == 0));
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

i32 meta_get_i32(meta_t *m, i32 key, i32 def) {
	if (m == NULL) {
		return def;
	}
	i32 i = meta_index(m->i32_keys, m->i32_values != NULL ? m->i32_values->length : 0, key);
	return i >= 0 ? m->i32_values->buffer[i] : def;
}

void meta_set_i32(meta_t *m, i32 key, i32 v) {
	if (m == NULL) {
		return;
	}
	if (m->i32_keys == NULL || m->i32_values == NULL || m->i32_keys->length != m->i32_values->length) { // Missing or broken pair, start over
		array_delete(m->i32_keys);
		array_delete(m->i32_values);
		m->i32_keys   = i32_array_create(0);
		m->i32_values = i32_array_create(0);
	}
	i32 i = meta_index(m->i32_keys, m->i32_values->length, key);
	if (i >= 0) {
		m->i32_values->buffer[i] = v;
		return;
	}
	i32_array_push(m->i32_keys, key);
	i32_array_push(m->i32_values, v);
}

void meta_remove(meta_t *m, i32 key) {
	if (m == NULL) {
		return;
	}
	i32 i = meta_index(m->i32_keys, m->i32_values != NULL ? m->i32_values->length : 0, key);
	if (i < 0) {
		return;
	}
	i32_array_splice(m->i32_keys, i, 1);
	i32_array_splice(m->i32_values, i, 1);
}

// Lower case copy in the tmp buffer, for case-insensitive tag compares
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
	for (i32 j = i; j + 1 < m->tags->length; ++j) {
		m->tags->buffer[j] = m->tags->buffer[j + 1];
	}
	m->tags->length--;
}

// Items of a category
i32 meta_count(i32 category) {
	switch (category) {
	case META_CATEGORY_TEXTURE:
		return g_project->_->assets->length;
	case META_CATEGORY_FONT:
		return g_project->_->fonts->length;
	case META_CATEGORY_SOUND:
		return g_project->_->sounds->length;
	case META_CATEGORY_MATERIAL:
		return g_project->_->materials->length;
	case META_CATEGORY_BRUSH:
		return g_project->_->brushes->length;
	}
	return 0;
}

// Where the item keeps its metadata pointer, NULL when out of range
static meta_t **meta_slot(i32 category, i32 index) {
	if (index < 0 || index >= meta_count(category)) {
		return NULL;
	}
	switch (category) {
	case META_CATEGORY_TEXTURE:
		return &g_project->_->assets->buffer[index]->meta;
	case META_CATEGORY_FONT: // The built-in default font (index 0) is not saved, so it takes no metadata
		return index > 0 ? &g_project->_->fonts->buffer[index]->meta : NULL;
	case META_CATEGORY_SOUND:
		return &g_project->_->sounds->buffer[index]->meta;
	case META_CATEGORY_MATERIAL:
		return &g_project->_->materials->buffer[index]->meta;
	case META_CATEGORY_BRUSH:
		return &g_project->_->brushes->buffer[index]->meta;
	}
	return NULL;
}

// Metadata of a runtime item, NULL when it has none or the index is out of range
meta_t *meta_peek(i32 category, i32 index) {
	meta_t **slot = meta_slot(category, index);
	return slot != NULL ? *slot : NULL;
}

// Metadata of a runtime item, created when missing, NULL when the index is out of range
meta_t *meta_get(i32 category, i32 index) {
	meta_t **slot = meta_slot(category, index);
	if (slot == NULL) {
		return NULL;
	}
	if (*slot == NULL) {
		*slot = meta_create();
	}
	return *slot;
}

// Exchanges the metadata of a runtime item with *other (either may be NULL), no copy
void meta_swap(i32 category, i32 index, meta_t **other) {
	meta_t **slot = meta_slot(category, index);
	if (slot != NULL) {
		meta_t *t = *slot;
		*slot     = *other;
		*other    = t;
	}
}

// Name of an item, "" when out of range
char *meta_item_name(i32 category, i32 index) {
	if (index < 0 || index >= meta_count(category)) {
		return "";
	}
	char *name = NULL;
	switch (category) {
	case META_CATEGORY_TEXTURE:
		name = g_project->_->assets->buffer[index]->name;
		break;
	case META_CATEGORY_FONT:
		name = g_project->_->fonts->buffer[index]->name;
		break;
	case META_CATEGORY_SOUND:
		name = g_project->_->sounds->buffer[index]->name;
		break;
	case META_CATEGORY_MATERIAL:
		name = g_project->_->materials->buffer[index]->canvas != NULL ? g_project->_->materials->buffer[index]->canvas->name : NULL;
		break;
	case META_CATEGORY_BRUSH:
		name = g_project->_->brushes->buffer[index]->canvas != NULL ? g_project->_->brushes->buffer[index]->canvas->name : NULL;
		break;
	}
	return name != NULL ? name : "";
}

// The item (asset_t, slot_font_t, slot_sound_t, slot_material_t, slot_brush_t) at index of a category, NULL when out of range
void *meta_item(i32 category, i32 index) {
	if (index < 0 || index >= meta_count(category)) {
		return NULL;
	}
	switch (category) {
	case META_CATEGORY_TEXTURE:
		return g_project->_->assets->buffer[index];
	case META_CATEGORY_FONT:
		return g_project->_->fonts->buffer[index];
	case META_CATEGORY_SOUND:
		return g_project->_->sounds->buffer[index];
	case META_CATEGORY_MATERIAL:
		return g_project->_->materials->buffer[index];
	case META_CATEGORY_BRUSH:
		return g_project->_->brushes->buffer[index];
	}
	return NULL;
}

// Index of an item in the live list of a category, -1 when it is not there any more (deleted)
i32 meta_item_index(i32 category, void *item) {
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

// Built-in bake types in display order (after None)
static i32 asset_bake_types[] = {BTP_AO,         BTP_CURVATURE, BTP_THICKNESS, BTP_HEIGHT,       BTP_NORMAL,    BTP_NORMAL_OBJECT, BTP_BENT_NORMAL,
                                 BTP_DERIVATIVE, BTP_POSITION,  BTP_TEXCOORD,  BTP_MATERIAL_ID,  BTP_OBJECT_ID, BTP_VERTEX_COLOR,  BTP_LIGHTMAP};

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

// Sets the bake properties, BTP_NONE clears them all
void meta_set_bake(meta_t *m, i32 btp, i32 enc) {
	if (m == NULL) {
		return;
	}
	if (btp == BTP_NONE) {
		meta_clear_bake(m);
		return;
	}
	meta_set_i32(m, META_BAKE_TYPE, btp);
	meta_set_i32(m, META_ENCODING, enc);
}

void meta_clear_bake(meta_t *m) {
	meta_remove(m, META_BAKE_TYPE);
	meta_remove(m, META_ENCODING);
}

// Renames a material, the name gets the .001 style suffix when taken. An empty or whitespace-only name is rejected and the old name stays.
// Returns true when the name changed.
bool asset_material_rename(slot_material_t *m, char *name) {
	char *n = meta_trim(name);
	if (m == NULL || string_equals(n, "")) {
		return false;
	}
	n = slot_material_unique_name(m->canvas, n);
	if (string_equals(m->canvas->name, n)) {
		return false;
	}
	m->canvas->name = string_copy(n);
	return true;
}

// Renames a brush, same rules as asset_material_rename
bool asset_brush_rename(slot_brush_t *b, char *name) {
	char *n = meta_trim(name);
	if (b == NULL || string_equals(n, "")) {
		return false;
	}
	n = slot_brush_unique_name(b->canvas, n);
	if (string_equals(b->canvas->name, n)) {
		return false;
	}
	b->canvas->name = string_copy(n);
	return true;
}

// Renames the material or brush at index of a category (META_CATEGORY_MATERIAL, META_CATEGORY_BRUSH) and pushes one undo step.
// No step when the name did not change. Returns true when the name changed.
bool asset_rename(i32 category, i32 index, char *name) {
	if (category == META_CATEGORY_MATERIAL && index >= 0 && index < g_project->_->materials->length) {
		slot_material_t *m    = g_project->_->materials->buffer[index];
		char            *prev = string_copy(m->canvas->name);
		if (asset_material_rename(m, name)) {
			history_rename_asset(META_CATEGORY_MATERIAL, index, prev);
			free(prev);
			return true;
		}
		free(prev);
	}
	else if (category == META_CATEGORY_BRUSH && index >= 0 && index < g_project->_->brushes->length) {
		slot_brush_t *b    = g_project->_->brushes->buffer[index];
		char         *prev = string_copy(b->canvas->name);
		if (asset_brush_rename(b, name)) {
			history_rename_asset(META_CATEGORY_BRUSH, index, prev);
			free(prev);
			return true;
		}
		free(prev);
	}
	return false;
}
