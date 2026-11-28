#include "../global.h"

// Every field of an entry is written, in declaration order: armpack sizes an array of maps from its first element
static void project_format_encode_meta(meta_t *m) {
	armpack_encode_map(5);
	armpack_encode_string("category");
	armpack_encode_i32(m->category);
	armpack_encode_string("index");
	armpack_encode_i32(m->index);
	armpack_encode_string("tags");
	armpack_encode_array_string(m->tags);
	armpack_encode_string("i32_keys");
	armpack_encode_array_i32(m->i32_keys);
	armpack_encode_string("i32_values");
	armpack_encode_array_i32(m->i32_values);
}

void project_format_encode_project(project_t *raw) {
	armpack_encode_string("metas");
	armpack_encode_array(raw->metas != NULL ? raw->metas->length : 0);
	for (i32 i = 0; raw->metas != NULL && i < raw->metas->length; ++i) {
		project_format_encode_meta(raw->metas->buffer[i]);
	}
}

i32 project_format_encode_size(project_t *raw) {
	i32 size = 64;
	for (i32 i = 0; raw->metas != NULL && i < raw->metas->length; ++i) {
		meta_t *m = raw->metas->buffer[i];
		size += 256;
		for (i32 j = 0; m->tags != NULL && j < m->tags->length; ++j) {
			size += 8 + string_length(m->tags->buffer[j]);
		}
		size += 8 * (m->i32_keys != NULL ? m->i32_keys->length : 0);
		size += 8 * (m->i32_values != NULL ? m->i32_values->length : 0);
	}
	return size;
}

void project_format_add_entry(meta_t_array_t *metas, meta_t *m, meta_category_t category, i32 index) {
	if (meta_is_empty(m)) {
		return;
	}
	m->category = category;
	m->index    = index;
	any_array_push(metas, m);
}

// The entries are the live metas: project_format_save_done drops the list right after the encode
void project_format_save_prep(project_t *raw) {
	meta_t_array_t *metas = any_array_create(0);
	for (i32 category = 0; category < META_CATEGORY_COUNT; ++category) {
		i32 first = category == META_CATEGORY_FONT ? 1 : 0; // The built-in font is not saved
		for (i32 i = first; i < meta_count(category); ++i) {
			project_format_add_entry(metas, meta_peek(category, i), category, i - first);
		}
	}
	raw->metas = metas;
}

void project_format_save_done(project_t *raw) {
	array_delete(raw->metas);
	raw->metas = NULL;
}

// A copy the caller owns, the decoded entries live in the file blob
meta_t *project_format_load_meta(project_t *raw, meta_category_t category, i32 index) {
	for (i32 i = 0; raw->metas != NULL && i < raw->metas->length; ++i) {
		meta_t *m = raw->metas->buffer[i];
		if (m->category == category && m->index == index && !meta_is_empty(m)) {
			return meta_copy(m);
		}
	}
	return NULL;
}

void project_format_load_layers_and_objects(project_t *raw) {
	for (i32 i = 0; i < g_project->_->layers->length; ++i) {
		g_project->_->layers->buffer[i]->meta = project_format_load_meta(raw, META_CATEGORY_LAYER, i);
	}
	for (i32 i = 0; i < g_project->_->paint_objects->length; ++i) {
		meta_object_set(g_project->_->paint_objects->buffer[i], project_format_load_meta(raw, META_CATEGORY_OBJECT, i));
	}
}
