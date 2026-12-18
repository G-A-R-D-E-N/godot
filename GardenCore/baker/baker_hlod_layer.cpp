/**************************************************************************/
/*  baker_hlod_layer.cpp                                                  */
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

#include "baker_hlod_layer.h"

#include "garden_texture_baker.h"

#include "baker_cpu_bc.h"
#include "core/object/worker_thread_pool.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace GardenBaker {
namespace {

struct HlodLayerJob {
	int width = 0;
	int height = 0;
	BakeFormat format = FORMAT_BC3;
	float rdo_lambda = 0.0f;
	std::vector<PackedByteArray> levels;
	bool valid = false;
};

bool parse_hlod_job(const Dictionary &p_spec, int p_index, HlodLayerJob &r_job) {
	r_job.width = int(p_spec.get("width", 0));
	r_job.height = int(p_spec.get("height", 0));
	const int fmt = int(p_spec.get("format", int(FORMAT_BC3)));
	if (r_job.width <= 0 || r_job.height <= 0) {
		WARN_PRINT(vformat("GardenBaker HLOD spec %d skipped: invalid dimensions %dx%d.", p_index, r_job.width, r_job.height));
		return false;
	}
	if (int64_t(r_job.width) * r_job.height * 4 > INT32_MAX) {
		WARN_PRINT(vformat("GardenBaker HLOD spec %d skipped: dimensions %dx%d exceed the encoder's 32-bit arithmetic range.", p_index, r_job.width, r_job.height));
		return false;
	}
	if (fmt < int(FORMAT_BC1) || fmt > int(FORMAT_R32F)) {
		WARN_PRINT(vformat("GardenBaker HLOD spec %d skipped: invalid format %d.", p_index, fmt));
		return false;
	}
	r_job.format = static_cast<BakeFormat>(fmt);
	r_job.rdo_lambda = float(p_spec.get("rdo_lambda", 0.0f));
	const Array levels_in = p_spec.get("rgba_levels", Array());
	if (levels_in.is_empty()) {
		WARN_PRINT(vformat("GardenBaker HLOD spec %d skipped: rgba_levels is missing or empty.", p_index));
		return false;
	}
	int w = r_job.width;
	int h = r_job.height;
	r_job.levels.reserve(levels_in.size());
	for (int i = 0; i < levels_in.size(); i++) {
		const PackedByteArray bytes = levels_in[i];
		if (bytes.size() != int64_t(w) * h * 4) {
			WARN_PRINT(vformat("GardenBaker HLOD spec %d skipped: level %d has %d bytes, expected %d for %dx%d RGBA8.", p_index, i, int64_t(bytes.size()), int64_t(w) * h * 4, w, h));
			return false;
		}
		r_job.levels.push_back(bytes);
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	r_job.valid = true;
	return true;
}

PackedByteArray encode_hlod_job(const HlodLayerJob &p_job) {
	if (!p_job.valid) {
		return PackedByteArray();
	}
	std::vector<Vector<uint8_t>> encoded_levels;
	encoded_levels.resize(p_job.levels.size());
	int64_t total_bytes = 0;
	int w = p_job.width;
	int h = p_job.height;
	for (size_t i = 0; i < p_job.levels.size(); i++) {
		encode_mip_rgba8(p_job.levels[i].ptr(), w, h, p_job.format, p_job.rdo_lambda, encoded_levels[i]);
		total_bytes += encoded_levels[i].size();
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	PackedByteArray out;
	ERR_FAIL_COND_V_MSG(out.resize(total_bytes) != OK, PackedByteArray(), "GardenBaker HLOD output allocation failed.");
	uint8_t *dst = out.ptrw();
	int64_t offset = 0;
	for (const Vector<uint8_t> &lv : encoded_levels) {
		if (!lv.is_empty()) {
			std::memcpy(dst + offset, lv.ptr(), size_t(lv.size()));
			offset += lv.size();
		}
	}
	return out;
}

struct HlodBatchState {
	const std::vector<HlodLayerJob> *jobs = nullptr;
	std::vector<PackedByteArray> *outputs = nullptr;
};

void hlod_group_worker(void *p_userdata, uint32_t p_index) {
	auto *state = static_cast<HlodBatchState *>(p_userdata);
	(*state->outputs)[p_index] = encode_hlod_job((*state->jobs)[p_index]);
}

} // namespace

Array bake_hlod_layers_batch(const Array &p_specs, int p_max_threads) {
	const int count = p_specs.size();
	Array out;
	if (count <= 0) {
		return out;
	}
	std::vector<HlodLayerJob> jobs(count);
	for (int i = 0; i < count; i++) {
		parse_hlod_job(Dictionary(p_specs[i]), i, jobs[i]);
	}
	std::vector<PackedByteArray> outputs(count);
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const bool nested = pool && (pool->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
			pool->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (count == 1 || p_max_threads == 1 || !pool || pool->get_thread_count() <= 1 || nested) {
		for (int i = 0; i < count; i++) {
			outputs[i] = encode_hlod_job(jobs[i]);
		}
	} else {
		const int cap = std::max(1, std::min(count, pool->get_thread_count()));
		const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
		HlodBatchState state{ &jobs, &outputs };
		const WorkerThreadPool::GroupID gid = pool->add_native_group_task(
				&hlod_group_worker,
				&state,
				count,
				tasks,
				true,
				SNAME("GardenBaker::bake_hlod_layers_batch"));
		pool->wait_for_group_task_completion(gid);
	}
	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = outputs[i];
	}
	return out;
}

} // namespace GardenBaker

Array GardenTextureBaker::bake_hlod_layers_batch(const Array &p_specs, int p_max_threads) {
	return GardenBaker::bake_hlod_layers_batch(p_specs, p_max_threads);
}
