/**************************************************************************/
/*  baker_types.h                                                         */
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

#include "core/error/error_list.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"

#include <cstdint>

namespace GardenBaker {

enum BackendType : int {
	BACKEND_VULKAN_COMPUTE = 0,
	BACKEND_CPU_FALLBACK = 1,
};

enum BakeFormat : int {
	FORMAT_BC1 = 0,
	FORMAT_BC2 = 1,
	FORMAT_BC3 = 2,
	FORMAT_BC4 = 3,
	FORMAT_BC5 = 4,
	FORMAT_BC7 = 5,
	FORMAT_R16 = 6,
	FORMAT_RGBA8 = 7,
	FORMAT_R32F = 8,
};

enum MipFlags : uint32_t {
	MIP_FLAG_NONE = 0,
	MIP_FLAG_SRGB = 1u << 0,
	MIP_FLAG_NORMAL = 1u << 1,
	MIP_FLAG_ALPHA_WEIGHTED = 1u << 2,
	MIP_FLAG_SPECULAR_AA = 1u << 3,
	MIP_FLAG_PRESERVE_ALPHA_COV = 1u << 4,
	MIP_FLAG_PRESERVE_STORED_ALPHA = 1u << 5,
};

enum SourcePixelFormat : int32_t {
	SRC_FMT_R8 = 0,
	SRC_FMT_RG8 = 1,
	SRC_FMT_RGBA8 = 2,
	SRC_FMT_RGBAF = 3,
};

enum JobKind : int {
	JOB_PACK_TEXTURE = 0,
	JOB_NORMAL_TO_HEIGHT = 1,
	JOB_LINEAR_MIPS_TAIL = 2,
	JOB_ENCODE_RGBA8_MIPS = 3,
};

// Shared 16-byte aligned push-constant blocks matching shaders/*.glsl.
constexpr uint32_t MIP_INTERNAL_FLAG_DILATE = 1u << 31;

struct MipPushConstants {
	uint32_t src_w = 0;
	uint32_t src_h = 0;
	uint32_t dst_w = 0;
	uint32_t dst_h = 0;
	uint32_t flags = 0;
	uint32_t channel_map = 0;
	uint32_t src_offset_u32 = 0;
	uint32_t dst_offset_u32 = 0;
	float alpha_thresh = 0.0f;
	float var_scale = 1.0f;
	float max_var = 0.15f;
	float pad2 = 0.0f;
};
static_assert(sizeof(MipPushConstants) == 48, "MipPushConstants must be 48 bytes");

struct FftPushConstants {
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t direction = 0;
	uint32_t stage_or_stride = 0;
	float d_inv = 1.0f;
	float sigma_cells = 0.0f;
	float scale = 1.0f;
	float pad0 = 0.0f;
};
static_assert(sizeof(FftPushConstants) == 32, "FftPushConstants must be 32 bytes");

struct BcEncodePushConstants {
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t blocks_x = 0;
	uint32_t blocks_y = 0;
	uint32_t format = 0;
	uint32_t src_offset_u32 = 0;
	uint32_t sel_quant_range = 0;
	uint32_t out_offset_u32 = 0;
	float rdo_lambda = 0.0f;
	float max_block_sse = 0.0f;
	float bonus = 0.0f;
	float collapse_factor = 0.0f;
};
static_assert(sizeof(BcEncodePushConstants) == 48, "BcEncodePushConstants must be 48 bytes");

struct ChannelDesc {
	int32_t src_idx = -1; // -1 uses constant_fill
	int32_t width = 0;
	int32_t height = 0;
	int32_t format = SRC_FMT_RGBA8;
	int32_t channel = 0; // 0..3
	int32_t invert = 0; // 0 or 1
};

struct PackTextureJob {
	Vector<Vector<uint8_t>> channel_sources;
	ChannelDesc channels[4];
	float constant_fills[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	int out_width = 0;
	int out_height = 0;
	BakeFormat format = FORMAT_BC7;
	uint32_t mip_flags = MIP_FLAG_NONE;
	float alpha_coverage_threshold = 0.0f;
	float rdo_lambda = 0.0f;
	Vector<uint8_t> normal_for_roughness;
	int normal_width = 0;
	int normal_height = 0;
};

struct NormalToHeightJob {
	Vector<uint8_t> normal_pixels;
	int width = 0;
	int height = 0;
	int bytes_per_pixel = 4;
	bool green_down = true;
	int max_side = 1024;
	float low_cut_fraction = 0.0f;
	float clip_tail = 0.01f;
	BakeFormat output_format = FORMAT_R16;
	float rdo_lambda = 0.0f;
	float max_slope_residual = 0.0f;
	float min_relief_texels = 0.0f;
	bool generate_mipmaps = false;
};

struct LinearMipsTailJob {
	Vector<uint8_t> rgba8_mip_chain;
	int width = 0;
	int height = 0;
	int mip_count = 1;
	BakeFormat format = FORMAT_BC1;
	bool skip_top_level_encode = false;
};

struct EncodeRgba8MipsJob {
	Vector<uint8_t> rgba8_mip_chain;
	int width = 0;
	int height = 0;
	int mip_count = 1;
	BakeFormat format = FORMAT_BC3;
	float rdo_lambda = 0.0f;
};

struct BakeJob {
	int32_t job_id = 0;
	JobKind kind = JOB_PACK_TEXTURE;
	PackTextureJob pack;
	NormalToHeightJob normal_height;
	LinearMipsTailJob linear_mips;
	EncodeRgba8MipsJob encode_mips;
};

struct BakeJobResult {
	int32_t job_id = 0;
	Vector<uint8_t> data;
	int width = 0;
	int height = 0;
	int mip_count = 1;
	float scale = 0.0f;
	float reference_offset = 0.5f;
	float slope_residual = 0.0f;
	Error status = OK;
};

inline bool is_valid_bake_format(int p_format) {
	return p_format >= FORMAT_BC1 && p_format <= FORMAT_R32F;
}

inline bool is_valid_height_format(int p_format) {
	return p_format == FORMAT_R16 || p_format == FORMAT_R32F || p_format == FORMAT_BC4;
}

inline int compute_mip_count(int p_width, int p_height) {
	int w = p_width > 0 ? p_width : 1;
	int h = p_height > 0 ? p_height : 1;
	int mips = 1;
	while (w > 1 || h > 1) {
		w = w > 1 ? (w >> 1) : 1;
		h = h > 1 ? (h >> 1) : 1;
		mips++;
	}
	return mips;
}

inline uint32_t format_mip_byte_size(int p_width, int p_height, BakeFormat p_format) {
	const uint32_t w = p_width > 0 ? static_cast<uint32_t>(p_width) : 1u;
	const uint32_t h = p_height > 0 ? static_cast<uint32_t>(p_height) : 1u;
	const uint32_t bx = (w + 3u) / 4u;
	const uint32_t by = (h + 3u) / 4u;
	switch (p_format) {
		case FORMAT_BC1:
		case FORMAT_BC4:
			return bx * by * 8u;
		case FORMAT_BC2:
		case FORMAT_BC3:
		case FORMAT_BC5:
		case FORMAT_BC7:
			return bx * by * 16u;
		case FORMAT_R16:
			return w * h * 2u;
		case FORMAT_RGBA8:
		case FORMAT_R32F:
			return w * h * 4u;
	}
	return 0u;
}

class IBakerBackend {
public:
	virtual ~IBakerBackend() = default;

	virtual BackendType get_backend_type() const = 0;
	virtual String get_backend_name() const = 0;
	virtual bool is_gpu_backend() const = 0;
	virtual void set_vram_budget_mb(int p_budget_mb) = 0;
	virtual int get_vram_budget_mb() const = 0;

	virtual Error execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) = 0;
};

} // namespace GardenBaker
