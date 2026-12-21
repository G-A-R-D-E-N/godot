/**************************************************************************/
/*  garden_texture_baker.h                                                */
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

#pragma once

#include "GardenCore/gpak/gpak_writer.h"
#include "baker_cpu_backend.h"
#include "baker_gpu_backend.h"
#include "baker_types.h"

#include "core/object/object.h"
#include "core/os/condition_variable.h"
#include "core/os/mutex.h"
#include "core/os/thread.h"
#include "core/templates/hash_map.h"
#include "core/variant/binder_common.h"
#include "core/variant/dictionary.h"
#include "core/variant/typed_array.h"

class GardenTextureBaker : public Object {
	GDCLASS(GardenTextureBaker, Object);

public:
	enum Backend {
		BACKEND_VULKAN_COMPUTE = GardenBaker::BACKEND_VULKAN_COMPUTE,
		BACKEND_CPU_FALLBACK = GardenBaker::BACKEND_CPU_FALLBACK,
	};

	enum BakeFormat {
		FORMAT_BC1 = GardenBaker::FORMAT_BC1,
		FORMAT_BC2 = GardenBaker::FORMAT_BC2,
		FORMAT_BC3 = GardenBaker::FORMAT_BC3,
		FORMAT_BC4 = GardenBaker::FORMAT_BC4,
		FORMAT_BC5 = GardenBaker::FORMAT_BC5,
		FORMAT_BC7 = GardenBaker::FORMAT_BC7,
		FORMAT_R16 = GardenBaker::FORMAT_R16,
		FORMAT_RGBA8 = GardenBaker::FORMAT_RGBA8,
		FORMAT_R32F = GardenBaker::FORMAT_R32F,
	};

	enum MipFlag {
		MIP_FLAG_NONE = GardenBaker::MIP_FLAG_NONE,
		MIP_FLAG_SRGB = GardenBaker::MIP_FLAG_SRGB,
		MIP_FLAG_NORMAL = GardenBaker::MIP_FLAG_NORMAL,
		MIP_FLAG_ALPHA_WEIGHTED = GardenBaker::MIP_FLAG_ALPHA_WEIGHTED,
		MIP_FLAG_SPECULAR_AA = GardenBaker::MIP_FLAG_SPECULAR_AA,
		MIP_FLAG_PRESERVE_ALPHA_COV = GardenBaker::MIP_FLAG_PRESERVE_ALPHA_COV,
		MIP_FLAG_PRESERVE_STORED_ALPHA = GardenBaker::MIP_FLAG_PRESERVE_STORED_ALPHA,
	};

private:
	struct BatchState {
		Vector<GardenBaker::BakeJob> jobs;
		Vector<GardenBaker::BakeJobResult> results;
		bool submitted = false;
		bool waiting = false;
		bool completed = false;
		Error status = OK;
	};

	static GardenTextureBaker *singleton;

	mutable Mutex state_mutex;
	mutable BinaryMutex batch_queue_mutex;
	ConditionVariable batch_queue_cv;
	ConditionVariable batch_done_cv;
	Vector<BatchState *> submitted_queue;
	Thread batch_thread;
	bool batch_thread_started = false;
	bool batch_thread_shutdown = false;

	GardenBaker::BakerGpuBackend gpu_backend;
	GardenBaker::BakerCpuBackend cpu_backend;
	GardenBaker::IBakerBackend *active_backend = nullptr;
	int vram_budget_mb = 512;
	int64_t next_batch_id = 1;
	HashMap<int64_t, BatchState *> batches;

	void ensure_backend_initialized() const;
	GardenBaker::IBakerBackend *_get_active_backend();
	static void _batch_thread_entry(void *p_userdata);
	void _batch_thread_loop();
	void _run_batch_now(BatchState *p_batch);

protected:
	static void _bind_methods();

public:
	static GardenTextureBaker *get_singleton() { return singleton; }
	static void register_project_settings();

	GardenTextureBaker();
	~GardenTextureBaker() override;

	Backend get_backend() const;
	String get_backend_name() const;
	bool is_gpu_available() const;
	int get_vram_budget_mb() const;
	void set_vram_budget_mb(int p_budget_mb);

	int64_t begin_batch();

	int32_t enqueue_pack_texture(int64_t p_batch_id, const Dictionary &p_spec);
	int32_t enqueue_normal_to_height(int64_t p_batch_id, const Dictionary &p_spec);

	int32_t enqueue_linear_mips_tail(
			int64_t p_batch_id,
			const PackedByteArray &p_rgba8_mip_chain,
			int p_width,
			int p_height,
			int p_mip_count,
			BakeFormat p_format);

	Error submit_batch(int64_t p_batch_id);
	Array wait_batch(int64_t p_batch_id);

	Array bake_dds_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer = Ref<GpakWriter>());
	Array bake_openpbr_heights_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer = Ref<GpakWriter>());
	Array bake_openpbr_slots_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer = Ref<GpakWriter>());
	Array bake_openpbr_haze_retro_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer = Ref<GpakWriter>());
	Array bake_mesh_scenes_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer = Ref<GpakWriter>());
	Array bake_nif_batch_to_gpak(const String &p_radicle_lib_path, const Array &p_specs, const Ref<GpakWriter> &p_writer = Ref<GpakWriter>());
	bool nif_batch_geometry_passes_supported() const;
	Dictionary bake_npc_rigs_batch(const String &p_radicle_lib_path, const TypedArray<Dictionary> &p_specs, int p_max_threads = 0);
	Dictionary bake_worldspace_cells_batch(const Dictionary &p_spec);
	Dictionary build_navmesh_scene(const Dictionary &p_spec);
	Array bake_skin_tint_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer = Ref<GpakWriter>());
	PackedFloat32Array bake_vertex_occlusion(
			const PackedVector3Array &p_positions,
			const PackedVector3Array &p_normals,
			const PackedInt32Array &p_indices,
			const Dictionary &p_options = Dictionary());
	Array bake_vertex_occlusion_batch(const Array &p_specs);
	Array detect_hex_lattice_batch(const Array &p_specs);
	Dictionary pack_animation_batch_to_gpak(
			const PackedStringArray &p_virtual_paths,
			const Array &p_items,
			const Ref<GpakWriter> &p_writer,
			int p_compression_mode = GpakWriter::COMPRESSION_ZSTD);
	Dictionary pack_animation_batch_to_gpak_v1(
			const Array &p_entries,
			const String &p_output_path = String(),
			const Dictionary &p_options = Dictionary());
	Dictionary compile_animation_clips_v1(const Array &p_entries, const Dictionary &p_options = Dictionary());
	Dictionary pack_palette_atlas_v1(const Dictionary &p_spec);
	Array palette_bake_batch(const Array &p_specs);
	Array composite_tint_layers_batch(const Array &p_specs);
	PackedByteArray apply_rgb_luts(const PackedByteArray &p_pixels, const PackedByteArray &p_luts);
	PackedFloat64Array dds_mean_rgb(const PackedByteArray &p_dds, int p_size_cap);
	PackedByteArray bake_cubemap_layer(
			const PackedByteArray &p_rgba,
			int p_width,
			int p_height,
			const PackedFloat64Array &p_layer,
			int p_layer_width,
			int p_layer_height,
			bool p_chain);
	PackedByteArray bake_cubemap_atlas_layer(
			const PackedByteArray &p_rgba,
			const PackedFloat64Array &p_layer,
			const Dictionary &p_spec);
	PackedFloat64Array emission_whole_moments(const PackedByteArray &p_rgba, int p_width, int p_height);
	PackedFloat64Array spec_full_layer(const PackedFloat32Array &p_smoothness, const PackedFloat64Array &p_weight);
	Dictionary spec_tint_group(
			const PackedByteArray &p_ss_rgba,
			int p_width,
			int p_height,
			const Array &p_parts,
			int p_diffuse_groups,
			double p_peak);
	Dictionary far_shadow_raster_region(const Dictionary &p_spec);
	Dictionary land_repair_saturated_tails(const Dictionary &p_spec);
	Array step_cloth_chains_batch(const Array &p_chains, int p_max_threads = 0);
	Dictionary tone_from_rgba8(
			const PackedByteArray &p_rgba,
			int p_width,
			int p_height,
			float p_alpha_threshold,
			int p_max_size,
			bool p_alpha_weighted,
			bool p_linear);
	PackedByteArray tone_opacity_remap_rgba8(const PackedByteArray &p_rgba, float p_low, float p_high);
	Dictionary select_quadtree_lod_batch(const Dictionary &p_spec);
	PackedInt32Array select_hlod_nodes_batch(const Dictionary &p_spec);
	Dictionary bake_sun_cookie(const Dictionary &p_spec);
	Dictionary bake_detail_mask_v1(const Dictionary &p_spec);
	Dictionary bake_ground_occlusion_v1(const Dictionary &p_spec);
	Dictionary bake_terrain_cell_v1(const Dictionary &p_spec);
	Dictionary find_air_pockets_v1(const Dictionary &p_spec);
	Dictionary format_placed_transforms_v1(const Dictionary &p_spec);
	Dictionary find_air_pockets_placed_v1(const Dictionary &p_spec);
	Dictionary bake_hair_strands_v1(const Dictionary &p_spec);
	Dictionary bake_hlod_ao_self_v1(const Dictionary &p_spec);
	Dictionary bake_hlod_mips_v1(const Dictionary &p_spec);
	Dictionary bake_palette_row_v1(const Dictionary &p_spec);
	Dictionary bake_room_leaks_v1(const Dictionary &p_spec);
	Dictionary read_exterior_cell_refs_v1(const Dictionary &p_spec);
	Dictionary build_exterior_occluder_v1(const Dictionary &p_spec);
	Dictionary build_exterior_static_nodes_v1(const Dictionary &p_spec);
	Dictionary bake_skin_scatter_v1(const Dictionary &p_spec);
	Dictionary bake_terrain_lod_pages_v1(const Dictionary &p_spec);
	Dictionary build_scalp_cap_v1(const Dictionary &p_spec);
	Dictionary build_skinned_parts_v1(const Dictionary &p_spec);
	Dictionary compute_cube_tint_v1(const Dictionary &p_spec);
	Dictionary project_hair_skin_v1(const Dictionary &p_spec);
	Dictionary rebake_hlod_atlas_v1(const Dictionary &p_spec);
	Dictionary pack_ba2_audio_batch_to_gpak(
			const String &p_radicle_lib_path,
			const PackedStringArray &p_ba2_paths,
			const Dictionary &p_options,
			const Ref<GpakWriter> &p_writer);
	Dictionary pack_resources_batch_to_gpak(
			const PackedStringArray &p_virtual_paths,
			const Array &p_resources,
			const Ref<GpakWriter> &p_writer,
			int p_compression_mode = GpakWriter::COMPRESSION_ZSTD,
			int p_saver_flags = 0);
	Dictionary pack_gpak_batch_v1(
			const Array &p_entries,
			const String &p_output_path = String(),
			const Dictionary &p_options = Dictionary());
	int64_t open_loose_cache_session(const String &p_radicle_lib_path, const PackedStringArray &p_roots);
	String locate_loose_cached(int64_t p_session_id, const PackedStringArray &p_rel_paths);
	void close_loose_cache_session(int64_t p_session_id);
	Array bake_hlod_layers_batch(const Array &p_specs, int p_max_threads = 0);
	Dictionary bake_hlod_layers_v1(const Dictionary &p_spec);
	Dictionary build_hlod_mega_chunks_v1(const Dictionary &p_spec);
};

VARIANT_ENUM_CAST(GardenTextureBaker::Backend);
VARIANT_ENUM_CAST(GardenTextureBaker::BakeFormat);
VARIANT_ENUM_CAST(GardenTextureBaker::MipFlag);
