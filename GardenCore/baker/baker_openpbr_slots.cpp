/**************************************************************************/
/*  baker_openpbr_slots.cpp                                               */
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

#include "baker_openpbr_slots.h"

#include "baker_cpu_backend.h"

#include "core/crypto/crypto_core.h"
#include "GardenCore/gpak/gpak_stex_packer.h"
#include "core/io/image.h"
#include "core/io/marshalls.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_map.h"

#include <cstring>

namespace GardenBaker {

using namespace OpenPbrSlotsDetail;

namespace {

static constexpr char MAPPING_VERSION[] = "fo4-openpbr-4";
static constexpr size_t MAPPING_VERSION_LEN = sizeof(MAPPING_VERSION) - 1;
static constexpr float LEGACY_MAX_CUBE_SCALE = 2.0f;
static constexpr float REC709_R = static_cast<float>(0.2126);
static constexpr float REC709_G = static_cast<float>(0.7152);
static constexpr float REC709_B = static_cast<float>(0.0722);

struct Sha256Builder {
	CryptoCore::SHA256Context ctx;
	bool ok = false;

	Sha256Builder() {
		ok = (ctx.start() == OK) &&
				(ctx.update(reinterpret_cast<const uint8_t *>(MAPPING_VERSION), MAPPING_VERSION_LEN) == OK);
	}
	void bytes(const uint8_t *p_data, size_t p_len) {
		ok = ok && (p_len == 0 || ctx.update(p_data, p_len) == OK);
	}
	void i32(int32_t p_val) {
		uint8_t b[4];
		encode_uint32(static_cast<uint32_t>(p_val), b);
		bytes(b, 4);
	}
	void f32(float p_val) {
		uint32_t bits = 0;
		std::memcpy(&bits, &p_val, sizeof(bits));
		i32(static_cast<int32_t>(bits));
	}
	bool finish_hex16(String &r_hex) {
		uint8_t d[32] = {};
		if (!ok || ctx.finish(d) != OK) {
			return false;
		}
		static constexpr char HEX[] = "0123456789abcdef";
		char out[17];
		for (int i = 0; i < 8; i++) {
			out[i * 2] = HEX[(d[i] >> 4) & 0x0Fu];
			out[i * 2 + 1] = HEX[d[i] & 0x0Fu];
		}
		out[16] = '\0';
		r_hex = String(out);
		return true;
	}
};

bool compute_packed_key(const uint8_t *p_rgbaf, int p_w, int p_h, int p_ch, String &r_hex) {
	Sha256Builder h;
	h.i32(p_w);
	h.i32(p_h);
	h.i32(p_ch);
	const size_t count = static_cast<size_t>(p_w) * static_cast<size_t>(p_h);
	const size_t stride = static_cast<size_t>(p_ch) * 4u;
	uint8_t chunk[4096];
	size_t pos = 0;
	for (size_t i = 0; h.ok && i < count; i++) {
		if (pos + stride > sizeof(chunk)) {
			h.bytes(chunk, pos);
			pos = 0;
		}
		for (int c = 0; c < p_ch; c++) {
			uint32_t bits = 0;
			std::memcpy(&bits, p_rgbaf + i * 16u + static_cast<size_t>(c) * 4u, 4u);
			encode_uint32(bits, chunk + pos);
			pos += 4u;
		}
	}
	h.bytes(chunk, pos);
	return h.finish_hex16(r_hex);
}

bool decode_dds_via_godot_image(const uint8_t *p_raw, size_t p_len, int p_max_dim, DdsTopResult &r_out) {
	int w = 0, h = 0;
	std::vector<uint8_t> rgba;
	if (decode_dds_halved_rgba8(p_raw, p_len, p_max_dim, true, w, h, rgba) != DdsImageStatus::OK) {
		return false;
	}
	const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
	if (w < 1 || h < 1 || w > 16384 || h > 16384 || rgba.size() < expected) {
		return false;
	}
	r_out.width = w;
	r_out.height = h;
	rgba.resize(expected);
	r_out.rgba8 = std::move(rgba);
	return true;
}

bool decode_dds_top_rgba8(const CommonSpec &p_spec, DdsTopResult &r_out) {
	const uint8_t *raw = p_spec.inline_dds.is_empty() ? nullptr : p_spec.inline_dds.ptr();
	const size_t raw_len = static_cast<size_t>(p_spec.inline_dds.size());
	if (raw == nullptr) {
		r_out.error = "missing dds_bytes";
		return false;
	}
	ParsedDdsHeader hdr;
	if (!parse_dds_header(raw, raw_len, hdr)) {
		if (decode_dds_via_godot_image(raw, raw_len, p_spec.max_dim, r_out)) {
			return true;
		}
		r_out.error = "unsupported or invalid DDS header";
		return false;
	}
	int skip = 0;
	int top_w = hdr.orig_width;
	int top_h = hdr.orig_height;
	while (p_spec.max_dim > 0 && skip + 1 < hdr.stored_mips && std::max(top_w, top_h) > p_spec.max_dim) {
		top_w = std::max(1, top_w >> 1);
		top_h = std::max(1, top_h >> 1);
		skip++;
	}
	if (p_spec.max_dim > 0 && std::max(top_w, top_h) > p_spec.max_dim) {
		if (decode_dds_via_godot_image(raw, raw_len, p_spec.max_dim, r_out)) {
			return true;
		}
		r_out.error = "DDS requires resize for max_dim";
		return false;
	}
	const uint64_t off = static_cast<uint64_t>(hdr.data_offset) + dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, 0, skip, hdr.block_bytes);
	const uint64_t lvl = dds_block_level_bytes(top_w, top_h, hdr.block_bytes);
	if (off > raw_len || lvl > raw_len - off) {
		r_out.error = "DDS payload truncated";
		return false;
	}
	if (!decode_bc_level_to_rgba8({ hdr.godot_format, raw + off, static_cast<size_t>(lvl), top_w, top_h, hdr.signed_rgtc, hdr.swap_rb, hdr.grey }, r_out.rgba8)) {
		r_out.error = "failed to decode DDS top mip";
		return false;
	}
	r_out.width = top_w;
	r_out.height = top_h;
	if (hdr.godot_format == static_cast<int>(Image::FORMAT_RGTC_RG) && !hdr.signed_rgtc && hdr.full_chain && top_w % 4 == 0 && top_h % 4 == 0) {
		const uint64_t chain = dds_block_chain_bytes(top_w, top_h, 0, compute_mip_count(top_w, top_h), hdr.block_bytes);
		if (chain <= raw_len - off) {
			r_out.bc5_offset = static_cast<size_t>(off);
			r_out.bc5_bytes = static_cast<size_t>(chain);
		}
	}
	return true;
}

void run_group_or_serial(void (*p_cb)(void *, uint32_t), void *p_ctx, int p_count, const String &p_desc) {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool pool = p_count > 1 && wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
	if (pool) {
		const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(p_cb, p_ctx, p_count, -1, true, p_desc);
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (int i = 0; i < p_count; i++) {
		p_cb(p_ctx, static_cast<uint32_t>(i));
	}
}

bool pack_output_stex(TextureOutput &r_out, const CommonSpec &p_c, const Vector<BakeJobResult> &p_res) {
	const bool direct = !r_out.direct_data.is_empty();
	if (!direct && r_out.job_idx < 0) {
		return true;
	}
	if (!direct && (r_out.job_idx >= p_res.size() || p_res[r_out.job_idx].status != OK || p_res[r_out.job_idx].data.is_empty())) {
		r_out.error = "texture bake job failed";
		return false;
	}
	const Vector<uint8_t> &data = direct ? r_out.direct_data : p_res[r_out.job_idx].data;
	const int width = direct ? r_out.width : p_res[r_out.job_idx].width;
	const int height = direct ? r_out.height : p_res[r_out.job_idx].height;
	std::vector<uint8_t> buf;
	const GpakStexPackRequest req{ r_out.godot_format, width, height, data.ptr(),
		static_cast<uint64_t>(data.size()), p_c.streaming_min, p_c.streaming_max, p_c.zstd_level };
	if (gpak_pack_stex_v2(req, buf) != OK || r_out.stex_bytes.resize(static_cast<int64_t>(buf.size())) != OK) {
		r_out.error = "GSTF v2 packing failed";
		return false;
	}
	std::memcpy(r_out.stex_bytes.ptrw(), buf.data(), buf.size());
	r_out.width = width;
	r_out.height = height;
	r_out.direct_data.clear();
	r_out.ready = true;
	return true;
}

bool commit_texture_output(TextureOutput &r_out, const TextureOutput *p_dup, GpakWriter *p_writer, bool &r_wrote) {
	r_wrote = false;
	if (r_out.vpath.is_empty()) {
		return true;
	}
	if (p_dup != nullptr) {
		const bool dup_ok = p_dup->ready && p_dup->committed;
		r_out.error = dup_ok ? String() : (p_dup->error.is_empty() ? String("duplicate owner output not committed") : p_dup->error);
		r_out.width = p_dup->width;
		r_out.height = p_dup->height;
		r_out.ready = dup_ok;
		r_out.committed = dup_ok;
		if (dup_ok && p_writer == nullptr) {
			r_out.stex_bytes = p_dup->stex_bytes;
		}
		return dup_ok;
	}
	if (!r_out.ready) {
		return false;
	}
	if (p_writer != nullptr) {
		const Error err = p_writer->add_bytes(r_out.vpath, r_out.stex_bytes, GpakWriter::COMPRESSION_RAW);
		r_out.stex_bytes.clear();
		if (err != OK) {
			r_out.ready = false;
			r_out.committed = false;
			r_out.error = vformat("gpak add_bytes failed (%d)", static_cast<int>(err));
			return false;
		}
	}
	r_out.committed = true;
	r_wrote = true;
	return true;
}

void run_bake_wave(IBakerBackend *p_backend, const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) {
	if (p_jobs.is_empty()) {
		return;
	}
	if (p_backend != nullptr) {
		p_backend->execute_batch(p_jobs, r_results);
		return;
	}
	BakerCpuBackend cpu_fallback;
	cpu_fallback.execute_batch(p_jobs, r_results);
}

bool fill_slot_buffers(const std::vector<uint8_t> &p_rgba, const uint8_t *p_tint, bool p_grey, SlotItem &r_it, SlotBuffers &r_b) {
	const size_t n = static_cast<size_t>(r_it.src_width) * static_cast<size_t>(r_it.src_height);
	const int64_t bytes = static_cast<int64_t>(n * 16u);
	if (r_b.rough.resize(bytes) != OK || (!p_grey && r_b.spec.resize(bytes) != OK)) {
		r_it.error = "out of memory allocating slot buffers";
		return false;
	}
	const float *s2l = get_srgb_byte_to_linear_lut();
	const float sm = clamp_f(r_it.smoothness, 0.0f, 1.0f);
	uint8_t *r_dst = r_b.rough.ptrw();
	uint8_t *s_dst = p_grey ? nullptr : r_b.spec.ptrw();
	bool uni_r = true;
	bool uni_w = true;
	float first_r = 0.0f;
	float first_w = 0.0f;
	for (size_t i = 0; i < n; i++) {
		const float rough = 1.0f - sm * (static_cast<float>(p_rgba[i * 4u + 1u]) / 255.0f);
		float weight = static_cast<float>(p_rgba[i * 4u]) / 255.0f;
		if (p_tint != nullptr) {
			const uint8_t tr = p_tint[i * 3u];
			const uint8_t tg = p_tint[i * 3u + 1u];
			const uint8_t tb = p_tint[i * 3u + 2u];
			weight = REC709_R * s2l[tr] + REC709_G * s2l[tg] + REC709_B * s2l[tb];
			if (s_dst != nullptr) {
				const float spx[4] = { static_cast<float>(tr) / 255.0f, static_cast<float>(tg) / 255.0f, static_cast<float>(tb) / 255.0f, 0.0f };
				std::memcpy(s_dst + i * 16u, spx, 16u);
			}
		}
		const float rpx[4] = { rough, p_grey ? weight : 0.0f, 0.0f, 1.0f };
		std::memcpy(r_dst + i * 16u, rpx, 16u);
		first_r = (i == 0) ? rough : first_r;
		first_w = (i == 0) ? weight : first_w;
		uni_r = uni_r && (rough == first_r);
		uni_w = uni_w && (weight == first_w);
	}
	r_it.is_uniform_roughness = uni_r;
	r_it.uniform_roughness = uni_r ? first_r : 0.0f;
	r_it.is_uniform_weight = uni_w;
	r_it.uniform_weight = uni_w ? first_w : 0.0f;
	return true;
}

bool build_slot_cache_key(const DdsTopResult &p_dec, const uint8_t *p_tint, const String &p_base, SlotItem &r_it) {
	const size_t n = static_cast<size_t>(p_dec.width) * static_cast<size_t>(p_dec.height);
	Sha256Builder sk;
	sk.i32(p_dec.width);
	sk.i32(p_dec.height);
	sk.f32(clamp_f(r_it.smoothness, 0.0f, 1.0f));
	sk.bytes(p_dec.rgba8.data(), n * 4u);
	sk.i32(p_tint != nullptr ? 1 : 0);
	if (p_tint != nullptr) {
		sk.f32(clamp_f(std::isnan(r_it.spec_tint_peak) ? 1.0f : r_it.spec_tint_peak, 0.0f, LEGACY_MAX_CUBE_SCALE));
		sk.bytes(p_tint, n * 3u);
	}
	String hash;
	if (!sk.finish_hex16(hash)) {
		r_it.error = "SHA-256 failed for slot key";
		return false;
	}
	r_it.cache_key = p_base + String(".") + hash;
	return true;
}

bool init_slot_out(const SlotOutInit &p_in, const Vector<uint8_t> &p_buf, TextureOutput &r_out, String &r_err) {
	String hash;
	if (!compute_packed_key(p_buf.ptr(), p_in.job_desc.src_w, p_in.job_desc.src_h, p_in.key_ch, hash)) {
		r_err = "SHA-256 failed for packed key";
		return false;
	}
	r_out.rel = *p_in.base_key + String(p_in.suffix) + hash;
	if (!build_stex_vpath(r_out.rel, r_out.vpath)) {
		r_err = "invalid slot virtual path";
		return false;
	}
	r_out.godot_format = p_in.godot_fmt;
	init_rgbaf_job(p_in.job_desc, p_buf, r_out.job);
	return true;
}

bool emit_slot_outputs(const String &p_base, const DdsTopResult &p_dec, bool p_grey, const SlotBuffers &p_bufs, SlotItem &r_it) {
	r_it.packing = p_grey ? SPEC_PACKING_ROUGHNESS_WEIGHT : SPEC_PACKING_ROUGHNESS;
	const SlotOutInit r_in{ &p_base, p_grey ? ".openpbr_rw." : ".openpbr_r.", p_grey ? 2 : 1,
		static_cast<int>(p_grey ? Image::FORMAT_RGTC_RG : Image::FORMAT_RGTC_R),
		{ p_dec.width, p_dec.height, 2, p_grey ? FORMAT_BC5 : FORMAT_BC4, MIP_FLAG_NONE, r_it.common.rdo_lambda } };
	if (!init_slot_out(r_in, p_bufs.rough, r_it.rough_out, r_it.error)) {
		return false;
	}
	if (p_grey) {
		return true;
	}
	const SlotOutInit s_in{ &p_base, ".openpbr_spec.", 4, static_cast<int>(Image::FORMAT_BPTC_RGBA),
		{ p_dec.width, p_dec.height, 4, FORMAT_BC7, MIP_FLAG_SRGB, r_it.common.rdo_lambda } };
	return init_slot_out(s_in, p_bufs.spec, r_it.spec_out, r_it.error);
}

bool rewrite_bc5_chain(const uint8_t *p_src, size_t p_len, TextureOutput &r_out) {
	if (r_out.direct_data.resize(static_cast<int64_t>(p_len)) != OK) {
		return false;
	}
	uint8_t *dst = r_out.direct_data.ptrw();
	for (size_t off = 0; off < p_len; off += 16u) {
		invert_bc4_block(p_src + off + 8u, dst + off);
		std::memcpy(dst + off + 8u, p_src + off, 8u);
	}
	r_out.job.pack.channel_sources.clear();
	return true;
}

void prepare_slot_item(SlotItem &r_it) {
	const String base = compute_texture_key(r_it.common.smooth_spec_rel_path);
	DdsTopResult dec;
	if (base.is_empty() || !decode_dds_top_rgba8(r_it.common, dec)) {
		r_it.error = base.is_empty() ? "empty smooth_spec_rel_path" : dec.error;
		return;
	}
	r_it.src_width = dec.width;
	r_it.src_height = dec.height;
	r_it.rough_out.width = round_up4(dec.width);
	r_it.rough_out.height = round_up4(dec.height);
	const size_t n = static_cast<size_t>(dec.width) * static_cast<size_t>(dec.height);
	const uint8_t *tint = resolve_slot_tint(r_it, dec.width, dec.height);
	if (!build_slot_cache_key(dec, tint, base, r_it)) {
		return;
	}
	const bool grey = is_tint_grey(tint, n);
	SlotBuffers bufs;
	if (!fill_slot_buffers(dec.rgba8, tint, grey, r_it, bufs)) {
		return;
	}
	r_it.ok = emit_slot_outputs(base, dec, grey, bufs, r_it);
	const bool rewrite = r_it.ok && dec.bc5_bytes > 0 && tint == nullptr && r_it.smoothness == 1.0f && r_it.common.rdo_lambda <= 0.0f;
	if (rewrite && !rewrite_bc5_chain(r_it.common.inline_dds.ptr() + dec.bc5_offset, dec.bc5_bytes, r_it.rough_out)) {
		r_it.ok = false;
		r_it.error = "out of memory rewriting BC5 slot blocks";
	}
}

void slot_pack_cb(void *p_ud, uint32_t p_i) {
	PackCtx<SlotItem> *ctx = static_cast<PackCtx<SlotItem> *>(p_ud);
	SlotItem &it = ctx->items[p_i];
	if (!it.ok) {
		return;
	}
	if (!pack_output_stex(it.rough_out, it.common, *ctx->results)) {
		it.ok = false;
		it.error = it.rough_out.error;
	} else if (!pack_output_stex(it.spec_out, it.common, *ctx->results)) {
		it.ok = false;
		it.error = it.spec_out.error;
		it.rough_out.ready = false;
		it.rough_out.error = it.spec_out.error;
		it.rough_out.stex_bytes.clear();
	}
}

Dictionary commit_slot_dict(std::vector<SlotItem> &r_items, size_t p_i, GpakWriter *p_writer) {
	SlotItem &it = r_items[p_i];
	if (it.ok) {
		const TextureOutput *r_dup = (it.rough_out.dup_owner >= 0) ? &r_items[static_cast<size_t>(it.rough_out.dup_owner)].rough_out : nullptr;
		const TextureOutput *s_dup = (it.spec_out.dup_owner >= 0) ? &r_items[static_cast<size_t>(it.spec_out.dup_owner)].spec_out : nullptr;
		bool r_w = false;
		bool s_w = false;
		if (!commit_texture_output(it.rough_out, r_dup, p_writer, r_w)) {
			it.ok = false;
			it.error = it.rough_out.error;
			it.spec_out.stex_bytes.clear();
		} else if (!commit_texture_output(it.spec_out, s_dup, p_writer, s_w)) {
			it.ok = false;
			it.error = it.spec_out.error;
		} else {
			it.textures_written = (r_w ? 1 : 0) + (s_w ? 1 : 0);
		}
	}
	Dictionary d;
	d["ok"] = it.ok;
	d["error"] = it.error;
	d["width"] = it.rough_out.width;
	d["height"] = it.rough_out.height;
	d["src_width"] = it.src_width;
	d["src_height"] = it.src_height;
	d["cache_key"] = it.cache_key;
	d["packing"] = it.packing;
	d["tinted"] = it.tinted;
	d["tint_mismatch"] = it.tint_mismatch;
	d["rough_rel"] = it.rough_out.rel;
	d["rough_virtual_path"] = it.rough_out.vpath;
	d["rough_godot_format"] = it.rough_out.godot_format;
	d["spec_rel"] = it.spec_out.rel;
	d["spec_virtual_path"] = it.spec_out.vpath;
	d["spec_godot_format"] = it.spec_out.godot_format;
	d["textures_written"] = it.textures_written;
	d["is_uniform_roughness"] = it.is_uniform_roughness;
	d["uniform_roughness"] = it.uniform_roughness;
	d["is_uniform_weight"] = it.is_uniform_weight;
	d["uniform_weight"] = it.uniform_weight;
	if (p_writer == nullptr) {
		d["rough_stex_bytes"] = it.rough_out.stex_bytes;
		d["spec_stex_bytes"] = it.spec_out.stex_bytes;
	}
	return d;
}

bool build_haze_job(const std::vector<uint8_t> &p_red, const std::vector<uint8_t> &p_out, int p_max_r, int p_max_o, HazeItem &r_it) {
	Vector<uint8_t> raw;
	if (raw.resize(static_cast<int64_t>(p_red.size() * 16u)) != OK) {
		r_it.error = "out of memory allocating haze/retro mask";
		return false;
	}
	uint8_t *dst = raw.ptrw();
	const float max_rf = static_cast<float>(p_max_r);
	const float max_of = static_cast<float>(p_max_o);
	for (size_t i = 0; i < p_red.size(); i++) {
		const float rf = static_cast<float>(p_red[i]);
		const float px[4] = { rf / max_rf, 1.0f, (p_out[i] != 0u && p_max_o > 0) ? (rf / max_of) : 0.0f, 1.0f };
		std::memcpy(dst + i * 16u, px, 16u);
	}
	r_it.mask_out.width = round_up4(r_it.src_width);
	r_it.mask_out.height = round_up4(r_it.src_height);
	r_it.mask_out.godot_format = static_cast<int>(Image::FORMAT_BPTC_RGBA);
	init_rgbaf_job({ r_it.src_width, r_it.src_height, 4, FORMAT_BC7, MIP_FLAG_NONE, r_it.common.rdo_lambda }, raw, r_it.mask_out.job);
	return true;
}

void prepare_haze_item(HazeItem &r_it) {
	const String base = compute_texture_key(r_it.common.smooth_spec_rel_path);
	DdsTopResult dec;
	if (base.is_empty() || !decode_dds_top_rgba8(r_it.common, dec)) {
		r_it.error = base.is_empty() ? "empty smooth_spec_rel_path" : dec.error;
		return;
	}
	r_it.src_width = dec.width;
	r_it.src_height = dec.height;
	std::vector<TexelBoxI> boxes;
	std::vector<uint8_t> outside;
	build_haze_outside(r_it, boxes, outside);
	const size_t n = static_cast<size_t>(dec.width) * static_cast<size_t>(dec.height);
	int min_r = 255;
	int max_r = 0;
	int max_out = 0;
	std::vector<uint8_t> red(n);
	for (size_t i = 0; i < n; i++) {
		const uint8_t r = dec.rgba8[i * 4u];
		red[i] = r;
		min_r = std::min(min_r, static_cast<int>(r));
		max_r = std::max(max_r, static_cast<int>(r));
		max_out = (outside[i] != 0u) ? std::max(max_out, static_cast<int>(r)) : max_out;
	}
	if (max_r == 0 || min_r == max_r) {
		r_it.uniform = true;
		r_it.uniform_value = static_cast<float>(max_r) / 255.0f;
		r_it.mask_out.width = dec.width;
		r_it.mask_out.height = dec.height;
		r_it.ok = true;
		return;
	}
	Sha256Builder h;
	h.i32(dec.width);
	h.i32(dec.height);
	for (const TexelBoxI &b : boxes) {
		h.i32(b.row0);
		h.i32(b.row1);
		h.i32(b.col0);
		h.i32(b.col1);
	}
	h.bytes(red.data(), red.size());
	String hash;
	if (!h.finish_hex16(hash)) {
		r_it.error = "SHA-256 failed for haze/retro content key";
		return;
	}
	r_it.mask_out.rel = base + String(".openpbr_hr.") + hash;
	if (!build_stex_vpath(r_it.mask_out.rel, r_it.mask_out.vpath)) {
		r_it.error = "invalid haze/retro virtual path";
		return;
	}
	r_it.ok = build_haze_job(red, outside, max_r, max_out, r_it);
}

void haze_pack_cb(void *p_ud, uint32_t p_i) {
	PackCtx<HazeItem> *ctx = static_cast<PackCtx<HazeItem> *>(p_ud);
	HazeItem &it = ctx->items[p_i];
	if (it.ok && !it.uniform && !pack_output_stex(it.mask_out, it.common, *ctx->results)) {
		it.ok = false;
		it.error = it.mask_out.error;
	}
}

Dictionary commit_haze_dict(std::vector<HazeItem> &r_items, size_t p_i, GpakWriter *p_writer) {
	HazeItem &it = r_items[p_i];
	if (it.ok && !it.uniform) {
		const TextureOutput *dup = (it.mask_out.dup_owner >= 0) ? &r_items[static_cast<size_t>(it.mask_out.dup_owner)].mask_out : nullptr;
		if (!commit_texture_output(it.mask_out, dup, p_writer, it.written)) {
			it.ok = false;
			it.reused = false;
			it.error = it.mask_out.error;
		}
	}
	Dictionary d;
	d["ok"] = it.ok;
	d["error"] = it.error;
	d["uniform"] = it.uniform;
	d["uniform_value"] = it.uniform_value;
	d["width"] = it.mask_out.width;
	d["height"] = it.mask_out.height;
	d["src_width"] = it.src_width;
	d["src_height"] = it.src_height;
	d["rel"] = it.mask_out.rel;
	d["virtual_path"] = it.mask_out.vpath;
	d["godot_format"] = it.mask_out.godot_format;
	d["written"] = it.written;
	d["reused"] = it.reused;
	if (p_writer == nullptr) {
		d["stex_bytes"] = it.mask_out.stex_bytes;
	}
	return d;
}

} // namespace

Array execute_openpbr_slots_batch(IBakerBackend *p_backend, const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}
	std::vector<SlotItem> items(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		const Dictionary spec = p_specs[i];
		SlotItem &it = items[static_cast<size_t>(i)];
		parse_common_spec(spec, it.common);
		it.smoothness = static_cast<float>(double(spec.get("smoothness", 1.0)));
		it.spec_tint_rgb8 = PackedByteArray(spec.get("spec_tint_rgb8", PackedByteArray()));
		it.spec_tint_width = int(spec.get("spec_tint_width", 0));
		it.spec_tint_height = int(spec.get("spec_tint_height", 0));
		it.spec_tint_peak = static_cast<float>(double(spec.get("spec_tint_peak", 1.0)));
	}
	run_group_or_serial(&prep_cb<SlotItem, &prepare_slot_item>, items.data(), count, "GardenOpenPbrSlotsPrep");
	Vector<BakeJob> jobs;
	HashMap<String, int> seen;
	for (size_t i = 0; i < items.size(); i++) {
		if (!items[i].ok) {
			continue;
		}
		enqueue_unique_output(items[i].rough_out, static_cast<int>(i), seen, jobs);
		enqueue_unique_output(items[i].spec_out, static_cast<int>(i), seen, jobs);
	}
	Vector<BakeJobResult> results;
	run_bake_wave(p_backend, jobs, results);
	PackCtx<SlotItem> ctx{ items.data(), &results };
	run_group_or_serial(&slot_pack_cb, &ctx, count, "GardenOpenPbrSlotsPack");
	GpakWriter *writer = p_writer.is_valid() ? p_writer.ptr() : nullptr;
	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = commit_slot_dict(items, static_cast<size_t>(i), writer);
	}
	return out;
}

Array execute_openpbr_haze_retro_batch(IBakerBackend *p_backend, const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}
	std::vector<HazeItem> items(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		const Dictionary spec = p_specs[i];
		HazeItem &it = items[static_cast<size_t>(i)];
		parse_common_spec(spec, it.common);
		if (spec.has("non_sheeting_boxes")) {
			it.has_custom_boxes = true;
			parse_custom_boxes(Array(spec["non_sheeting_boxes"]), it.custom_boxes);
		}
	}
	run_group_or_serial(&prep_cb<HazeItem, &prepare_haze_item>, items.data(), count, "GardenOpenPbrHazePrep");
	Vector<BakeJob> jobs;
	HashMap<String, int> seen;
	for (size_t i = 0; i < items.size(); i++) {
		if (!items[i].ok || items[i].uniform) {
			continue;
		}
		enqueue_unique_output(items[i].mask_out, static_cast<int>(i), seen, jobs);
		items[i].reused = (items[i].mask_out.dup_owner >= 0);
	}
	Vector<BakeJobResult> results;
	run_bake_wave(p_backend, jobs, results);
	PackCtx<HazeItem> ctx{ items.data(), &results };
	run_group_or_serial(&haze_pack_cb, &ctx, count, "GardenOpenPbrHazePack");
	GpakWriter *writer = p_writer.is_valid() ? p_writer.ptr() : nullptr;
	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = commit_haze_dict(items, static_cast<size_t>(i), writer);
	}
	return out;
}

} // namespace GardenBaker
