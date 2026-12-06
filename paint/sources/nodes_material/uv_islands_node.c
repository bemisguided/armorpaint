#include "../global.h"

// UV Islands: white inside the uv islands of the objects and tiles the layer being painted covers, black elsewhere.
// Sampled at the same uv as the Slot Texture node (the atlas uv in udim projects), the map is hidden (_texuvislands, uniforms.c).
// Edge Detect or Distance on it give the border of the islands at any width.
// Border (setting, default off) with Width (texels): Color and Value return the border mask instead of the island mask, 1 on a band of Width
// texels inside every island along its outline (touching islands each get their own), 0 elsewhere, hard 0/1. Island ID is not affected.
// Island ID: n / count for island n of count (0 outside, ordered: object order, then discovery order), unique over all objects and tiles, read from the
// nearest texel (ids never blend), so Edge Detect on it also finds the border between islands that touch.

enum {
	UV_ISLANDS_BUTTON_BORDER = 0,
	UV_ISLANDS_BUTTON_WIDTH  = 1,
};

#define UV_ISLANDS_WIDTH_MAX 32

static i32 uv_islands_node_border_width(ui_node_t *node) {
	if (node->buttons->buffer[UV_ISLANDS_BUTTON_BORDER]->default_value->buffer[0] == 0.0) {
		return 0;
	}
	i32 w = (i32)node->buttons->buffer[UV_ISLANDS_BUTTON_WIDTH]->default_value->buffer[0];
	return w < 1 ? 1 : w > UV_ISLANDS_WIDTH_MAX ? UV_ISLANDS_WIDTH_MAX : w;
}

// Samples the mask, or the border mask of the node's Width when Border is on, once per node into <store>
static char *uv_islands_node_sample(ui_node_t *node) {
	i32   border   = uv_islands_node_border_width(node);
	char *tex_name = border > 0 ? string_tmp("texuvislandborder_%d", border) : "texuvislands";
	char *link     = border > 0 ? string_tmp("_texuvislandborder_%d", border) : "_texuvislands";
	if (border > 0) {
		uv_islands_want_border(border);
	}
	uv_islands_want();
	node_shader_context_add_elem(parser_material_kong->context, "tex", "short2norm");
	node_shader_add_texture(parser_material_kong, tex_name, link);

	char *store   = parser_material_store_var_name(node);
	char *uv_name = parser_material_tex_coord;
	if (parser_material_tex_coord_atlas != NULL) {
		parser_material_write(parser_material_kong, string_tmp("float2 %s_atlas = %s;", store, make_texcoord_atlas_uv(parser_material_kong)));
		uv_name = string_tmp("%s_atlas", store);
	}
	if (parser_material_is_frag) {
		parser_material_write(parser_material_kong, string_tmp("float4 %s = sample(%s, sampler_linear, %s.xy);", store, tex_name, uv_name));
	}
	else {
		parser_material_write(parser_material_kong, string_tmp("float4 %s = sample_lod(%s, sampler_linear, %s.xy, 0.0);", store, tex_name, uv_name));
	}
	return store;
}

char *uv_islands_node_vector(ui_node_t *node, ui_node_socket_t *socket) {
	// Already fetched by the Value output
	if (string_array_index_of(parser_material_parsed, parser_material_res_var_name(node, node->outputs->buffer[1])) >= 0) {
		return string_tmp("%s.rrr", parser_material_store_var_name(node));
	}
	return string_tmp("%s.rrr", uv_islands_node_sample(node));
}

// Island ID at the nearest texel of the map, once per node
static char *uv_islands_node_sample_id(ui_node_t *node) {
	uv_islands_want_id();
	node_shader_context_add_elem(parser_material_kong->context, "tex", "short2norm");
	node_shader_add_texture(parser_material_kong, "texuvislandid", "_texuvislandid");
	node_shader_add_constant(parser_material_kong, "float2 texuvislandid_size", "_size(_texuvislandid)");

	char *store   = string_tmp("%s_id", parser_material_store_var_name(node));
	char *uv_name = parser_material_tex_coord;
	if (parser_material_tex_coord_atlas != NULL) {
		parser_material_write(parser_material_kong, string_tmp("float2 %s_atlas = %s;", store, make_texcoord_atlas_uv(parser_material_kong)));
		uv_name = string_tmp("%s_atlas", store);
	}
	parser_material_write(parser_material_kong,
	                      string_tmp("float2 %s_uv = (floor(%s.xy * constants.texuvislandid_size) + float2(0.5, 0.5)) / constants.texuvislandid_size;", store,
	                                 uv_name));
	if (parser_material_is_frag) {
		parser_material_write(parser_material_kong, string_tmp("float %s = sample(texuvislandid, sampler_linear, %s_uv).r;", store, store));
	}
	else {
		parser_material_write(parser_material_kong, string_tmp("float %s = sample_lod(texuvislandid, sampler_linear, %s_uv, 0.0).r;", store, store));
	}
	return store;
}

char *uv_islands_node_value(ui_node_t *node, ui_node_socket_t *socket) {
	if (socket == node->outputs->buffer[2]) {
		return uv_islands_node_sample_id(node);
	}
	// Already fetched by the Color output
	if (string_array_index_of(parser_material_parsed, parser_material_res_var_name(node, node->outputs->buffer[0])) >= 0) {
		return string_tmp("%s.r", parser_material_store_var_name(node));
	}
	return string_tmp("%s.r", uv_islands_node_sample(node));
}

void uv_islands_node_init() {
	ui_node_t *uv_islands_node_def = ui_node_create((
	    ui_node_t){.id      = 0,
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
	                                                                .name          = _tr("Color"),
	                                                                .type          = "RGBA",
	                                                                .color         = 0xffc7c729,
	                                                                .default_value = f32_array_create_xyzw(0.0, 0.0, 0.0, 1.0),
	                                                                .min           = 0.0,
	                                                                .max           = 1.0,
	                                                                .precision     = 100,
	                                                                .display       = 0}),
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
	                       ui_node_socket_create((ui_node_socket_t){.id            = 0,
	                                                                .node_id       = 0,
	                                                                .name          = _tr("Island ID"),
	                                                                .type          = "VALUE",
	                                                                .color         = 0xffa1a1a1,
	                                                                .default_value = f32_array_create_x(0.0),
	                                                                .min           = 0.0,
	                                                                .max           = 1.0,
	                                                                .precision     = 100,
	                                                                .display       = 0}),
	                   },
	                   3),
	               .buttons = any_array_create_from_raw(
	                   (void *[]){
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
	                   2),
	               .width = 0,
	               .flags = 0});

	any_array_push(nodes_material_texture, uv_islands_node_def);
	any_map_set(parser_material_node_vectors, "TEX_UV_ISLANDS", uv_islands_node_vector);
	any_map_set(parser_material_node_values, "TEX_UV_ISLANDS", uv_islands_node_value);
}
