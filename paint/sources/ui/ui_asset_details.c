#include "../global.h"

#define UI_ASSET_DETAILS_MIXED ((i32)0x80000000)

static meta_category_t ui_asset_details_category = META_CATEGORY_TEXTURE;
static any_array_t    *ui_asset_details_items    = NULL;
static char           *ui_asset_details_input    = "";
static char           *ui_asset_details_name     = "";
static i32             ui_asset_details_ids[4];
static bool            ui_asset_details_had_mixed[4]; // A field that started mixed keeps its Mixed entry in the combo
static i32             ui_asset_details_last_btp   = BTP_NONE;
static any_array_t    *ui_asset_details_combo_prev = NULL; // Metadata from before the first change through the open combo
static i32_array_t    *ui_asset_details_hints      = NULL; // Last known index of each item: a selection of hundreds is looked up many times a frame

static string_array_t *ui_asset_details_tag_list  = NULL;
static i32_array_t    *ui_asset_details_tag_have  = NULL;
static u64             ui_asset_details_tag_hash  = 0;
static i32             ui_asset_details_tag_frame = -1;
static bool            ui_asset_details_tag_valid = false;

static i32 ui_asset_details_count() {
	return ui_asset_details_items != NULL ? ui_asset_details_items->length : 0;
}

static bool ui_asset_details_multi() {
	return ui_asset_details_count() > 1;
}

static i32 ui_asset_details_index(i32 i) {
	void *item = ui_asset_details_items->buffer[i];
	i32   hint = ui_asset_details_hints->buffer[i];
	if (hint >= 0 && hint < meta_count(ui_asset_details_category) && meta_item(ui_asset_details_category, hint) == item) {
		return hint;
	}
	hint                              = meta_item_index(ui_asset_details_category, item);
	ui_asset_details_hints->buffer[i] = hint;
	return hint;
}

static meta_t *ui_asset_details_peek(i32 i) {
	return meta_peek(ui_asset_details_category, ui_asset_details_index(i));
}

static meta_t *ui_asset_details_meta(i32 i) {
	return meta_get(ui_asset_details_category, ui_asset_details_index(i));
}

static void ui_asset_details_refresh() {
	for (i32 i = ui_asset_details_count() - 1; i >= 0; --i) {
		if (ui_asset_details_index(i) == -1) {
			array_splice(ui_asset_details_items, i, 1);
			i32_array_splice(ui_asset_details_hints, i, 1);
			if (ui_asset_details_combo_prev != NULL) {
				meta_free(ui_asset_details_combo_prev->buffer[i]);
				array_splice(ui_asset_details_combo_prev, i, 1);
			}
		}
	}
}

static i32 ui_asset_details_shared(i32 key, i32 def) {
	i32 v = meta_get_i32(ui_asset_details_peek(0), key, def);
	for (i32 i = 1; i < ui_asset_details_count(); ++i) {
		if (meta_get_i32(ui_asset_details_peek(i), key, def) != v) {
			return UI_ASSET_DETAILS_MIXED;
		}
	}
	return v;
}

// An unknown id is listed as `Unknown (n)` so it is kept. A field that started mixed keeps its Mixed entry: the indices of an open combo must not shift
static bool ui_asset_details_combo(i32 *value, string_array_t *ar, i32_array_t *ids, char *label, char *(*label_of)(i32), i32 id_slot) {
	i32 pos = i32_array_index_of(ids, *value);
	if (*value == UI_ASSET_DETAILS_MIXED) {
		ui_asset_details_had_mixed[id_slot] = true;
	}
	if (pos == -1 && *value != UI_ASSET_DETAILS_MIXED) {
		any_array_push(ar, label_of(*value));
		i32_array_push(ids, *value);
		pos = ids->length - 1;
	}
	if (ui_asset_details_had_mixed[id_slot]) {
		array_insert((any_array_t *)ar, 0, tr("Mixed"));
		i32_array_push(ids, 0);
		for (i32 i = ids->length - 1; i > 0; --i) {
			ids->buffer[i] = ids->buffer[i - 1];
		}
		ids->buffer[0] = UI_ASSET_DETAILS_MIXED;
		pos            = *value == UI_ASSET_DETAILS_MIXED ? 0 : pos + 1;
	}
	ui_set_next_id((ui_id_t)&ui_asset_details_ids[id_slot]);
	ui_combo(&pos, ar, label, true, UI_ALIGN_LEFT, true);
	bool changed = ui_item_changed() && ids->buffer[pos] != *value &&
	               ids->buffer[pos] != UI_ASSET_DETAILS_MIXED; // Escape hands back the old value, Mixed again changes nothing
	if (changed) {
		*value = ids->buffer[pos];
	}
	array_free(ar);
	free(ar);
	array_free(ids);
	free(ids);
	return changed;
}

static any_array_t *ui_asset_details_snapshot() {
	any_array_t *prev = any_array_create(0);
	for (i32 i = 0; i < ui_asset_details_count(); ++i) {
		any_array_push(prev, meta_copy(ui_asset_details_peek(i)));
	}
	return prev;
}

static bool ui_asset_details_same(meta_t *a, meta_t *b) {
	i32 na = a != NULL && a->tags != NULL ? a->tags->length : 0;
	i32 nb = b != NULL && b->tags != NULL ? b->tags->length : 0;
	if (na != nb) {
		return false;
	}
	for (i32 i = 0; i < na; ++i) {
		if (!string_equals(a->tags->buffer[i], b->tags->buffer[i])) {
			return false;
		}
	}
	i32 keys[] = {META_BAKE_TYPE, META_ENCODING, META_OBJECT, META_TILE};
	for (i32 i = 0; i < 4; ++i) {
		if (meta_get_i32(a, keys[i], -1) != meta_get_i32(b, keys[i], -1)) {
			return false;
		}
	}
	return true;
}

static void ui_asset_details_push_edit(any_array_t *prev) {
	history_group_begin();
	for (i32 i = 0; i < prev->length; ++i) {
		if (ui_asset_details_same(prev->buffer[i], ui_asset_details_peek(i))) {
			meta_free(prev->buffer[i]);
		}
		else {
			history_edit_meta(ui_asset_details_category, ui_asset_details_index(i), prev->buffer[i]);
		}
	}
	history_group_end();
	array_delete(prev);
}

// A combo with a search bar hands over a value per key while open and the old one on Escape: the undo step waits until it closes
static void ui_asset_details_combo_edit() {
	if (ui_asset_details_combo_prev == NULL) {
		ui_asset_details_combo_prev = ui_asset_details_snapshot();
	}
}

static void ui_asset_details_combo_commit() {
	if (ui_asset_details_combo_prev == NULL || g_ui->combo_selected_id != 0) {
		return;
	}
	any_array_t *prev           = ui_asset_details_combo_prev;
	ui_asset_details_combo_prev = NULL;
	for (i32 i = 0; i < prev->length; ++i) {
		i32 btp = meta_get_i32(ui_asset_details_peek(i), META_BAKE_TYPE, BTP_NONE);
		if (btp != meta_get_i32(prev->buffer[i], META_BAKE_TYPE, BTP_NONE)) {
			ui_asset_details_last_btp = btp;
		}
	}
	ui_asset_details_push_edit(prev);
}

static bool ui_asset_details_has_name() {
	return ui_asset_details_category == META_CATEGORY_MATERIAL || ui_asset_details_category == META_CATEGORY_BRUSH;
}

static char *ui_asset_details_current_name() {
	if (ui_asset_details_category == META_CATEGORY_MATERIAL) {
		return g_project->_->materials->buffer[ui_asset_details_index(0)]->canvas->name;
	}
	return g_project->_->brushes->buffer[ui_asset_details_index(0)]->canvas->name;
}

static void ui_asset_details_commit_name() {
	if (!ui_asset_details_has_name()) {
		return;
	}
	i32  index   = ui_asset_details_index(0);
	bool renamed = ui_asset_details_category == META_CATEGORY_MATERIAL ? slot_material_rename(g_project->_->materials->buffer[index], ui_asset_details_name)
	                                                                   : slot_brush_rename(g_project->_->brushes->buffer[index], ui_asset_details_name);
	if (renamed) {
		base_redraw_ui();
		ui_nodes_hwnd->redraws = 2;
	}
	ui_asset_details_name = string_copy(ui_asset_details_current_name());
}

static void ui_asset_details_draw_name() {
	ui_id_t name_id = ui_widget_id(&ui_asset_details_name, UI_ID_TEXT);
	if (g_ui->text_selected_id != name_id) {
		ui_asset_details_name = ui_asset_details_current_name();
	}
	ui_set_next_id((ui_id_t)&ui_asset_details_name);
	ui_text_input(&ui_asset_details_name, tr("Name"), UI_ALIGN_LEFT, true, false);
	if (ui_item_changed()) { // The field hands over its text only when the edit ends
		ui_asset_details_commit_name();
	}
}

static void ui_asset_details_tags_update() {
	if (ui_asset_details_tag_valid && ui_asset_details_tag_frame == g_context->frame) {
		return;
	}
	u64 hash = 0xcbf29ce484222325ull ^ (u64)ui_asset_details_count();
	for (i32 i = 0; i < ui_asset_details_count(); ++i) {
		hash = ui_asset_tags_hash(ui_asset_details_peek(i), hash);
	}
	ui_asset_details_tag_frame = g_context->frame;
	if (ui_asset_details_tag_valid && ui_asset_details_tag_hash == hash) {
		return;
	}
	for (i32 i = 0; ui_asset_details_tag_list != NULL && i < ui_asset_details_tag_list->length; ++i) {
		free(ui_asset_details_tag_list->buffer[i]);
	}
	array_delete(ui_asset_details_tag_list);
	array_delete(ui_asset_details_tag_have);
	ui_asset_details_tag_list = string_array_create(0);
	ui_asset_details_tag_have = i32_array_create(0);
	string_array_t *lower     = string_array_create(0);
	i32_array_t    *last_item = i32_array_create(0);
	for (i32 i = 0; i < ui_asset_details_count(); ++i) {
		meta_t *m = ui_asset_details_peek(i);
		for (i32 j = 0; m != NULL && m->tags != NULL && j < m->tags->length; ++j) {
			char *t = m->tags->buffer[j];
			char *l = meta_lower_tmp(t);
			i32   k = string_array_index_of(lower, l);
			if (k < 0) {
				char *copy = malloc(strlen(t) + 1);
				strcpy(copy, t);
				string_array_push(ui_asset_details_tag_list, copy);
				string_array_push(lower, l);
				i32_array_push(ui_asset_details_tag_have, 0);
				i32_array_push(last_item, -1);
				k = lower->length - 1;
			}
			if (last_item->buffer[k] != i) {
				last_item->buffer[k] = i;
				ui_asset_details_tag_have->buffer[k]++;
			}
		}
	}
	array_delete(lower);
	array_delete(last_item);
	ui_asset_details_tag_hash  = hash;
	ui_asset_details_tag_valid = true;
}

static i32 ui_asset_details_tag_count() {
	ui_asset_details_tags_update();
	return ui_asset_details_tag_list->length;
}

static void ui_asset_details_set_tag(char *tag, bool add) {
	any_array_t *prev = ui_asset_details_snapshot();
	for (i32 i = 0; i < ui_asset_details_count(); ++i) {
		if (add) {
			meta_add_tag(ui_asset_details_meta(i), tag);
		}
		else {
			meta_remove_tag(ui_asset_details_peek(i), tag);
		}
	}
	ui_asset_details_push_edit(prev);
	ui_asset_details_tag_valid = false;
	base_redraw_ui();
}

static void ui_asset_details_draw_tags() {
	ui_text(tr("Tags"), UI_ALIGN_LEFT, 0x00000000);

	ui_asset_details_tags_update();
	string_array_t *tags = ui_asset_details_tag_list;
	i32             n    = ui_asset_details_count();
	char           *edit = NULL;
	bool            add  = false;
	for (i32 i = 0; i < tags->length; ++i) {
		char *t    = tags->buffer[i];
		i32   have = ui_asset_details_tag_have->buffer[i];
		if (have == n) {
			f32_array_t *row = f32_array_create_from_raw_tmp(
			    (f32[]){
			        7 / 8.0,
			        1 / 8.0,
			    },
			    2);
			ui_row(row);
			ui_text(t, UI_ALIGN_LEFT, 0x00000000);
		}
		else {
			f32_array_t *row = f32_array_create_from_raw_tmp(
			    (f32[]){
			        6 / 8.0,
			        1 / 8.0,
			        1 / 8.0,
			    },
			    3);
			ui_row(row);
			i32 text_col      = g_theme->TEXT_COL;
			g_theme->TEXT_COL = g_theme->LABEL_COL;
			ui_text(string_tmp("%s (%d/%d)", t, have, n), UI_ALIGN_LEFT, 0x00000000);
			g_theme->TEXT_COL = text_col;
			if (ui_button(tr("+"), UI_ALIGN_CENTER, "")) {
				edit = t;
				add  = true;
			}
			if (g_ui->is_hovered) {
				ui_tooltip(tr("Add to all"));
			}
		}
		if (ui_button(tr("X"), UI_ALIGN_CENTER, "")) {
			edit = t;
			add  = false;
		}
	}
	if (edit != NULL) {
		char *tag = string_copy(edit); // The tag list is rebuilt
		ui_asset_details_set_tag(tag, add);
		free(tag);
	}

	f32_array_t *row = f32_array_create_from_raw_tmp(
	    (f32[]){
	        2 / 3.0,
	        1 / 3.0,
	    },
	    2);
	ui_row(row);
	ui_text_input(&ui_asset_details_input, tr("Tag"), UI_ALIGN_LEFT, true, false);
	if (ui_icon_button(tr("Add"), ICON_PLUS, UI_ALIGN_CENTER) || g_ui->is_return_down) {
		if (!string_equals(ui_asset_details_input, "")) {
			ui_asset_details_set_tag(ui_asset_details_input, true);
			ui_asset_details_input = "";
		}
	}
}

// Value of a field after a combo: the picked value when the combo changed it, else the item's own value
static i32 ui_asset_details_pick(i32 picked, i32 shown, i32 own) {
	return picked != shown ? picked : own;
}

static void ui_asset_details_draw_bake() {
	i32 n       = ui_asset_details_count();
	i32 baked_n = 0;
	for (i32 i = 0; i < n; ++i) {
		baked_n += meta_get_i32(ui_asset_details_peek(i), META_BAKE_TYPE, BTP_NONE) != BTP_NONE ? 1 : 0;
	}
	bool mixed = baked_n > 0 && baked_n < n;
	bool baked = baked_n == n;
	bool prev  = baked;
	if (mixed) {
		f32_array_t *row = f32_array_create_from_raw_tmp(
		    (f32[]){
		        2 / 3.0,
		        1 / 3.0,
		    },
		    2);
		ui_row(row);
	}
	ui_check(&baked, tr("Bake Texture"), "");
	if (mixed) {
		i32 text_col      = g_theme->TEXT_COL;
		g_theme->TEXT_COL = g_theme->LABEL_COL;
		ui_text(tr("Mixed"), UI_ALIGN_RIGHT, 0x00000000);
		g_theme->TEXT_COL = text_col;
	}
	if (baked != prev) {
		any_array_t *before = ui_asset_details_snapshot();
		i32          t      = ui_asset_details_last_btp != BTP_NONE ? ui_asset_details_last_btp : BTP_AO;
		for (i32 i = 0; i < n; ++i) {
			if (!baked) {
				meta_clear_bake(ui_asset_details_peek(i));
			}
			else if (meta_get_i32(ui_asset_details_peek(i), META_BAKE_TYPE, BTP_NONE) == BTP_NONE) {
				meta_set_bake(ui_asset_details_meta(i), t, asset_bake_default_encoding(t), -1, -1);
			}
		}
		ui_asset_details_push_edit(before);
		return;
	}
	if (!baked) {
		return;
	}
	i32 btp  = ui_asset_details_shared(META_BAKE_TYPE, BTP_NONE);
	i32 enc  = ui_asset_details_shared(META_ENCODING, AE_NONE);
	i32 obj  = ui_asset_details_shared(META_OBJECT, -1);
	i32 tile = ui_asset_details_shared(META_TILE, -1);

	string_array_t *ar  = any_array_create(0);
	i32_array_t    *ids = i32_array_create(0);
	for (i32 i = 0; i < asset_bake_type_count(); ++i) {
		any_array_push(ar, asset_bake_type_label(asset_bake_type_at(i)));
		i32_array_push(ids, asset_bake_type_at(i));
	}
	i32 new_btp = btp;
	if (ui_asset_details_combo(&new_btp, ar, ids, tr("Type"), &asset_bake_type_label, 0)) {
		// A type change refills the encoding only, each item keeps its Object and Tile so a changing type (typed search) never loses them
		ui_asset_details_combo_edit();
		for (i32 i = 0; i < n; ++i) {
			meta_t *m = ui_asset_details_meta(i);
			meta_set_bake(m, new_btp, asset_bake_default_encoding(new_btp), meta_get_i32(m, META_OBJECT, -1), meta_get_i32(m, META_TILE, -1));
		}
		return;
	}

	// Object, Any first, then the paint objects by paint_id
	ar  = any_array_create(0);
	ids = i32_array_create(0);
	any_array_push(ar, tr("Any"));
	i32_array_push(ids, -1);
	for (i32 i = 0; i < g_project->_->paint_objects->length; ++i) {
		mesh_object_t *o = g_project->_->paint_objects->buffer[i];
		if (o->paint_id > 0 && o->data->index_array->length > 0) { // Like the layer object combo, no empty group objects (Root)
			any_array_push(ar, o->base->name);
			i32_array_push(ids, o->paint_id);
		}
	}
	i32  new_obj = obj;
	bool changed = ui_asset_details_combo(&new_obj, ar, ids, tr("Object"), &asset_unknown_label, 1);

	// Encoding
	ar  = any_array_create(0);
	ids = i32_array_create(0);
	for (i32 e = AE_COLOR; e <= AE_NORMAL; ++e) {
		any_array_push(ar, asset_encoding_label(e));
		i32_array_push(ids, e);
	}
	i32 new_enc = enc;
	changed     = ui_asset_details_combo(&new_enc, ar, ids, tr("Encoding"), &asset_encoding_label, 2) || changed;

	// Tile, only in UDIM projects, Any first, then the project tiles
	i32 new_tile = tile;
	if (util_udim_active()) {
		ar  = any_array_create(0);
		ids = i32_array_create(0);
		any_array_push(ar, tr("Any"));
		i32_array_push(ids, -1);
		for (i32 i = 0; i < util_udim_count(); ++i) {
			any_array_push(ar, string_tmp("%d", util_udim_tile(i)));
			i32_array_push(ids, util_udim_tile(i));
		}
		changed = ui_asset_details_combo(&new_tile, ar, ids, tr("Tile"), &asset_unknown_label, 3) || changed;
	}

	// Only the changed fields are written, the others keep each item's value
	if (changed) {
		ui_asset_details_combo_edit();
		for (i32 i = 0; i < n; ++i) {
			meta_t *m = ui_asset_details_meta(i);
			meta_set_bake(m, meta_get_i32(m, META_BAKE_TYPE, BTP_NONE), ui_asset_details_pick(new_enc, enc, meta_get_i32(m, META_ENCODING, AE_NONE)),
			              ui_asset_details_pick(new_obj, obj, meta_get_i32(m, META_OBJECT, -1)),
			              ui_asset_details_pick(new_tile, tile, meta_get_i32(m, META_TILE, -1)));
		}
	}
}

static i32 ui_asset_details_height() {
	i32 mh = 320;
	if (ui_asset_details_category == META_CATEGORY_TEXTURE) {
		mh = 460;
	}
	else if (ui_asset_details_has_name()) {
		mh = 360;
	}
	i32 tags = ui_asset_details_tag_count();
	f32 row  = (UI_ELEMENT_H() + UI_ELEMENT_OFFSET()) / (f32)UI_SCALE();
	if (tags > 2) {
		mh += math_ceil((tags - 2) * row);
	}
	if (ui_asset_details_multi() && !ui_asset_details_has_name()) {
		mh += math_ceil(row);
	}
	i32 max = math_floor(iron_window_height() / (f32)UI_SCALE()) - 20;
	return mh < max ? mh : max;
}

static void ui_asset_details_draw_count() {
	any_map_t *vars = any_map_create();
	any_map_set(vars, "count", string_tmp("%d", ui_asset_details_count()));
	ui_text(vtr("{count} items", vars), UI_ALIGN_LEFT, 0x00000000);
	map_free(vars);
}

static void ui_asset_details_box_draw() {
	ui_asset_details_refresh();
	if (ui_asset_details_count() == 0) {
		ui_asset_details_combo_prev = NULL;
		ui_box_hide();
		return;
	}
	ui_box_modalh = ui_asset_details_height();
	if (ui_asset_details_multi()) {
		ui_asset_details_draw_count();
	}
	else if (ui_asset_details_has_name()) {
		ui_asset_details_draw_name();
	}
	ui_asset_details_draw_tags();
	if (ui_asset_details_category == META_CATEGORY_TEXTURE) {
		ui_asset_details_draw_bake();
		ui_asset_details_combo_commit();
	}
	ui_end_element();
	if (ui_icon_button(tr("OK"), ICON_CHECK, UI_ALIGN_CENTER)) {
		ui_box_hide();
	}
}

// The dialog can close before the next draw commits a combo closed with Enter
static void ui_asset_details_on_hide() {
	ui_asset_details_refresh();
	ui_asset_details_combo_commit();
	// A field left in edit mode keeps is_typing set, which blocks the undo and redo shortcuts
	if (g_ui->text_selected_id != 0) {
		ui_deselect_text(g_ui);
		g_ui->submit_text_id    = 0;
		g_ui->text_to_submit[0] = '\0';
	}
}

void ui_asset_details_show(meta_category_t category, i32 index) {
	void *item = meta_item(category, index);
	if (item == NULL) {
		return;
	}
	any_array_t *selected = asset_selection_contains(category, item) ? asset_selection_get_tray_order(category) : NULL;
	any_array_t *items    = any_array_create(0);
	for (i32 i = 0; selected != NULL && i < selected->length; ++i) {
		if (category != META_CATEGORY_FONT || meta_item_index(category, selected->buffer[i]) > 0) { // The built-in font is not saved
			any_array_push(items, selected->buffer[i]);
		}
	}
	array_delete(selected);
	if (items->length == 0) {
		any_array_push(items, item);
	}
	array_delete(ui_asset_details_items);
	ui_asset_details_items = items;
	array_delete(ui_asset_details_hints);
	ui_asset_details_hints = i32_array_create(0);
	for (i32 i = 0; i < items->length; ++i) {
		i32_array_push(ui_asset_details_hints, -1);
	}
	ui_asset_details_tag_valid  = false;
	ui_asset_details_category   = category;
	ui_asset_details_combo_prev = NULL;
	ui_asset_details_input      = "";
	ui_asset_details_name       = "";
	for (i32 i = 0; i < 4; ++i) {
		ui_asset_details_had_mixed[i] = false;
	}
	ui_box_show_custom(&ui_asset_details_box_draw, 400, ui_asset_details_height(), &ui_asset_details_on_hide, true, tr("Details"));
}
