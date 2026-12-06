#include "../global.h"

// UV Islands: one output, Value, with the uv islands of the objects and tiles the layer being painted covers. Sampled at the same uv as the
// Slot Texture node (the atlas uv in udim projects), the maps are hidden (_texuvislands and friends, uniforms.c).
// Output: Mask is 1 inside the islands, ID is the ordered island id n / count (object order, then discovery order; unique over all objects and tiles).
// Border (default off) with Width (texels, only used with Border on) keeps only a band of Width texels inside every island along its outline
// (touching islands each get their own): Mask + Border is 0 / 1, ID + Border is the island id on the band. 0 outside in every mode, hard edges.
// Mask is sampled linearly, the ids from the nearest texel (ids never blend), so Edge Detect on ID also finds the border between islands that touch.

enum {
	UV_ISLANDS_BUTTON_OUTPUT = 0,
	UV_ISLANDS_BUTTON_BORDER = 1,
	UV_ISLANDS_BUTTON_WIDTH  = 2,
};

enum {
	UV_ISLANDS_OUTPUT_MASK = 0,
	UV_ISLANDS_OUTPUT_ID   = 1,
};

#define UV_ISLANDS_WIDTH_MAX 32

static i32 uv_islands_node_border_width(ui_node_t *node) {
	if (node->buttons->buffer[UV_ISLANDS_BUTTON_BORDER]->default_value->buffer[0] == 0.0) {
		return 0;
	}
	i32 w = (i32)node->buttons->buffer[UV_ISLANDS_BUTTON_WIDTH]->default_value->buffer[0];
	return w < 1 ? 1 : w > UV_ISLANDS_WIDTH_MAX ? UV_ISLANDS_WIDTH_MAX : w;
}

// Value of the node: the map of the Output and Border settings, read at the atlas uv (the ids at the nearest texel)
char *uv_islands_node_value(ui_node_t *node, ui_node_socket_t *socket) {
	bool  ids      = (i32)node->buttons->buffer[UV_ISLANDS_BUTTON_OUTPUT]->default_value->buffer[0] == UV_ISLANDS_OUTPUT_ID;
	i32   border   = uv_islands_node_border_width(node);
	char *tex_name = ids ? (border > 0 ? string_tmp("texuvislandborderid_%d", border) : "texuvislandid")
	                     : (border > 0 ? string_tmp("texuvislandborder_%d", border) : "texuvislands");
	uv_islands_want();
	if (ids) {
		uv_islands_want_id();
	}
	if (border > 0) {
		uv_islands_want_border(border, ids);
	}
	node_shader_context_add_elem(parser_material_kong->context, "tex", "short2norm");
	node_shader_add_texture(parser_material_kong, tex_name, string_tmp("_%s", tex_name));

	char *store   = parser_material_store_var_name(node);
	char *uv_name = parser_material_tex_coord;
	if (parser_material_tex_coord_atlas != NULL) {
		parser_material_write(parser_material_kong, string_tmp("float2 %s_atlas = %s;", store, make_texcoord_atlas_uv(parser_material_kong)));
		uv_name = string_tmp("%s_atlas", store);
	}
	if (ids) {
		node_shader_add_constant(parser_material_kong, string_tmp("float2 %s_size", tex_name), string_tmp("_size(_%s)", tex_name));
		parser_material_write(parser_material_kong, string_tmp("float2 %s_uv = (floor(%s.xy * constants.%s_size) + float2(0.5, 0.5)) / constants.%s_size;",
		                                                       store, uv_name, tex_name, tex_name));
		uv_name = string_tmp("%s_uv", store);
	}
	char *xy = ids ? "" : ".xy";
	if (parser_material_is_frag) {
		parser_material_write(parser_material_kong, string_tmp("float %s_v = sample(%s, sampler_linear, %s%s).r;", store, tex_name, uv_name, xy));
	}
	else {
		parser_material_write(parser_material_kong, string_tmp("float %s_v = sample_lod(%s, sampler_linear, %s%s, 0.0).r;", store, tex_name, uv_name, xy));
	}
	return string_tmp("%s_v", store);
}

void uv_islands_node_init() {
	char      *output_data         = string_tmp("%s\n%s", _tr("Mask"), _tr("ID"));
	ui_node_t *uv_islands_node_def = ui_node_create(
	    (ui_node_t){.id      = 0,
	                .name    = _tr("UV Islands"),
	                .type    = "TEX_UV_ISLANDS",
	                .x       = 0,
	                .y       = 0,
	                .color   = 0xff4982a0,
	                .inputs  = any_array_create_from_raw((void *[]){}, 0),
	                .outputs = any_array_create_from_raw(
	                    (void *[]){
	                        ui_node_socket_create((ui_node_socket_t){.id            = 0,
	                                                                 .node_id       = 0,
	                                                                 .name          = _tr("Value"),
	                                                                 .type          = "VALUE",
	                                                                 .color         = 0xffa1a1a1,
	                                                                 .default_value = f32_array_create_x(1.0),
	                                                                 .min           = 0.0,
	                                                                 .max           = 1.0,
	                                                                 .precision     = 100,
	                                                                 .display       = 0}),
	                    },
	                    1),
	                .buttons = any_array_create_from_raw(
	                    (void *[]){
	                        ui_node_button_create((ui_node_button_t){.name          = _tr("Output"),
	                                                                 .type          = "ENUM",
	                                                                 .output        = 0,
	                                                                 .default_value = f32_array_create_x(0),
	                                                                 .data          = u8_array_create_from_string(output_data),
	                                                                 .min           = 0.0,
	                                                                 .max           = 1.0,
	                                                                 .precision     = 100,
	                                                                 .height        = 0}),
	                        ui_node_button_create((ui_node_button_t){.name          = _tr("Border"),
	                                                                 .type          = "BOOL",
	                                                                 .output        = -1,
	                                                                 .default_value = f32_array_create_x(0),
	                                                                 .data          = NULL,
	                                                                 .min           = 0.0,
	                                                                 .max           = 1.0,
	                                                                 .precision     = 100,
	                                                                 .height        = 0}),
	                        ui_node_button_create((ui_node_button_t){.name          = _tr("Width"),
	                                                                 .type          = "VALUE",
	                                                                 .output        = -1,
	                                                                 .default_value = f32_array_create_x(2),
	                                                                 .data          = NULL,
	                                                                 .min           = 1.0,
	                                                                 .max           = UV_ISLANDS_WIDTH_MAX,
	                                                                 .precision     = 1,
	                                                                 .height        = 0}),
	                    },
	                    3),
	                .width = 0,
	                .flags = 0});

	any_array_push(nodes_material_texture, uv_islands_node_def);
	any_map_set(parser_material_node_values, "TEX_UV_ISLANDS", uv_islands_node_value);
}
