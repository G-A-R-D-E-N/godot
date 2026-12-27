/**************************************************************************/
/*  smoke_dds_tail.cpp                                                    */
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

#include "baker_cpu_backend.h"
#include "baker_cpu_bc.h"
#include "baker_cpu_mip.h"
#include "baker_dds_batch.h"

#include "GardenCore/gpak/gpak_stex_packer.h"
#include "core/io/image.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace GardenBaker;

namespace {

int failures = 0;

bool check(bool p_ok, const std::string &p_label) {
	if (!p_ok) {
		std::fprintf(stderr, "FAIL: %s\n", p_label.c_str());
		failures++;
	}
	return p_ok;
}

enum class Source {
	BC1,
	BC3,
	BGRA,
};

struct Case {
	const char *name;
	Source source;
	bool alpha;
	bool srgb;
	int width;
	int height;
	int max_dim;
};

struct Fixture {
	std::string name;
	bool srgb = true;
	bool rebuilds = false;
	int max_dim = 0;
	int width = 0;
	int height = 0;
	int mips = 0;
	int godot_format = 0;
	int block_bytes = 0;
	BakeFormat format = FORMAT_BC1;
	PackedByteArray dds;
	std::vector<uint8_t> chain;
	std::vector<uint8_t> full_encode;
	std::vector<uint8_t> expected_stex;
	std::vector<uint8_t> expected_thumb;
	size_t top_bytes = 0;
};

void put_u32(std::vector<uint8_t> &r_buf, size_t p_off, uint32_t p_v) {
	for (int i = 0; i < 4; i++) {
		r_buf[p_off + i] = static_cast<uint8_t>((p_v >> (i * 8)) & 0xFFu);
	}
}

std::vector<uint8_t> make_pixels(int p_w, int p_h, uint32_t p_seed, bool p_alpha) {
	std::vector<uint8_t> px(static_cast<size_t>(p_w) * p_h * 4);
	uint32_t state = p_seed * 2654435761u + 1u;
	for (int y = 0; y < p_h; y++) {
		for (int x = 0; x < p_w; x++) {
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			const uint32_t noise = state & 31u;
			const size_t o = (static_cast<size_t>(y) * p_w + x) * 4u;
			px[o + 0] = static_cast<uint8_t>(32u + (static_cast<uint32_t>(x) * 160u) / p_w + noise);
			px[o + 1] = static_cast<uint8_t>(32u + (static_cast<uint32_t>(y) * 160u) / p_h + noise * 2u);
			px[o + 2] = static_cast<uint8_t>(32u + (p_seed * 37u) % 160u + noise);
			px[o + 3] = p_alpha ? static_cast<uint8_t>(64u + (state >> 8) % 192u) : 255;
		}
	}
	return px;
}

std::vector<uint8_t> to_std(const Vector<uint8_t> &p_v) {
	if (p_v.is_empty()) {
		return std::vector<uint8_t>();
	}
	return std::vector<uint8_t>(p_v.ptr(), p_v.ptr() + p_v.size());
}

Vector<uint8_t> to_godot(const std::vector<uint8_t> &p_v) {
	Vector<uint8_t> out;
	out.resize(static_cast<int64_t>(p_v.size()));
	std::memcpy(out.ptrw(), p_v.data(), p_v.size());
	return out;
}

LinearMipsTailJob make_tail_job(const Fixture &p_fx, const std::vector<uint8_t> &p_rgba) {
	LinearMipsTailJob job;
	job.rgba8_mip_chain = to_godot(p_rgba);
	job.width = p_fx.width;
	job.height = p_fx.height;
	job.mip_count = p_fx.mips;
	job.format = p_fx.format;
	return job;
}

std::vector<uint8_t> encode_every_level(const LinearMipsTailJob &p_job) {
	Vector<Vector<uint8_t>> levels;
	rebuild_linear_mips_tail_rgba8(p_job, levels);
	std::vector<uint8_t> out;
	int w = p_job.width;
	int h = p_job.height;
	for (int k = 0; k < levels.size(); k++) {
		Vector<uint8_t> encoded;
		encode_mip_rgba8(levels[k].ptr(), w, h, p_job.format, 0.0f, encoded);
		const std::vector<uint8_t> bytes = to_std(encoded);
		out.insert(out.end(), bytes.begin(), bytes.end());
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	return out;
}

Fixture make_fixture(const Case &p_case) {
	Fixture fx;
	fx.name = p_case.name;
	fx.srgb = p_case.srgb;
	fx.max_dim = p_case.max_dim;
	const bool bgra = p_case.source == Source::BGRA;
	const bool bc1 = p_case.source == Source::BC1;
	fx.format = bgra ? FORMAT_RGBA8 : (bc1 ? FORMAT_BC1 : FORMAT_BC3);
	fx.godot_format = bgra ? Image::FORMAT_RGBA8 : (bc1 ? Image::FORMAT_DXT1 : Image::FORMAT_DXT5);
	fx.block_bytes = bgra ? 4 : (bc1 ? 8 : 16);
	fx.rebuilds = p_case.srgb && !(bc1 && p_case.alpha);

	const int source_mips = compute_mip_count(p_case.width, p_case.height);
	int skip = 0;
	while (p_case.max_dim > 0 && std::max(p_case.width >> skip, p_case.height >> skip) > p_case.max_dim) {
		skip++;
	}
	fx.width = std::max(1, p_case.width >> skip);
	fx.height = std::max(1, p_case.height >> skip);
	fx.mips = source_mips - skip;

	std::vector<uint8_t> dds(128, 0);
	std::memcpy(dds.data(), "DDS ", 4);
	put_u32(dds, 4, 124);
	put_u32(dds, 8, 0x1u | 0x2u | 0x4u | 0x1000u | 0x20000u);
	put_u32(dds, 12, static_cast<uint32_t>(p_case.height));
	put_u32(dds, 16, static_cast<uint32_t>(p_case.width));
	put_u32(dds, 28, static_cast<uint32_t>(source_mips));
	put_u32(dds, 76, 32);
	put_u32(dds, 108, 0x8u | 0x1000u | 0x400000u);
	if (bgra) {
		put_u32(dds, 80, 0x41u);
		put_u32(dds, 88, 32);
		put_u32(dds, 92, 0x00FF0000u);
		put_u32(dds, 96, 0x0000FF00u);
		put_u32(dds, 100, 0x000000FFu);
		put_u32(dds, 104, 0xFF000000u);
	} else {
		put_u32(dds, 80, 0x4u);
		std::memcpy(dds.data() + 84, bc1 ? "DXT1" : "DXT5", 4);
	}

	std::vector<uint8_t> rgba;
	for (int level = 0; level < source_mips; level++) {
		const int w = std::max(1, p_case.width >> level);
		const int h = std::max(1, p_case.height >> level);
		std::vector<uint8_t> stored = make_pixels(w, h, static_cast<uint32_t>(level + 1), p_case.alpha && !bc1);
		std::vector<uint8_t> file_bytes = stored;
		if (bgra) {
			swap_rb_inplace(file_bytes.data(), file_bytes.size());
		} else {
			Vector<uint8_t> blocks;
			encode_mip_rgba8(stored.data(), w, h, fx.format, 0.0f, blocks);
			stored = to_std(blocks);
			if (bc1 && p_case.alpha && level == skip) {
				const uint8_t punch_through[8] = { 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
				std::memcpy(stored.data(), punch_through, 8);
			}
			file_bytes = stored;
		}
		dds.insert(dds.end(), file_bytes.begin(), file_bytes.end());
		if (level < skip) {
			continue;
		}
		fx.chain.insert(fx.chain.end(), stored.begin(), stored.end());
		if (bgra) {
			rgba.insert(rgba.end(), stored.begin(), stored.end());
		} else {
			std::vector<uint8_t> decoded;
			const BcDecodeRequest req{ fx.godot_format, stored.data(), stored.size(), w, h, false };
			check(decode_bc_level_to_rgba8(req, decoded), fx.name + ": source level decodes");
			rgba.insert(rgba.end(), decoded.begin(), decoded.end());
		}
	}
	fx.dds = to_godot(dds);
	fx.top_bytes = static_cast<size_t>(dds_block_level_bytes(fx.width, fx.height, fx.block_bytes));

	std::vector<uint8_t> expected_chain = fx.chain;
	if (fx.rebuilds) {
		fx.full_encode = encode_every_level(make_tail_job(fx, rgba));
		if (check(fx.full_encode.size() == fx.chain.size(), fx.name + ": full-chain encode size")) {
			std::copy(fx.full_encode.begin() + fx.top_bytes, fx.full_encode.end(), expected_chain.begin() + fx.top_bytes);
		}
		check(expected_chain != fx.chain, fx.name + ": rebuilt tail differs from the stored tail");

		BakeJob full_job;
		full_job.kind = JOB_LINEAR_MIPS_TAIL;
		full_job.linear_mips = make_tail_job(fx, rgba);
		BakeJobResult full_result;
		BakerCpuBackend::execute_single_job(full_job, full_result);
		check(full_result.status == OK && to_std(full_result.data) == fx.full_encode, fx.name + ": default tail job still encodes every level");
	}

	const GpakStexPackRequest preq{ fx.godot_format, fx.width, fx.height, expected_chain.data(), expected_chain.size(), 0, 0, 3 };
	check(gpak_pack_stex_v2(preq, fx.expected_stex) == OK, fx.name + ": reference STEX packs");
	GiThumbnailOut thumb;
	const GiThumbnailRequest treq{ fx.godot_format, expected_chain.data(), expected_chain.size(), fx.width, fx.height, fx.mips, fx.block_bytes, false };
	extract_gi_thumbnail(treq, thumb);
	fx.expected_thumb = to_std(thumb.rgba8);
	return fx;
}

class SpyBackend : public IBakerBackend {
	BakerCpuBackend cpu;

public:
	bool force_full_encode = false;
	bool poison_top_level = false;
	Vector<BakeJob> seen_jobs;
	Vector<BakeJobResult> seen_results;

	BackendType get_backend_type() const override { return cpu.get_backend_type(); }
	String get_backend_name() const override { return cpu.get_backend_name(); }
	bool is_gpu_backend() const override { return false; }
	void set_vram_budget_mb(int p_budget_mb) override { cpu.set_vram_budget_mb(p_budget_mb); }
	int get_vram_budget_mb() const override { return cpu.get_vram_budget_mb(); }

	Error execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) override {
		seen_jobs = p_jobs;
		Vector<BakeJob> jobs = p_jobs;
		if (force_full_encode) {
			for (int i = 0; i < jobs.size(); i++) {
				jobs.write[i].linear_mips.skip_top_level_encode = false;
			}
		}
		const Error err = cpu.execute_batch(jobs, r_results);
		seen_results = r_results;
		if (poison_top_level) {
			for (int i = 0; i < jobs.size(); i++) {
				const LinearMipsTailJob &tail = jobs[i].linear_mips;
				const size_t top = format_mip_byte_size(tail.width, tail.height, tail.format);
				if (static_cast<size_t>(r_results[i].data.size()) >= top) {
					std::memset(r_results.write[i].data.ptrw(), 0xA5, top);
				}
			}
		}
		return err;
	}
};

Array make_specs(const std::vector<Fixture> &p_fixtures) {
	Array specs;
	for (const Fixture &fx : p_fixtures) {
		Dictionary spec;
		spec["dds_bytes"] = fx.dds;
		spec["virtual_path"] = "textures/smoke.stex";
		spec["srgb"] = fx.srgb;
		spec["max_dim"] = fx.max_dim;
		specs.push_back(spec);
	}
	return specs;
}

void check_results(const Array &p_results, const std::vector<Fixture> &p_fixtures, const std::string &p_pass) {
	if (!check(p_results.size() == static_cast<int64_t>(p_fixtures.size()), p_pass + ": result count")) {
		return;
	}
	for (size_t i = 0; i < p_fixtures.size(); i++) {
		const Fixture &fx = p_fixtures[i];
		const std::string label = p_pass + " " + fx.name;
		const Dictionary r = p_results[static_cast<int64_t>(i)];
		check(bool(r.get("ok", false)), label + ": ok");
		check(bool(r.get("rebuilt_linear_mips", false)) == fx.rebuilds, label + ": rebuilt_linear_mips");
		check(to_std(PackedByteArray(r.get("stex_bytes", PackedByteArray()))) == fx.expected_stex, label + ": STEX bytes match full-chain reference");
		check(to_std(PackedByteArray(r.get("thumb_rgba8", PackedByteArray()))) == fx.expected_thumb, label + ": thumbnail matches reference");
	}
}

uint64_t fnv1a(const std::vector<uint8_t> &p_bytes) {
	uint64_t hash = 14695981039346656037ULL;
	for (uint8_t b : p_bytes) {
		hash = (hash ^ b) * 1099511628211ULL;
	}
	return hash;
}

void run_identity_cases() {
	const Case cases[] = {
		{ "bc1_opaque", Source::BC1, false, true, 64, 64, 0 },
		{ "bc1_punch_through", Source::BC1, true, true, 64, 64, 0 },
		{ "bc3_opaque", Source::BC3, false, true, 64, 64, 0 },
		{ "bc3_alpha", Source::BC3, true, true, 64, 64, 0 },
		{ "bgra_opaque", Source::BGRA, false, true, 64, 64, 0 },
		{ "bgra_alpha", Source::BGRA, true, true, 64, 64, 0 },
		{ "bc1_wide", Source::BC1, false, true, 64, 16, 0 },
		{ "bc3_smallest", Source::BC3, true, true, 4, 4, 0 },
		{ "bc3_size_capped", Source::BC3, true, true, 64, 64, 32 },
		{ "bc3_not_srgb", Source::BC3, true, false, 64, 64, 0 },
	};
	std::vector<Fixture> fixtures;
	for (const Case &c : cases) {
		fixtures.push_back(make_fixture(c));
	}

	SpyBackend spy;
	const Array out = execute_dds_stex_batch(&spy, make_specs(fixtures), Ref<GpakWriter>());
	check_results(out, fixtures, "normal");
	for (size_t i = 0; i < fixtures.size() && static_cast<int64_t>(i) < out.size(); i++) {
		const Dictionary r = out[static_cast<int64_t>(i)];
		const std::vector<uint8_t> stex = to_std(PackedByteArray(r.get("stex_bytes", PackedByteArray())));
		std::printf("HASH %s bytes=%zu fnv1a=%016llx\n", fixtures[i].name.c_str(), stex.size(), static_cast<unsigned long long>(fnv1a(stex)));
	}

	int job_index = 0;
	for (const Fixture &fx : fixtures) {
		if (!fx.rebuilds) {
			continue;
		}
		if (!check(job_index < spy.seen_jobs.size() && job_index < spy.seen_results.size(), fx.name + ": bake job was issued")) {
			break;
		}
		const BakeJob &job = spy.seen_jobs[job_index];
		const std::vector<uint8_t> data = to_std(spy.seen_results[job_index].data);
		job_index++;
		if (!check(job.kind == JOB_LINEAR_MIPS_TAIL && data.size() == fx.full_encode.size(), fx.name + ": tail result keeps the full-chain size")) {
			continue;
		}
		const bool top_is_zero = std::all_of(data.begin(), data.begin() + fx.top_bytes, [](uint8_t b) { return b == 0; });
		check(top_is_zero, fx.name + ": top level is not encoded");
		check(std::equal(data.begin() + fx.top_bytes, data.end(), fx.full_encode.begin() + fx.top_bytes), fx.name + ": levels 1+ match the full-chain encode");
	}
	check(job_index == spy.seen_jobs.size(), "one tail job per rebuilt texture");

	spy.force_full_encode = true;
	check_results(execute_dds_stex_batch(&spy, make_specs(fixtures), Ref<GpakWriter>()), fixtures, "forced_full_encode");
	spy.force_full_encode = false;
	spy.poison_top_level = true;
	check_results(execute_dds_stex_batch(&spy, make_specs(fixtures), Ref<GpakWriter>()), fixtures, "poisoned_top_level");
}

double time_bake(SpyBackend &p_spy, const std::vector<Fixture> &p_fixtures, const std::string &p_pass) {
	const Array specs = make_specs(p_fixtures);
	const auto start = std::chrono::steady_clock::now();
	const Array out = execute_dds_stex_batch(&p_spy, specs, Ref<GpakWriter>());
	const auto stop = std::chrono::steady_clock::now();
	check_results(out, p_fixtures, p_pass);
	return std::chrono::duration<double, std::milli>(stop - start).count();
}

void run_timing_case(const Case &p_case) {
	const std::vector<Fixture> fixtures{ make_fixture(p_case) };
	SpyBackend spy;
	double full_ms = 1e30;
	double skip_ms = 1e30;
	for (int rep = 0; rep < 3; rep++) {
		spy.force_full_encode = true;
		full_ms = std::min(full_ms, time_bake(spy, fixtures, "timing_full"));
		spy.force_full_encode = false;
		skip_ms = std::min(skip_ms, time_bake(spy, fixtures, "timing_skip"));
	}
	std::printf("TIMING %s %dx%d whole_dds_bake full_encode_ms=%.1f skip_top_ms=%.1f saved_ms=%.1f saved_pct=%.1f\n",
			p_case.name, p_case.width, p_case.height, full_ms, skip_ms, full_ms - skip_ms, 100.0 * (full_ms - skip_ms) / full_ms);
}

} // namespace

int main() {
	run_identity_cases();
	run_timing_case({ "bc1_opaque_2048", Source::BC1, false, true, 2048, 2048, 0 });
	run_timing_case({ "bc3_alpha_2048", Source::BC3, true, true, 2048, 2048, 0 });
	run_timing_case({ "bgra_alpha_2048", Source::BGRA, true, true, 2048, 2048, 0 });
	if (failures != 0) {
		std::fprintf(stderr, "garden_baker_smoke_dds_tail: %d FAILED\n", failures);
		return 1;
	}
	std::printf("garden_baker_smoke_dds_tail: ALL PASSED\n");
	return 0;
}
