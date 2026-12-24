/**************************************************************************/
/*  baker_openpbr_slots.h                                                 */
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

#include "baker_dds_codec.h"
#include "baker_types.h"

#include "GardenCore/gpak/gpak_format.h"
#include "GardenCore/gpak/gpak_writer.h"
#include "core/templates/hash_map.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace GardenBaker {

namespace OpenPbrSlotsDetail {

static constexpr int SPEC_PACKING_ROUGHNESS_WEIGHT = 1;
static constexpr int SPEC_PACKING_ROUGHNESS = 2;

struct NonSheetingBoxF {
	float row0 = 0.0f;
	float row1 = 0.0f;
	float col0 = 0.0f;
	float col1 = 0.0f;
};

struct TexelBoxI {
	int32_t row0 = 0;
	int32_t row1 = 0;
	int32_t col0 = 0;
	int32_t col1 = 0;
};

struct CommonSpec {
	String smooth_spec_rel_path;
	PackedByteArray inline_dds;
	int max_dim = 0;
	int zstd_level = 3;
	float rdo_lambda = 0.0f;
	uint32_t streaming_min = 0;
	uint32_t streaming_max = 0;
};

struct RgbafJobDesc {
	int src_w = 0;
	int src_h = 0;
	int channels = 4;
	BakeFormat format = FORMAT_BC7;
	uint32_t mip_flags = MIP_FLAG_NONE;
	float rdo_lambda = 0.0f;
};

struct TextureOutput {
	String rel;
	String vpath;
	String error;
	int godot_format = -1;
	int width = 0;
	int height = 0;
	int job_idx = -1;
	int dup_owner = -1;
	bool ready = false;
	bool committed = false;
	BakeJob job;
	PackedByteArray stex_bytes;
	Vector<uint8_t> direct_data;
};

struct DdsTopResult {
	int width = 0;
	int height = 0;
	std::vector<uint8_t> rgba8;
	size_t bc5_offset = 0;
	size_t bc5_bytes = 0;
	String error;
};

inline float clamp_f(float p_v, float p_lo, float p_hi) {
	if (p_v < p_lo) {
		return p_lo;
	}
	if (p_v > p_hi) {
		return p_hi;
	}
	return p_v;
}

inline int round_up4(int p_v) {
	return std::max(4, ((p_v + 3) / 4) * 4);
}

inline int round_to_even_int(float p_v) {
	const float fl = std::floor(p_v);
	const float diff = p_v - fl;
	const int base = static_cast<int>(fl);
	if (diff > 0.5f) {
		return base + 1;
	}
	if (diff < 0.5f) {
		return base;
	}
	return ((base & 1) != 0) ? (base + 1) : base;
}

inline const float *get_srgb_byte_to_linear_lut() {
	static const std::array<float, 256> lut = []() {
		std::array<float, 256> t{};
		for (int i = 0; i < 256; i++) {
			const float c = static_cast<float>(i) / 255.0f;
			t[static_cast<size_t>(i)] = (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
		}
		return t;
	}();
	return lut.data();
}

inline String compute_texture_key(const String &p_rel_path) {
	String s = p_rel_path.replace_char('/', '\\');
	int start = 0;
	while (start < s.length() && s[start] == '\\') {
		start++;
	}
	if (start > 0) {
		s = s.substr(start);
	}
	if (s.length() >= 9 && s.substr(0, 9).to_lower() == "textures\\") {
		s = s.substr(9);
	}
	const int last_dot = s.rfind_char('.');
	if (last_dot > s.rfind_char('\\')) {
		s = s.substr(0, last_dot);
	}
	return s.replace_char('\\', '/').to_lower();
}

inline bool build_stex_vpath(const String &p_rel, String &r_vpath) {
	const String cand = String("textures/") + p_rel.replace_char('\\', '/').to_lower() + String(".stex");
	const CharString utf8 = cand.utf8();
	if (!gpak_validate_virtual_path_utf8(reinterpret_cast<const uint8_t *>(utf8.get_data()), static_cast<size_t>(utf8.length()))) {
		return false;
	}
	r_vpath = cand;
	return true;
}

inline void parse_common_spec(const Dictionary &p_spec, CommonSpec &r_out) {
	r_out.inline_dds = PackedByteArray(p_spec.get("dds_bytes", PackedByteArray()));
	r_out.smooth_spec_rel_path = String(p_spec.get("smooth_spec_rel_path", String()));
	r_out.max_dim = int(p_spec.get("max_dim", 0));
	r_out.rdo_lambda = static_cast<float>(double(p_spec.get("rdo_lambda", 0.0)));
	r_out.streaming_min = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(p_spec.get("streaming_min", 0))));
	r_out.streaming_max = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(p_spec.get("streaming_max", 0))));
	r_out.zstd_level = int(p_spec.get("zstd_level", 3));
}

inline void lookup_builtin_non_sheeting_boxes(const String &p_rel, std::vector<NonSheetingBoxF> &r_out) {
	static constexpr struct {
		const char *stem;
		NonSheetingBoxF box;
	} TABLE[] = {
		{ "highwaysignletters_s", { 488.0f / 512.0f, 1.0f, 0.0f, 1.0f } },
		{ "highwaysignlettersdestroyed01_s", { 160.0f / 512.0f, 344.0f / 512.0f, 0.0f, 1.0f } },
		{ "highwaysignlettersdestroyed01_s", { 352.0f / 512.0f, 488.0f / 512.0f, 300.0f / 512.0f, 1.0f } },
		{ "highwaysignlettersdestroyed01_s", { 488.0f / 512.0f, 1.0f, 0.0f, 1.0f } },
		{ "roadsigncommon01_s", { 984.0f / 1024.0f, 1.0f, 0.0f, 1.0f } },
	};
	r_out.clear();
	String norm = p_rel.strip_edges().replace_char('\\', '/').to_lower();
	if (norm.begins_with("res://")) {
		norm = norm.substr(6);
	}
	if (norm.begins_with("converted/")) {
		norm = norm.substr(10);
	}
	if (norm.begins_with("data/")) {
		norm = norm.substr(5);
	}
	const int slash = norm.rfind_char('/');
	const String name = (slash >= 0) ? norm.substr(slash + 1) : norm;
	const int dot = name.rfind_char('.');
	const String stem = (dot >= 0) ? name.substr(0, dot) : name;
	for (const auto &entry : TABLE) {
		if (stem == entry.stem) {
			r_out.push_back(entry.box);
		}
	}
}

inline void init_rgbaf_job(const RgbafJobDesc &p_d, const Vector<uint8_t> &p_raw, BakeJob &r_job) {
	r_job.kind = JOB_PACK_TEXTURE;
	r_job.pack.channel_sources.clear();
	r_job.pack.channel_sources.push_back(p_raw);
	r_job.pack.out_width = round_up4(p_d.src_w);
	r_job.pack.out_height = round_up4(p_d.src_h);
	r_job.pack.format = p_d.format;
	r_job.pack.mip_flags = p_d.mip_flags;
	r_job.pack.alpha_coverage_threshold = 0.0f;
	r_job.pack.rdo_lambda = p_d.rdo_lambda;
	r_job.pack.constant_fills[0] = 0.0f;
	r_job.pack.constant_fills[1] = 0.0f;
	r_job.pack.constant_fills[2] = 0.0f;
	r_job.pack.constant_fills[3] = 1.0f;
	for (int c = 0; c < 4; c++) {
		r_job.pack.channels[c] = (c < p_d.channels)
				? ChannelDesc{ 0, p_d.src_w, p_d.src_h, SRC_FMT_RGBAF, c, 0 }
				: ChannelDesc{ -1, 0, 0, SRC_FMT_RGBA8, 0, 0 };
	}
}

inline void enqueue_unique_output(TextureOutput &r_out, int p_owner, HashMap<String, int> &r_seen, Vector<BakeJob> &r_jobs) {
	if (r_out.vpath.is_empty()) {
		return;
	}
	if (const int *prev = r_seen.getptr(r_out.vpath)) {
		r_out.dup_owner = *prev;
		r_out.job.pack.channel_sources.clear();
		r_out.direct_data.clear();
		return;
	}
	r_seen.insert(r_out.vpath, p_owner);
	if (!r_out.direct_data.is_empty()) {
		return;
	}
	const int idx = static_cast<int>(r_jobs.size());
	r_out.job.job_id = static_cast<int32_t>(idx);
	r_out.job_idx = idx;
	r_jobs.push_back(r_out.job);
}

inline void invert_bc4_block(const uint8_t *p_src, uint8_t *r_dst) {
	static constexpr uint8_t REMAP_8_VALUE[8] = { 1, 0, 7, 6, 5, 4, 3, 2 };
	static constexpr uint8_t REMAP_6_VALUE[8] = { 1, 0, 5, 4, 3, 2, 7, 6 };
	const uint8_t *remap = (p_src[0] > p_src[1]) ? REMAP_8_VALUE : REMAP_6_VALUE;
	uint64_t src_bits = 0;
	for (int i = 0; i < 6; i++) {
		src_bits |= static_cast<uint64_t>(p_src[2 + i]) << (i * 8);
	}
	uint64_t dst_bits = 0;
	for (int i = 0; i < 16; i++) {
		dst_bits |= static_cast<uint64_t>(remap[(src_bits >> (i * 3)) & 7u]) << (i * 3);
	}
	r_dst[0] = static_cast<uint8_t>(255 - p_src[1]);
	r_dst[1] = static_cast<uint8_t>(255 - p_src[0]);
	for (int i = 0; i < 6; i++) {
		r_dst[2 + i] = static_cast<uint8_t>((dst_bits >> (i * 8)) & 0xFFu);
	}
}

inline void parse_custom_boxes(const Array &p_arr, std::vector<NonSheetingBoxF> &r_out) {
	r_out.clear();
	for (int i = 0; i < p_arr.size(); i++) {
		const Variant &v = p_arr[i];
		if (v.get_type() == Variant::VECTOR4) {
			const Vector4 vec = v;
			r_out.push_back({ static_cast<float>(vec.x), static_cast<float>(vec.y), static_cast<float>(vec.z), static_cast<float>(vec.w) });
			continue;
		}
		if (v.get_type() != Variant::ARRAY) {
			continue;
		}
		const Array s = v;
		if (s.size() >= 4) {
			const NonSheetingBoxF box{ static_cast<float>(double(s[0])), static_cast<float>(double(s[1])),
				static_cast<float>(double(s[2])), static_cast<float>(double(s[3])) };
			r_out.push_back(box);
		}
	}
}

struct SlotBuffers {
	Vector<uint8_t> rough;
	Vector<uint8_t> spec;
};

struct SlotItem {
	CommonSpec common;
	PackedByteArray spec_tint_rgb8;
	float smoothness = 1.0f;
	float spec_tint_peak = 1.0f;
	float uniform_roughness = 0.0f;
	float uniform_weight = 0.0f;
	int spec_tint_width = 0;
	int spec_tint_height = 0;
	int src_width = 0;
	int src_height = 0;
	int packing = SPEC_PACKING_ROUGHNESS_WEIGHT;
	int textures_written = 0;
	bool ok = false;
	bool tinted = false;
	bool tint_mismatch = false;
	bool is_uniform_roughness = false;
	bool is_uniform_weight = false;
	String error;
	String cache_key;
	TextureOutput rough_out;
	TextureOutput spec_out;
};

struct HazeItem {
	CommonSpec common;
	bool has_custom_boxes = false;
	bool ok = false;
	bool uniform = false;
	bool written = false;
	bool reused = false;
	std::vector<NonSheetingBoxF> custom_boxes;
	float uniform_value = 0.0f;
	int src_width = 0;
	int src_height = 0;
	String error;
	TextureOutput mask_out;
};

inline void build_haze_outside(const HazeItem &p_it, std::vector<TexelBoxI> &r_boxes, std::vector<uint8_t> &r_out) {
	std::vector<NonSheetingBoxF> fboxes;
	if (p_it.has_custom_boxes) {
		fboxes = p_it.custom_boxes;
	} else {
		lookup_builtin_non_sheeting_boxes(p_it.common.smooth_spec_rel_path, fboxes);
	}
	r_boxes.clear();
	r_out.assign(static_cast<size_t>(p_it.src_width) * static_cast<size_t>(p_it.src_height), 1u);
	for (const NonSheetingBoxF &b : fboxes) {
		const TexelBoxI tb{ round_to_even_int(b.row0 * static_cast<float>(p_it.src_height)), round_to_even_int(b.row1 * static_cast<float>(p_it.src_height)),
			round_to_even_int(b.col0 * static_cast<float>(p_it.src_width)), round_to_even_int(b.col1 * static_cast<float>(p_it.src_width)) };
		r_boxes.push_back(tb);
		const int y0 = std::max(static_cast<int>(tb.row0), 0);
		const int y1 = std::min(static_cast<int>(tb.row1), p_it.src_height);
		const int x0 = std::max(static_cast<int>(tb.col0), 0);
		const int x1 = std::min(static_cast<int>(tb.col1), p_it.src_width);
		if (x0 < x1) {
			for (int y = y0; y < y1; y++) {
				std::memset(r_out.data() + static_cast<size_t>(y) * static_cast<size_t>(p_it.src_width) + static_cast<size_t>(x0), 0, static_cast<size_t>(x1 - x0));
			}
		}
	}
}

struct SlotOutInit {
	const String *base_key = nullptr;
	const char *suffix = nullptr;
	int key_ch = 2;
	int godot_fmt = 0;
	RgbafJobDesc job_desc;
};

template <typename T, void (*Fn)(T &)>
inline void prep_cb(void *p_ud, uint32_t p_i) {
	Fn(static_cast<T *>(p_ud)[p_i]);
}

template <typename T>
struct PackCtx {
	T *items = nullptr;
	const Vector<BakeJobResult> *results = nullptr;
};

inline const uint8_t *resolve_slot_tint(SlotItem &r_it, int p_w, int p_h) {
	if (r_it.spec_tint_rgb8.is_empty()) {
		return nullptr;
	}
	const size_t n = static_cast<size_t>(p_w) * static_cast<size_t>(p_h);
	const bool match = r_it.spec_tint_width == p_w && r_it.spec_tint_height == p_h &&
			r_it.spec_tint_rgb8.size() == static_cast<int64_t>(n * 3u);
	r_it.tinted = match;
	r_it.tint_mismatch = !match;
	return match ? r_it.spec_tint_rgb8.ptr() : nullptr;
}

inline bool is_tint_grey(const uint8_t *p_tint, size_t p_n) {
	if (p_tint == nullptr) {
		return true;
	}
	for (size_t i = 0; i < p_n; i++) {
		if (p_tint[i * 3u] != p_tint[i * 3u + 1u] || p_tint[i * 3u] != p_tint[i * 3u + 2u]) {
			return false;
		}
	}
	return true;
}

} // namespace OpenPbrSlotsDetail

Array execute_openpbr_slots_batch(
		IBakerBackend *p_backend,
		const Array &p_specs,
		const Ref<GpakWriter> &p_writer);

Array execute_openpbr_haze_retro_batch(
		IBakerBackend *p_backend,
		const Array &p_specs,
		const Ref<GpakWriter> &p_writer);

} // namespace GardenBaker
