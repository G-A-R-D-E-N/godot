/**************************************************************************/
/*  baker_cloth_batch.cpp                                                 */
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

#include "baker_cloth_batch.h"

#include "garden_texture_baker.h"

#include "core/math/vector3.h"
#include "core/object/worker_thread_pool.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace GardenBaker {
namespace {

constexpr float k_dt_min = 1e-4f;
constexpr float k_dt_max = 1.0f / 20.0f;
constexpr int k_max_substeps = 4;
constexpr float k_max_speed = 22.0f;
constexpr float k_capsule_margin = 0.012f;
constexpr float k_pi = 3.14159265358979323846f;

struct Capsule {
	Vector3 a;
	Vector3 b;
	float radius = 0.0f;
	float friction = 0.0f;
};

struct ChainJob {
	std::vector<Vector3> pos;
	std::vector<Vector3> prev;
	std::vector<Vector3> vel;
	std::vector<Vector3> anim;
	std::vector<Vector3> parent_vel;
	std::vector<float> rest_len;
	std::vector<float> max_swing;
	std::vector<float> blend;
	std::vector<Capsule> capsules;
	Vector3 gravity;
	Vector3 wind_vel;
	float wind_gust = 0.0f;
	float wind_frequency = 0.8f;
	float wind_time = 0.0f;
	float dt = 0.0f;
	float damping = 0.0f;
	int steps = 1;
	bool positional_wind = false;
	bool valid = false;
};

Vector3 clamp_speed(const Vector3 &p_v) {
	const float spd = p_v.length();
	return spd > k_max_speed ? p_v * (k_max_speed / spd) : p_v;
}

Vector3 rotate_vec(const Vector3 &p_v, const Vector3 &p_axis, float p_rad) {
	const float c = std::cos(p_rad);
	const float s = std::sin(p_rad);
	return p_v * c + p_axis.cross(p_v) * s + p_axis * (p_axis.dot(p_v) * (1.0f - c));
}

Vector3 normalize_cloth(const Vector3 &p_v) {
	const real_t scale = std::max({ std::abs(p_v.x), std::abs(p_v.y), std::abs(p_v.z) });
	return p_v.is_finite() && scale > 1e-7f ? (p_v / scale).normalized() : Vector3();
}

Vector3 swing_limited(const Vector3 &p_diff, const Vector3 &p_rest_dir, float p_cap) {
	if (p_cap >= k_pi) {
		return p_diff;
	}
	const float dist = p_diff.length();
	if (dist <= 1e-7f || p_rest_dir.length_squared() <= 0.5f) {
		return p_diff;
	}
	const Vector3 desired = p_diff / dist;
	const float angle = std::acos(std::clamp<real_t>(desired.dot(p_rest_dir), real_t(-1), real_t(1)));
	if (angle <= p_cap || angle <= 1e-5f) {
		return p_diff;
	}
	Vector3 axis = p_rest_dir.cross(desired);
	if (axis.length_squared() > 1e-10f) {
		axis = normalize_cloth(axis);
	} else {
		axis = std::abs(p_rest_dir.y) < 0.9f ? p_rest_dir.cross(Vector3(0, 1, 0)) : p_rest_dir.cross(Vector3(1, 0, 0));
		axis = normalize_cloth(axis);
	}
	if (axis.length_squared() <= 0.5f) {
		return p_diff;
	}
	return rotate_vec(desired, axis, -(angle - p_cap)) * dist;
}

bool resolve_capsule(const Vector3 &p_pos, const Vector3 &p_prev, const Capsule &p_cap, Vector3 &r_out) {
	const float min_dist = p_cap.radius + k_capsule_margin;
	if (!p_pos.is_finite() || !p_prev.is_finite() || !p_cap.a.is_finite() || !p_cap.b.is_finite() ||
			!std::isfinite(min_dist) || min_dist <= 0.0f) {
		return false;
	}
	const Vector3 ab = p_cap.b - p_cap.a;
	const float ab_len_sq = ab.length_squared();
	const float t = ab_len_sq > 1e-8f && std::isfinite(ab_len_sq) ? std::clamp(float((p_pos - p_cap.a).dot(ab)) / ab_len_sq, 0.0f, 1.0f) : 0.0f;
	const Vector3 closest = p_cap.a + ab * t;
	Vector3 delta = p_pos - closest;
	const float dist_sq = delta.length_squared();
	if (!std::isfinite(dist_sq) || dist_sq >= min_dist * min_dist) {
		return false;
	}
	if (dist_sq > 1e-10f) {
		delta /= std::sqrt(dist_sq);
	} else {
		const Vector3 fallback = std::abs(ab.y) < 0.9f ? Vector3(0, 1, 0) : Vector3(1, 0, 0);
		delta = normalize_cloth(ab.cross(fallback));
		if (delta.length_squared() < 0.5f) {
			delta = Vector3(0, 0, 1);
		}
	}
	const Vector3 displacement = closest + delta * min_dist - p_prev;
	const Vector3 normal_displacement = delta * float(displacement.dot(delta));
	const float friction = std::isfinite(p_cap.friction) ? std::clamp(p_cap.friction, 0.0f, 1.0f) : 0.0f;
	r_out = p_prev + normal_displacement + (displacement - normal_displacement) * (1.0f - friction);
	return true;
}

Vector3 evaluate_wind(const ChainJob &p_job, const Vector3 &p_pos, float p_speed, const Vector3 &p_dir, const Vector3 &p_side) {
	if (!p_job.positional_wind || p_speed <= 1e-4f) {
		return p_job.wind_vel;
	}
	const float along = p_pos.dot(p_dir);
	const float across = p_pos.dot(p_side);
	const float freq = std::max(p_job.wind_frequency, 0.1f);
	const float phase1 = along * 2.4f - p_job.wind_time * (2.6f + 0.45f * p_speed) * freq + across * 0.9f;
	const float phase2 = along * 4.2f - p_job.wind_time * (3.8f + 0.55f * p_speed) * freq - float(p_pos.y) * 1.4f;
	const float gust = std::clamp(p_job.wind_gust, 0.0f, 1.5f);
	const float wave_along = 0.55f * std::sin(phase1) + 0.25f * std::sin(phase2);
	const float wave_side = 0.40f * std::cos(phase1 * 0.85f + 0.7f) + 0.20f * std::sin(phase2 * 1.15f);
	const float wave_up = 0.14f * std::sin(phase1 * 1.3f - 0.4f);
	const Vector3 flutter = (p_dir * (0.22f * wave_along) + p_side * (0.28f * wave_side) + Vector3(0, 1, 0) * (0.10f * wave_up)) * (p_speed * (0.20f + 0.35f * gust));
	return p_job.wind_vel + flutter;
}

void step_substep(ChainJob &r_job, float p_sdt, float p_damp) {
	const size_t n = r_job.pos.size();
	r_job.pos[0] = r_job.anim[0];
	r_job.prev[0] = r_job.anim[0];
	r_job.vel[0] = Vector3();
	const float wind_spd = r_job.wind_vel.length();
	const float wind_scale = wind_spd <= 1e-4f ? 0.0f : std::clamp(wind_spd * 0.35f, 0.0f, 4.0f);
	const Vector3 wind_dir = wind_spd > 1e-4f ? r_job.wind_vel / wind_spd : Vector3();
	const Vector3 side_cross = Vector3(0, 1, 0).cross(wind_dir);
	const Vector3 wind_side = side_cross.length_squared() < 1e-4f ? Vector3(1, 0, 0) : normalize_cloth(side_cross);
	for (size_t i = 1; i < n; i++) {
		r_job.prev[i] = r_job.pos[i];
		const Vector3 pvel = (i - 1 < r_job.parent_vel.size()) ? r_job.parent_vel[i - 1] : Vector3();
		const Vector3 accel = r_job.gravity + (evaluate_wind(r_job, r_job.pos[i], wind_spd, wind_dir, wind_side) - pvel) * wind_scale;
		r_job.vel[i] = clamp_speed(r_job.vel[i] * p_damp + accel * p_sdt);
		r_job.pos[i] = r_job.prev[i] + r_job.vel[i] * p_sdt;
	}
	for (int iter = 0; iter < 3; iter++) {
		for (size_t i = 1; i < n; i++) {
			const float rest = r_job.rest_len[i - 1];
			if (rest <= 1e-6f) {
				continue;
			}
			const Vector3 anchor = (i == 1) ? r_job.anim[0] : r_job.pos[i - 1];
			const Vector3 rest_dir = normalize_cloth(r_job.anim[i] - r_job.anim[i - 1]);
			const Vector3 diff = swing_limited(r_job.pos[i] - anchor, rest_dir, std::max(r_job.max_swing[i - 1], 0.0f));
			const float dlen = diff.length();
			if (dlen <= 1e-7f) {
				continue;
			}
			const float blend = std::isfinite(r_job.blend[i - 1]) ? std::clamp(r_job.blend[i - 1], 0.0f, 1.0f) : 0.0f;
			const float corr = (dlen - rest) / dlen;
			Vector3 next = anchor + diff * (1.0f - corr * blend);
			if (blend < 1.0f) {
				next = r_job.anim[i].lerp(next, blend);
			}
			r_job.pos[i] = next;
		}
		for (size_t i = 1; i < n; i++) {
			if (!std::isfinite(r_job.blend[i - 1]) || r_job.blend[i - 1] <= 0.0f) {
				continue;
			}
			for (const Capsule &cap : r_job.capsules) {
				Vector3 corrected;
				if (resolve_capsule(r_job.pos[i], r_job.prev[i], cap, corrected)) {
					r_job.pos[i] = corrected;
				}
			}
		}
	}
	const float inv_sdt = 1.0f / p_sdt;
	for (size_t i = 1; i < n; i++) {
		r_job.vel[i] = clamp_speed((r_job.pos[i] - r_job.prev[i]) * inv_sdt);
	}
}

void run_chain_job(ChainJob &r_job) {
	if (!r_job.valid || r_job.pos.size() < 2 || !std::isfinite(r_job.dt) || r_job.dt <= 1e-6f) {
		return;
	}
	const float clamped_dt = std::clamp(r_job.dt, k_dt_min, k_dt_max);
	const int substeps = std::clamp(int(std::ceil(clamped_dt / (1.0f / 60.0f))), 1, k_max_substeps);
	const float sdt = clamped_dt / float(substeps);
	const float safe_damp = std::isfinite(r_job.damping) && r_job.damping > 0.0f ? r_job.damping : 0.0f;
	const float damp_factor = std::exp(-safe_damp * sdt);
	for (int s = 0; s < substeps * r_job.steps; s++) {
		step_substep(r_job, sdt, damp_factor);
	}
}

const char *parse_chain_job(const Dictionary &p_spec, ChainJob &r_job) {
	const PackedVector3Array pos = p_spec.get("positions", PackedVector3Array());
	const PackedVector3Array vel = p_spec.get("velocities", PackedVector3Array());
	const PackedVector3Array anim = p_spec.get("animated_positions", PackedVector3Array());
	const PackedVector3Array pvel = p_spec.get("parent_velocities", PackedVector3Array());
	const PackedFloat32Array rest = p_spec.get("rest_lengths", PackedFloat32Array());
	const PackedFloat32Array swing = p_spec.get("max_swings", PackedFloat32Array());
	const PackedFloat32Array blend = p_spec.get("blend_weights", PackedFloat32Array());
	const int n = pos.size();
	if (n < 2) {
		return "fewer than 2 positions";
	}
	if (vel.size() != n) {
		return "velocities size differs from positions";
	}
	if (anim.size() < n) {
		return "animated_positions has fewer entries than positions";
	}
	if (rest.size() < n - 1 || swing.size() < n - 1 || blend.size() < n - 1) {
		return "rest_lengths, max_swings or blend_weights has fewer than positions - 1 entries";
	}
	r_job.pos.assign(pos.ptr(), pos.ptr() + n);
	r_job.prev = r_job.pos;
	r_job.vel.assign(vel.ptr(), vel.ptr() + n);
	r_job.anim.assign(anim.ptr(), anim.ptr() + n);
	if (!pvel.is_empty()) {
		r_job.parent_vel.assign(pvel.ptr(), pvel.ptr() + pvel.size());
	}
	r_job.rest_len.assign(rest.ptr(), rest.ptr() + (n - 1));
	r_job.max_swing.assign(swing.ptr(), swing.ptr() + (n - 1));
	r_job.blend.assign(blend.ptr(), blend.ptr() + (n - 1));
	const PackedVector3Array cap_a = p_spec.get("capsules_a", PackedVector3Array());
	const PackedVector3Array cap_b = p_spec.get("capsules_b", PackedVector3Array());
	const PackedFloat32Array cap_r = p_spec.get("capsules_radius", PackedFloat32Array());
	const PackedFloat32Array cap_friction = p_spec.get("capsules_friction", PackedFloat32Array());
	const int caps = std::min({ int(cap_a.size()), int(cap_b.size()), int(cap_r.size()) });
	r_job.capsules.reserve(caps);
	for (int i = 0; i < caps; i++) {
		r_job.capsules.push_back(Capsule{ cap_a[i], cap_b[i], cap_r[i], i < cap_friction.size() ? cap_friction[i] : 0.0f });
	}
	r_job.gravity = p_spec.get("gravity", Vector3(0, -9.81f, 0));
	r_job.wind_vel = p_spec.get("wind_velocity", Vector3());
	r_job.positional_wind = p_spec.has("wind_time");
	const float gust = float(p_spec.get("wind_gust", 0.0f));
	const float frequency = float(p_spec.get("wind_frequency", 0.8f));
	const float time = float(p_spec.get("wind_time", 0.0f));
	r_job.wind_gust = std::isfinite(gust) ? gust : 0.0f;
	r_job.wind_frequency = std::isfinite(frequency) ? frequency : 0.8f;
	r_job.wind_time = std::isfinite(time) ? time : 0.0f;
	r_job.dt = float(p_spec.get("dt", 0.0f));
	r_job.damping = float(p_spec.get("damping", 0.0f));
	r_job.steps = std::clamp(int(p_spec.get("steps", 1)), 1, k_max_substeps);
	r_job.valid = true;
	return nullptr;
}

void cloth_group_worker(void *p_userdata, uint32_t p_index) {
	auto *jobs = static_cast<std::vector<ChainJob> *>(p_userdata);
	run_chain_job((*jobs)[p_index]);
}

} // namespace

Array step_cloth_chains_batch(const Array &p_chains, int p_max_threads) {
	const int count = p_chains.size();
	Array out;
	if (count <= 0) {
		return out;
	}
	std::vector<ChainJob> jobs(count);
	for (int i = 0; i < count; i++) {
		const char *reason = parse_chain_job(Dictionary(p_chains[i]), jobs[i]);
		if (reason) {
			WARN_PRINT(vformat("Garden cloth: chain %d skipped, %s.", i, reason));
		}
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const bool nested = pool &&
			(pool->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					pool->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (count == 1 || p_max_threads == 1 || !pool || nested) {
		for (int i = 0; i < count; i++) {
			run_chain_job(jobs[i]);
		}
	} else {
		const int cap = std::max(1, std::min(count, pool->get_thread_count()));
		const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
		const WorkerThreadPool::GroupID gid = pool->add_native_group_task(
				&cloth_group_worker,
				&jobs,
				count,
				tasks,
				true,
				SNAME("GardenBaker::step_cloth_chains_batch"));
		pool->wait_for_group_task_completion(gid);
	}
	out.resize(count);
	for (int i = 0; i < count; i++) {
		Dictionary d;
		PackedVector3Array p_out;
		PackedVector3Array v_out;
		const int n = int(jobs[i].pos.size());
		p_out.resize(n);
		v_out.resize(n);
		for (int k = 0; k < n; k++) {
			p_out.set(k, jobs[i].pos[k]);
			v_out.set(k, jobs[i].vel[k]);
		}
		d["positions"] = p_out;
		d["velocities"] = v_out;
		out[i] = d;
	}
	return out;
}

} // namespace GardenBaker

Array GardenTextureBaker::step_cloth_chains_batch(const Array &p_chains, int p_max_threads) {
	return GardenBaker::step_cloth_chains_batch(p_chains, p_max_threads);
}
