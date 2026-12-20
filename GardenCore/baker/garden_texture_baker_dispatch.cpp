/**************************************************************************/
/*  garden_texture_baker_dispatch.cpp                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "garden_texture_baker.h"

#include "baker_anim_gpak.h"
#include "baker_animation_batch.h"
#include "baker_audio_batch.h"
#include "baker_cubemap_layer.h"
#include "baker_dds_batch.h"
#include "baker_dds_codec.h"
#include "baker_far_shadow_raster.h"
#include "baker_gpak_writer.h"
#include "baker_hair_strands.h"
#include "baker_hex_tiling.h"
#include "baker_hlod_layers_pack.h"
#include "baker_nif_converter.h"
#include "baker_npc_rig_batch.h"
#include "baker_openpbr_heights.h"
#include "baker_openpbr_slots.h"
#include "baker_palette_atlas.h"
#include "baker_palette_bake.h"
#include "baker_resource_batch.h"
#include "baker_scene_emitter.h"
#include "baker_skin_tint.h"
#include "baker_skin_tint_batch.h"
#include "baker_vertex_occlusion.h"
#include "baker_worldspace_batch.h"

Array GardenTextureBaker::bake_dds_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_dds_stex_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_openpbr_heights_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_openpbr_heights_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_openpbr_slots_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_openpbr_slots_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_openpbr_haze_retro_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_openpbr_haze_retro_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_mesh_scenes_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_mesh_scenes_batch(p_specs, p_writer);
}

Array GardenTextureBaker::bake_nif_batch_to_gpak(const String &p_radicle_lib_path, const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_nif_batch_to_gpak(p_radicle_lib_path, p_specs, p_writer);
}

Dictionary GardenTextureBaker::bake_npc_rigs_batch(const String &p_radicle_lib_path, const TypedArray<Dictionary> &p_specs, int p_max_threads) {
	return GardenBaker::execute_npc_rigs_batch(p_radicle_lib_path, p_specs, p_max_threads);
}

Dictionary GardenTextureBaker::bake_worldspace_cells_batch(const Dictionary &p_spec) {
	return GardenBaker::execute_worldspace_cells_batch(p_spec);
}

Array GardenTextureBaker::bake_skin_tint_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_skin_tint_batch(_get_active_backend(), p_specs, p_writer);
}

PackedFloat32Array GardenTextureBaker::bake_vertex_occlusion(
		const PackedVector3Array &p_positions,
		const PackedVector3Array &p_normals,
		const PackedInt32Array &p_indices,
		const Dictionary &p_options) {
	return GardenBaker::bake_vertex_occlusion(p_positions, p_normals, p_indices, p_options);
}

Array GardenTextureBaker::bake_vertex_occlusion_batch(const Array &p_specs) {
	return GardenBaker::bake_vertex_occlusion_batch(p_specs);
}

Array GardenTextureBaker::detect_hex_lattice_batch(const Array &p_specs) {
	return GardenBaker::execute_hex_lattice_batch(p_specs);
}

Dictionary GardenTextureBaker::pack_ba2_audio_batch_to_gpak(
		const String &p_radicle_lib_path,
		const PackedStringArray &p_ba2_paths,
		const Dictionary &p_options,
		const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_ba2_audio_batch(p_radicle_lib_path, p_ba2_paths, p_options, p_writer);
}

Dictionary GardenTextureBaker::pack_resources_batch_to_gpak(
		const PackedStringArray &p_virtual_paths,
		const Array &p_resources,
		const Ref<GpakWriter> &p_writer,
		int p_compression_mode,
		int p_saver_flags) {
	return GardenBaker::execute_resources_batch(p_virtual_paths, p_resources, p_writer, p_compression_mode, p_saver_flags);
}

Dictionary GardenTextureBaker::pack_gpak_batch_v1(
		const Array &p_entries,
		const String &p_output_path,
		const Dictionary &p_options) {
	return GardenBaker::execute_gpak_batch_v1(p_entries, p_output_path, p_options);
}

Dictionary GardenTextureBaker::pack_animation_batch_to_gpak(
		const PackedStringArray &p_virtual_paths,
		const Array &p_items,
		const Ref<GpakWriter> &p_writer,
		int p_compression_mode) {
	return GardenBaker::execute_animation_batch(p_virtual_paths, p_items, p_writer, p_compression_mode);
}

Dictionary GardenTextureBaker::pack_animation_batch_to_gpak_v1(
		const Array &p_entries,
		const String &p_output_path,
		const Dictionary &p_options) {
	return GardenBaker::execute_animation_batch_to_gpak_v1(p_entries, p_output_path, p_options);
}

Dictionary GardenTextureBaker::pack_palette_atlas_v1(const Dictionary &p_spec) {
	return GardenBaker::pack_palette_atlas_v1(p_spec);
}

Array GardenTextureBaker::palette_bake_batch(const Array &p_specs) {
	return GardenBaker::palette_bake_batch(p_specs);
}

Array GardenTextureBaker::composite_tint_layers_batch(const Array &p_specs) {
	return GardenBaker::composite_tint_layers_batch(p_specs);
}

PackedFloat64Array GardenTextureBaker::dds_mean_rgb(const PackedByteArray &p_dds, int p_size_cap) {
	PackedFloat64Array mean;
	double rgb[3];
	if (!p_dds.is_empty() && GardenBaker::dds_mean_rgb8(p_dds, p_size_cap, rgb)) {
		mean.push_back(rgb[0]);
		mean.push_back(rgb[1]);
		mean.push_back(rgb[2]);
	}
	return mean;
}

PackedByteArray GardenTextureBaker::apply_rgb_luts(const PackedByteArray &p_pixels, const PackedByteArray &p_luts) {
	return GardenBaker::apply_rgb_luts(p_pixels, p_luts);
}

PackedByteArray GardenTextureBaker::bake_cubemap_layer(
		const PackedByteArray &p_rgba,
		int p_width,
		int p_height,
		const PackedFloat64Array &p_layer,
		int p_layer_width,
		int p_layer_height,
		bool p_chain) {
	return GardenBaker::bake_cubemap_layer(p_rgba, p_width, p_height, p_layer, p_layer_width, p_layer_height, p_chain);
}

PackedByteArray GardenTextureBaker::bake_cubemap_atlas_layer(
		const PackedByteArray &p_rgba,
		const PackedFloat64Array &p_layer,
		const Dictionary &p_spec) {
	GardenBaker::CubemapAtlasLayerArgs args;
	args.layer_width = int(p_spec.get("layer_width", 0));
	args.layer_height = int(p_spec.get("layer_height", 0));
	args.diffuse_width = int(p_spec.get("diffuse_width", 0));
	args.atlas_width = int(p_spec.get("atlas_width", 0));
	args.atlas_height = int(p_spec.get("atlas_height", 0));
	args.source_levels = p_spec.get("source_levels", PackedInt32Array());
	args.source_uvs = p_spec.get("source_uvs", PackedFloat32Array());
	args.clamp = bool(p_spec.get("clamp", false));
	return GardenBaker::bake_cubemap_atlas_layer(p_rgba, p_layer, args);
}

Dictionary GardenTextureBaker::far_shadow_raster_region(const Dictionary &p_spec) {
	GardenBaker::FarShadowRasterRequest request;
	request.positions = p_spec.get("positions", PackedFloat32Array());
	request.mesh_triangle_counts = p_spec.get("mesh_triangle_counts", PackedInt32Array());
	request.placement_meshes = p_spec.get("placement_meshes", PackedInt32Array());
	request.matrices = p_spec.get("matrices", PackedFloat64Array());
	request.min_cell_x = int(p_spec.get("min_cell_x", 0));
	request.min_cell_y = int(p_spec.get("min_cell_y", 0));
	request.max_cell_x = int(p_spec.get("max_cell_x", 0));
	request.max_cell_y = int(p_spec.get("max_cell_y", 0));
	request.cell_metres = double(p_spec.get("cell_metres", 0.0));
	request.texel_metres = double(p_spec.get("texel_metres", 0.0));
	request.texels_per_cell = int(p_spec.get("texels_per_cell", 0));
	request.sub_samples = int(p_spec.get("sub_samples", 0));
	request.spacing = double(p_spec.get("spacing", 0.0));
	request.tests = p_spec.get("tests", Dictionary());
	return GardenBaker::far_shadow_raster_region(request);
}

Dictionary GardenTextureBaker::bake_hair_strands_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_hair_strands_v1(p_spec);
}

Dictionary GardenTextureBaker::bake_hlod_layers_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_hlod_layers_v1(p_spec);
}
