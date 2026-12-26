/**************************************************************************/
/*  visbuf_shadow_view.h                                                  */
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

#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_shadow_classify.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_shadow_draw.glsl.gen.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_pass.h"

namespace RendererRD {

class VisbufShadowView {
public:
	static constexpr uint32_t MAX_ROUNDS = 32u;
	static constexpr uint32_t MAX_PARTS = 64u;
	static constexpr uint32_t MAX_CLUSTERS = 1048576u;
	static constexpr uint32_t INLINE_CLUSTERS = 6u;
	static constexpr uint32_t PIECE_CLUSTERS = 64u;
	static constexpr int32_t NO_ROUND = -1;

	struct Light {
		Projection projection;
		Transform3D transform;
		Size2i size;
		Rect2 drawn_part = Rect2(0, 0, 1, 1);
		uint32_t least_batches = 0;
		bool is_kept = false;
		bool flips_winding = false;
		bool flattens_near_casters = false;
	};

private:
	enum Step {
		STEP_OBJECTS,
		STEP_PIECES,
		STEP_MAX,
	};

	enum Surfaces {
		SURFACES_OPAQUE,
		SURFACES_CUT_OUT,
		SURFACES_MAX,
	};

	enum RoundFlags {
		ROUND_FLIP_WINDING = 1u,
		ROUND_PANCAKE = 2u,
		ROUND_COLLECT_STATS = 4u,
	};

	struct RoundGpu {
		VisbufPass::ViewGpu view;
		float frustum[6][4];
		float main_camera[4];
		float pixel_scale;
		float picture_error_px;
		float shadow_error;
		uint32_t flags;
		uint32_t first_batch;
		uint32_t batch_count;
		uint32_t first_cluster;
		uint32_t first_piece;
		uint32_t first_cut_out;
		uint32_t pad[3];
	};
	static_assert(sizeof(RoundGpu) == 320, "RoundGpu must be 320 bytes for std430.");

	struct RoundCounters {
		uint32_t draws[SURFACES_MAX];
		uint32_t clusters;
		uint32_t pieces;
	};

	struct PushConstant {
		uint32_t round_index;
		float texture_bias;
		uint32_t pad[2];
	};

	struct Room {
		uint32_t batches = 0;
		uint32_t clusters[SURFACES_MAX] = {};
		uint32_t pieces = 0;

		uint32_t get_clusters() const { return clusters[SURFACES_OPAQUE] + clusters[SURFACES_CUT_OUT]; }
	};

	struct Part {
		Room room;
		uint32_t first_batch = 0;
		uint32_t first_cluster = 0;
		uint32_t first_piece = 0;
		uint32_t list = 0;
		bool is_drawn = false;
	};

	struct Round {
		uint32_t first_part = 0;
		uint32_t part_count = 0;
	};

	VgeoShadowClassifyShaderRD classify_shader;
	RID classify_version;
	RID classify_pipelines[STEP_MAX];

	VgeoShadowDrawShaderRD draw_shader;
	RID draw_version;
	PipelineCacheRD draw_pipelines[SURFACES_MAX];

	RID rounds_buffer;
	RID counters_buffer;
	RID pieces_dispatch_buffer;
	RID stats_buffer;
	RID batches_buffer;
	uint32_t batches_capacity = 0;
	RID clusters_buffer;
	RID draws_buffer;
	uint32_t clusters_capacity = 0;
	RID pieces_buffer;
	uint32_t pieces_capacity = 0;

	LocalVector<VisbufPass::SurfaceBatchGpu> batches;
	LocalVector<RoundGpu> rounds_gpu;
	LocalVector<Part> parts;
	LocalVector<Round> rounds;
	LocalVector<Part> open_parts;
	Room taken;
	Room open;
	Room taken_before_round;
	uint32_t list = 0;
	uint32_t list_before_round = 0;
	uint32_t chosen_list = UINT32_MAX;
	bool reads_stats = false;
	uint32_t refused_surfaces = 0;
	uint64_t last_stats_usec = 0;

	static VisbufShadowView *singleton;

	bool _make_room(const Room &p_room);
	void _close_part();
	bool _begin_next_list();
	void _choose_list(uint32_t p_list);
	void _draw_part(uint32_t p_part, RID p_framebuffer, const Rect2i &p_rect, const Rect2i &p_viewport);
	static bool _grow_buffers(RID **p_buffers, const uint32_t *p_strides, int p_count, uint32_t p_elements);
	static void _print_stats(const Vector<uint8_t> &p_data);

	VisbufShadowView();

public:
	~VisbufShadowView();

	static void begin_shadows();
	static bool begin_round();
	static bool try_submit_surface(VisbufPass::Placements &r_placements, const Transform3D &p_xform, RID p_multimesh, uint32_t p_meshlet_offset, uint32_t p_meshlet_count, float p_tree_error, uint32_t p_material_id, bool p_double_sided, bool p_cut_out);
	static int32_t end_round(const Light &p_light);
	static void classify_rounds();
	static void draw_round(int32_t p_round, RID p_framebuffer, const Rect2i &p_rect, const Rect2i &p_viewport);
	static void shutdown_singleton();
};

}
