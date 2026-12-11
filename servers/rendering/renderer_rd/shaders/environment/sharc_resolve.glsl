#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#include "sharc_cache_inc.glsl"

layout(push_constant, std430) uniform Params {
	uint capacity;
	uint frame_index;
	uint stale_frames;
	uint clear_all;
	float max_history;
	float min_blend;
	uint pad0;
	uint pad1;
}
params;

layout(set = 0, binding = 0, std430) restrict buffer SharcResolvedBuffer {
	SharcResolvedEntry entries[];
}
sharc_resolved;

layout(set = 0, binding = 1, std430) restrict buffer SharcAccumBuffer {
	SharcAccumEntry entries[];
}
sharc_accum;

void main() {
	uint idx = gl_GlobalInvocationID.x;
	if (idx >= params.capacity) {
		return;
	}

	SharcAccumEntry acc = sharc_accum.entries[idx];
	sharc_accum.entries[idx].r = 0u;
	sharc_accum.entries[idx].g = 0u;
	sharc_accum.entries[idx].b = 0u;
	sharc_accum.entries[idx].count = 0u;

	if (params.clear_all != 0u) {
		sharc_resolved.entries[idx].radiance_samples = vec4(0.0);
		sharc_resolved.entries[idx].key_frame = uvec4(0u);
		return;
	}

	SharcResolvedEntry cur = sharc_resolved.entries[idx];
	bool occupied = (cur.key_frame.x != 0u) || (cur.key_frame.y != 0u);
	if (!occupied) {
		return;
	}

	if (acc.count > 0u) {
		float inv_scale = 1.0 / (SHARC_FIXED_SCALE * float(acc.count));
		vec3 frame_rad = vec3(float(acc.r), float(acc.g), float(acc.b)) * inv_scale;
		float prev_samples = max(cur.radiance_samples.a, 0.0);
		float next_samples = min(prev_samples + float(acc.count), params.max_history);
		float alpha = prev_samples <= 0.0 ? 1.0 : max(float(acc.count) / max(next_samples, 1.0), params.min_blend);
		vec3 blended = mix(cur.radiance_samples.rgb, frame_rad, clamp(alpha, 0.0, 1.0));
		sharc_resolved.entries[idx].radiance_samples = vec4(blended, next_samples);
		sharc_resolved.entries[idx].key_frame.z = params.frame_index;
		return;
	}

	uint age = params.frame_index - cur.key_frame.z;
	if (age > params.stale_frames) {
		sharc_resolved.entries[idx].radiance_samples = vec4(0.0);
		sharc_resolved.entries[idx].key_frame = uvec4(0u);
	}
}
