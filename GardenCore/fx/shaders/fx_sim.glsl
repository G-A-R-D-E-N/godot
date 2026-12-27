#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#define FX_SHAPE_POINT 0u
#define FX_SHAPE_BOX 1u
#define FX_SHAPE_SPHERE 2u
#define FX_SHAPE_CYLINDER 3u
#define FX_SHAPE_MESH 4u

#define FX_RENDER_SPRITE 0u
#define FX_ALIGN_VELOCITY 1u
#define FX_MESH_FACE_SURFACE 3u
#define FX_MESH_EDGE_SURFACE 4u
#define FX_MESH_VELOCITY_NORMALS 1u
#define FX_MESH_VELOCITY_RANDOM 2u
#define FX_EMISSION_HEADER 4u

#define FX_MAX_FORCES 8u
#define FX_FORCE_DIRECTIONAL 0u
#define FX_FORCE_RADIAL 1u
#define FX_FORCE_VORTEX 2u
#define FX_FORCE_DRAG 3u
#define FX_FORCE_TURBULENCE 4u
#define FX_FORCE_AIR_VORTEX 5u
#define FX_SYMMETRY_CYLINDRICAL 1u
#define FX_SYMMETRY_PLANAR 2u
#define FX_DECAY_LINEAR 1u
#define FX_DECAY_EXPONENTIAL 2u
#define FX_FORCE_FLAG_WORLD_AXIS 1u

#define FX_MAX_COLLIDERS 4u
#define FX_COLLIDER_SPHERE 1u
#define FX_COLLIDER_DIE 16u
#define FX_COLLIDER_SPAWN 32u
#define FX_COLLIDER_REST 64u
#define FX_SPAWN_ON_DEATH 1u
#define FX_MAX_CHILDREN_PER_EVENT 64u
#define FX_COLLIDER_SKIN 0.001
#define FX_COLLIDER_SPAWN_SPEED 0.05

#define FX_STATIC_COLLIDE 1u
#define FX_STATIC_FLIPBOOK_RANDOM 4u
#define FX_STATIC_MESH_ROTATION 8u
#define FX_STATIC_FLIPBOOK_FPS 16u
#define FX_STATIC_CONSERVE_MASS 32u
#define FX_STATIC_DIRECTION_ANGLES 64u
#define FX_STATIC_VARIATION_ABSOLUTE 128u
#define FX_STATIC_SPEED_ASPECT 256u
#define FX_STATIC_FLIPBOOK_HOLD 512u
#define FX_STATIC_SPIN_RANDOM_SIGN 1024u
#define FX_STATIC_ROTATION_RANDOM_AXIS 2048u
#define FX_STATIC_GRAVITY_WORLD 4096u
#define FX_STATIC_ROTATION_HORIZONTAL_AXIS 8192u
#define FX_STATIC_REST 16384u
#define FX_AIR_NOISE_NORM 0.943
#define FX_REST_LIFT_CLEAR 0.03
#define FX_SPLAT_MAX_AMOUNT 1048576.0
#define FX_NO_HEAT 0xFFFFFFFFu

#define FX_DISPATCH_WRITE 1u
#define FX_DISPATCH_WRITE_PREVIOUS 2u

#define FX_CURVE_SAMPLES 32u
#define FX_TAU 6.28318530718

struct Particle {
	vec4 position_age;
	vec4 velocity_life;
	vec4 spin;
	vec4 extra;
};

struct ForceParams {
	vec4 center_type;
	vec4 axis_decay;
	vec4 shape;
};

struct EmitterParams {
	vec4 shape_extents;
	vec4 direction_spread;
	vec4 speed;
	vec4 aspect;
	vec4 flipbook_range;
	vec4 size;
	vec4 flipbook;
	vec4 color;
	vec4 collision;
	uvec4 info;
	float size_curve[FX_CURVE_SAMPLES];
	vec4 color_curve[FX_CURVE_SAMPLES];
	vec4 motion;
	vec4 rotation_axis;
	ForceParams forces[FX_MAX_FORCES];
	vec4 spawn_rule;
	vec4 spawn_extra;
	uvec4 spawn_info;
	vec4 colliders[FX_MAX_COLLIDERS];
};

struct EmitterFrame {
	vec4 emitter_x;
	vec4 emitter_y;
	vec4 emitter_z;
	vec4 velocity_dt;
	vec4 plane;
	uvec4 spawn;
	vec4 time;
	vec4 birth;
	vec4 birth_size;
	vec4 birth_angles;
	vec4 field;
	vec4 forces;
	vec4 force_scale[2];
	vec4 world_x;
	vec4 world_y;
	vec4 world_z;
	vec4 wind;
	vec4 colliders[12];
};

layout(set = 0, binding = 0, std430) restrict buffer Particles {
	Particle data[];
}
particles;

layout(set = 0, binding = 1, std430) restrict readonly buffer Params {
	EmitterParams p;
}
params;

#ifdef MODE_SPLAT

layout(set = 0, binding = 4, std430) restrict buffer Accum {
	uint data[];
}
accum;

layout(push_constant, std430) uniform SplatPush {
	vec4 lattice_x;
	vec4 lattice_y;
	vec4 lattice_z;
	uvec4 target;
	vec4 splat;
	uvec4 info;
	vec4 heat;
}
push;

#else

layout(set = 0, binding = 2, std430) restrict readonly buffer Frames {
	EmitterFrame data[];
}
frames;

layout(set = 0, binding = 3, std430) restrict writeonly buffer Instances {
	float data[];
}
instances;

layout(set = 0, binding = 5, std430) restrict readonly buffer Emission {
	float data[];
}
emission;

struct SpawnRecord {
	vec4 position_generation;
	vec4 velocity;
};

layout(set = 0, binding = 6, std430) restrict buffer Events {
	uint header[12];
	SpawnRecord records[];
}
events;

layout(push_constant, std430) uniform SimPush {
	uint frame_index;
	uint capacity;
	uint mm_current;
	uint mm_previous;
	uint mm_stride;
	uint flags;
	uint ring;
	uint event_step;
}
push;

#endif

uint fx_hash(uint p_value) {
	uint state = p_value * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

float fx_rand(inout uint r_state) {
	r_state = fx_hash(r_state);
	return float(r_state >> 8u) * (1.0 / 16777216.0);
}

float fx_curve_size(float p_t) {
	float x = clamp(p_t, 0.0, 1.0) * float(FX_CURVE_SAMPLES - 1u);
	uint i = min(uint(x), FX_CURVE_SAMPLES - 2u);
	return mix(params.p.size_curve[i], params.p.size_curve[i + 1u], x - float(i));
}

vec4 fx_curve_color(float p_t) {
	float x = clamp(p_t, 0.0, 1.0) * float(FX_CURVE_SAMPLES - 1u);
	uint i = min(uint(x), FX_CURVE_SAMPLES - 2u);
	return mix(params.p.color_curve[i], params.p.color_curve[i + 1u], x - float(i));
}

#ifdef MODE_SPLAT

void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= push.info.x) {
		return;
	}
	Particle part = particles.data[index];
	if (part.velocity_life.w <= 0.0) {
		return;
	}
	float t = clamp(part.position_age.w / part.velocity_life.w, 0.0, 1.0);
	vec3 pos = part.position_age.xyz;
	vec3 l = vec3(dot(push.lattice_x.xyz, pos) + push.lattice_x.w, dot(push.lattice_y.xyz, pos) + push.lattice_y.w, dot(push.lattice_z.xyz, pos) + push.lattice_z.w);
	float radius_m = 0.5 * part.spin.z * fx_curve_size(t);
	float radius = clamp(radius_m * push.splat.y, 1.0, push.splat.w);
	float density = push.splat.z * params.p.color.a * fx_curve_color(t).a;
	if ((params.p.info.y & FX_STATIC_CONSERVE_MASS) != 0u) {
		float birth = clamp(0.5 * part.spin.z * fx_curve_size(0.0) * push.splat.y, 1.0, push.splat.w);
		float ratio = birth / radius;
		density *= ratio * ratio * ratio;
	}
	if (!(density > 0.0)) {
		return;
	}
	vec3 vel = part.velocity_life.xyz;
	vec3 vl = vec3(dot(push.lattice_x.xyz, vel), dot(push.lattice_y.xyz, vel), dot(push.lattice_z.xyz, vel));
	float vlen = length(vl);
	float along = min(radius + 0.5 * vlen * params.p.speed.w, max(radius, push.splat.w));
	vec3 axis = vec3(0.0);
	vec3 reach = vec3(radius);
	if (along > radius && vlen > 0.0) {
		axis = vl / vlen;
		reach = sqrt(vec3(radius * radius) + (along * along - radius * radius) * axis * axis);
		density *= radius / along;
	} else {
		along = radius;
	}
	ivec3 dims = ivec3(push.target.yzw);
	ivec3 lo = max(ivec3(ceil(l - reach)), ivec3(0));
	ivec3 hi = min(ivec3(floor(l + reach)), dims - 1);
	if (any(greaterThan(lo, hi))) {
		return;
	}
	float inv_r2 = 1.0 / (radius * radius);
	float inv_delta = (1.0 / (along * along)) - inv_r2;
	float scale = push.splat.x * density;
	float kk = mix(push.heat.x, push.heat.y, t);
	bool hot = push.info.y != FX_NO_HEAT && kk > 0.0;
	uint dither = fx_hash(index ^ floatBitsToUint(part.position_age.w));
	for (int z = lo.z + int(gl_WorkGroupID.y); z <= hi.z; z += int(gl_NumWorkGroups.y)) {
		float dz = float(z) - l.z;
		float dz2 = dz * dz;
		float dp_z = dz * axis.z;
		uint z_base = uint(dims.y) * uint(z);
		uint hash_z = dither + 9277u * uint(z);
		for (int y = lo.y + int(gl_WorkGroupID.z); y <= hi.y; y += int(gl_NumWorkGroups.z)) {
			float dy = float(y) - l.y;
			float dyz2 = dy * dy + dz2;
			float dp_yz = dy * axis.y + dp_z;
			uint yz_base = uint(dims.x) * (uint(y) + z_base);
			uint hash_yz = hash_z + 1973u * uint(y);
			for (int x = lo.x; x <= hi.x; x++) {
				float dx = float(x) - l.x;
				float dp = dx * axis.x + dp_yz;
				float d2 = (dx * dx + dyz2) * inv_r2 + (dp * dp) * inv_delta;
				if (d2 < 1.0) {
					float one_minus_d2 = 1.0 - d2;
					float w = one_minus_d2 * one_minus_d2;
					float jitter = float(fx_hash(hash_yz + uint(x)) >> 8u) * (1.0 / 16777216.0);
					float share = min(w * scale, FX_SPLAT_MAX_AMOUNT);
					uint amount = uint(share + jitter);
					uint point = uint(x) + yz_base;
					if (amount > 0u) {
						atomicAdd(accum.data[push.target.x + point], amount);
					}
					if (hot) {
						uint heat = uint(share * kk + jitter);
						if (heat > 0u) {
							atomicAdd(accum.data[push.info.y + point], heat);
						}
					}
				}
			}
		}
	}
}

#else

float fx_noise(vec3 p_pos) {
	vec3 i = floor(p_pos);
	vec3 f = p_pos - i;
	vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	uvec3 q0 = uvec3(ivec3(i) + ivec3(32768));
	uvec3 q1 = q0 + 1u;
	uint hz0 = fx_hash(q0.z), hz1 = fx_hash(q1.z);
	uint h00 = fx_hash(q0.y ^ hz0), h10 = fx_hash(q1.y ^ hz0);
	uint h01 = fx_hash(q0.y ^ hz1), h11 = fx_hash(q1.y ^ hz1);
	float a = mix(float(fx_hash(q0.x ^ h00)), float(fx_hash(q1.x ^ h00)), u.x);
	float b = mix(float(fx_hash(q0.x ^ h10)), float(fx_hash(q1.x ^ h10)), u.x);
	float c = mix(float(fx_hash(q0.x ^ h01)), float(fx_hash(q1.x ^ h01)), u.x);
	float d = mix(float(fx_hash(q0.x ^ h11)), float(fx_hash(q1.x ^ h11)), u.x);
	return mix(mix(a, b, u.y), mix(c, d, u.y), u.z) * (2.0 / 4294967295.0) - 1.0;
}

vec3 fx_curl(vec3 p_pos) {
	const float e = 0.1;
	vec3 p_y = p_pos + vec3(31.416, 17.723, 5.309);
	vec3 p_z = p_pos + vec3(-11.113, 47.207, 23.905);
	float dy_z = fx_noise(p_z + vec3(0.0, e, 0.0)) - fx_noise(p_z - vec3(0.0, e, 0.0));
	float dz_y = fx_noise(p_y + vec3(0.0, 0.0, e)) - fx_noise(p_y - vec3(0.0, 0.0, e));
	float dz_x = fx_noise(p_pos + vec3(0.0, 0.0, e)) - fx_noise(p_pos - vec3(0.0, 0.0, e));
	float dx_z = fx_noise(p_z + vec3(e, 0.0, 0.0)) - fx_noise(p_z - vec3(e, 0.0, 0.0));
	float dx_y = fx_noise(p_y + vec3(e, 0.0, 0.0)) - fx_noise(p_y - vec3(e, 0.0, 0.0));
	float dy_x = fx_noise(p_pos + vec3(0.0, e, 0.0)) - fx_noise(p_pos - vec3(0.0, e, 0.0));
	return vec3(dy_z - dz_y, dz_x - dx_z, dx_y - dy_x) * (0.5 / e);
}

vec3 fx_shape_point(inout uint r_seed) {
	vec3 e = params.p.shape_extents.xyz;
	uint shape = params.p.info.x;
	if (shape == FX_SHAPE_BOX) {
		return (vec3(fx_rand(r_seed), fx_rand(r_seed), fx_rand(r_seed)) * 2.0 - 1.0) * e;
	}
	if (shape == FX_SHAPE_SPHERE) {
		float z = fx_rand(r_seed) * 2.0 - 1.0;
		float a = fx_rand(r_seed) * FX_TAU;
		float s = sqrt(max(1.0 - z * z, 0.0));
		float r = e.x * pow(fx_rand(r_seed), 1.0 / 3.0);
		return vec3(s * cos(a), z, s * sin(a)) * r;
	}
	if (shape == FX_SHAPE_CYLINDER) {
		float a = fx_rand(r_seed) * FX_TAU;
		float r = e.x * sqrt(fx_rand(r_seed));
		return vec3(cos(a) * r, (fx_rand(r_seed) * 2.0 - 1.0) * e.y, sin(a) * r);
	}
	return vec3(0.0);
}

vec3 fx_emission_vec(uint p_index) {
	return vec3(emission.data[p_index], emission.data[p_index + 1u], emission.data[p_index + 2u]);
}

vec3 fx_mesh_point(inout uint r_seed, out vec3 r_normal) {
	r_normal = vec3(0.0);
	uint count = floatBitsToUint(emission.data[0]);
	if (count == 0u) {
		return vec3(0.0);
	}
	uint stride = floatBitsToUint(emission.data[2]);
	float u = fx_rand(r_seed) * emission.data[1];
	uint lo = 0u;
	uint hi = count - 1u;
	while (lo < hi) {
		uint mid = (lo + hi) >> 1u;
		if (emission.data[FX_EMISSION_HEADER + mid] > u) {
			hi = mid;
		} else {
			lo = mid + 1u;
		}
	}
	uint base = FX_EMISSION_HEADER + count + lo * stride;
	uint mode = (params.p.info.w >> 4u) & 15u;
	vec3 p0 = fx_emission_vec(base);
	vec3 n0 = fx_emission_vec(base + 3u);
	if (mode == FX_MESH_FACE_SURFACE && stride >= 18u) {
		float r1 = sqrt(fx_rand(r_seed));
		float r2 = fx_rand(r_seed);
		vec3 w = vec3(1.0 - r1, r1 * (1.0 - r2), r1 * r2);
		r_normal = n0 * w.x + fx_emission_vec(base + 9u) * w.y + fx_emission_vec(base + 15u) * w.z;
		return p0 * w.x + fx_emission_vec(base + 6u) * w.y + fx_emission_vec(base + 12u) * w.z;
	}
	if (mode == FX_MESH_EDGE_SURFACE && stride >= 12u) {
		float f = fx_rand(r_seed);
		r_normal = mix(n0, fx_emission_vec(base + 9u), f);
		return mix(p0, fx_emission_vec(base + 6u), f);
	}
	r_normal = n0;
	return p0;
}

vec3 fx_cone(vec3 p_axis, float p_cos_spread, inout uint r_seed) {
	float c = mix(1.0, p_cos_spread, fx_rand(r_seed));
	float s = sqrt(max(1.0 - c * c, 0.0));
	float a = fx_rand(r_seed) * FX_TAU;
	vec3 up = abs(p_axis.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	vec3 t = normalize(cross(up, p_axis));
	vec3 b = cross(p_axis, t);
	return normalize(p_axis * c + (t * cos(a) + b * sin(a)) * s);
}

vec3 fx_angles(vec3 p_axis, vec4 p_angles, inout uint r_seed) {
	float declination = p_angles.x + (fx_rand(r_seed) * 2.0 - 1.0) * p_angles.y;
	float azimuth = p_angles.z + (fx_rand(r_seed) * 2.0 - 1.0) * p_angles.w;
	vec3 ref = abs(p_axis.x) < 0.999 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, -1.0);
	vec3 x_axis = normalize(ref - p_axis * dot(p_axis, ref));
	vec3 y_axis = cross(p_axis, x_axis);
	return normalize(p_axis * cos(declination) + (x_axis * cos(azimuth) + y_axis * sin(azimuth)) * sin(declination));
}

vec3 fx_xform(EmitterFrame p_frame, vec3 p_pos) {
	return vec3(dot(p_frame.emitter_x.xyz, p_pos) + p_frame.emitter_x.w, dot(p_frame.emitter_y.xyz, p_pos) + p_frame.emitter_y.w, dot(p_frame.emitter_z.xyz, p_pos) + p_frame.emitter_z.w);
}

vec3 fx_basis(EmitterFrame p_frame, vec3 p_dir) {
	return vec3(dot(p_frame.emitter_x.xyz, p_dir), dot(p_frame.emitter_y.xyz, p_dir), dot(p_frame.emitter_z.xyz, p_dir));
}

vec3 fx_world_dir(EmitterFrame p_frame, vec3 p_dir) {
	return vec3(dot(p_frame.world_x.xyz, p_dir), dot(p_frame.world_y.xyz, p_dir), dot(p_frame.world_z.xyz, p_dir));
}

float fx_force_falloff(ForceParams p_force, float p_dist) {
	uint decay = (floatBitsToUint(p_force.center_type.w) >> 8u) & 15u;
	float f = 1.0;
	if (decay == FX_DECAY_LINEAR) {
		f = max(1.0 - p_force.axis_decay.w * p_dist, 0.0);
	} else if (decay == FX_DECAY_EXPONENTIAL) {
		f = exp(-p_force.axis_decay.w * p_dist);
	}
	if (p_force.shape.x > 0.0 && p_dist > p_force.shape.x) {
		f *= p_force.shape.y > 0.0 ? clamp(1.0 - (p_dist - p_force.shape.x) / p_force.shape.y, 0.0, 1.0) : 0.0;
	}
	return f;
}

vec3 fx_force_axis(EmitterFrame p_frame, ForceParams p_force) {
	bool world = ((floatBitsToUint(p_force.center_type.w) >> 12u) & FX_FORCE_FLAG_WORLD_AXIS) != 0u;
	vec3 a = world ? fx_world_dir(p_frame, p_force.axis_decay.xyz) : fx_basis(p_frame, p_force.axis_decay.xyz);
	float len = length(a);
	return len > 1.0e-6 ? a / len : vec3(0.0);
}

float fx_unit_hash(Particle p_part, uint p_salt) {
	return float(fx_hash(floatBitsToUint(p_part.extra.z) ^ p_salt) >> 8u) * (1.0 / 16777216.0);
}

vec3 fx_spin_axis(Particle p_part) {
	if ((params.p.info.y & FX_STATIC_ROTATION_HORIZONTAL_AXIS) != 0u) {
		float az = fx_unit_hash(p_part, 0x5bd1e995u) * FX_TAU;
		return vec3(cos(az), 0.0, sin(az));
	}
	if ((params.p.info.y & FX_STATIC_ROTATION_RANDOM_AXIS) != 0u) {
		uint h = fx_hash(floatBitsToUint(p_part.extra.z) ^ 0x5bd1e995u);
		float z = float(h >> 8u) * (2.0 / 16777216.0) - 1.0;
		h = fx_hash(h);
		float az = float(h >> 8u) * (FX_TAU / 16777216.0);
		float rs = sqrt(max(1.0 - z * z, 0.0));
		return vec3(rs * cos(az), z, rs * sin(az));
	}
	return params.p.rotation_axis.xyz;
}

bool fx_flutters(Particle p_part) {
	return params.p.motion.z > 0.0 && fx_unit_hash(p_part, 0x68e31da4u) < params.p.motion.z;
}

bool fx_resting(Particle p_part) {
	return (params.p.info.y & FX_STATIC_REST) != 0u && p_part.extra.w <= -0.5;
}

float fx_angle(Particle p_part) {
	if (!fx_resting(p_part) && fx_flutters(p_part)) {
		return p_part.spin.x + params.p.motion.w * sin(p_part.spin.y * p_part.position_age.w);
	}
	return p_part.spin.x;
}

void fx_rotation(vec3 p_axis, float p_angle, out vec3 r_row0, out vec3 r_row1, out vec3 r_row2) {
	vec3 a = p_axis;
	float c = cos(p_angle);
	float n = sin(p_angle);
	float k = 1.0 - c;
	r_row0 = vec3(c + a.x * a.x * k, a.x * a.y * k - a.z * n, a.x * a.z * k + a.y * n);
	r_row1 = vec3(a.y * a.x * k + a.z * n, c + a.y * a.y * k, a.y * a.z * k - a.x * n);
	r_row2 = vec3(a.z * a.x * k - a.y * n, a.z * a.y * k + a.x * n, c + a.z * a.z * k);
}

vec3 fx_relax(vec3 p_u, vec3 p_accel, float p_k, float p_dt) {
	if (p_k < 1.0e-4) {
		return p_u + p_accel * p_dt;
	}
	float x = p_k * p_dt, e = exp(-x);
	float m = x < 1.0e-3 ? x - 0.5 * x * x : 1.0 - e;
	return p_u * e + p_accel * (m / p_k);
}

vec3 fx_noise_offset(uint p_step) {
	uint h0 = fx_hash(p_step ^ 0x7feb352du);
	uint h1 = fx_hash(h0);
	uint h2 = fx_hash(h1);
	return vec3(float(h0 >> 8u), float(h1 >> 8u), float(h2 >> 8u)) * (256.0 / 16777216.0);
}

vec3 fx_air_noise(vec3 p_pos, float p_time) {
	float i = floor(max(p_time, 0.0));
	float w = (max(p_time, 0.0) - i) * (0.25 * FX_TAU);
	uint step_index = uint(i);
	vec3 a = fx_curl(p_pos + fx_noise_offset(step_index));
	vec3 b = fx_curl(p_pos + fx_noise_offset(step_index + 1u));
	return (a * cos(w) + b * sin(w)) * FX_AIR_NOISE_NORM;
}

vec3 fx_air(EmitterFrame p_frame, vec3 p_pos) {
	vec3 wind = fx_world_dir(p_frame, p_frame.wind.xyz);
	vec3 air = wind;
	float sigma = params.p.size.x * length(wind) + params.p.speed.x;
	if (sigma > 0.0) {
		air += fx_air_noise(p_pos * params.p.size.y, p_frame.time.x * params.p.size.z) * sigma;
	}
	uint force_count = min((params.p.info.w >> 12u) & 15u, FX_MAX_FORCES);
	for (uint i = 0u; i < force_count; i++) {
		ForceParams force = params.p.forces[i];
		if ((floatBitsToUint(force.center_type.w) & 15u) != FX_FORCE_AIR_VORTEX) {
			continue;
		}
		float s = p_frame.force_scale[i >> 2u][i & 3u];
		float rc = force.shape.x;
		vec3 axis = fx_force_axis(p_frame, force);
		if (s == 0.0 || rc <= 0.0 || dot(axis, axis) == 0.0) {
			continue;
		}
		vec3 d = p_pos - fx_xform(p_frame, force.center_type.xyz);
		float h = dot(d, axis);
		vec3 rv = d - axis * h;
		float r = length(rv);
		float ro = max(force.shape.y, rc * 1.001);
		if (h < 0.0 || r >= ro) {
			continue;
		}
		float fade = 1.0 - smoothstep(rc, ro, r);
		float fh = clamp(1.0 - h / max(force.axis_decay.w, 1.0e-3), 0.0, 1.0);
		float q = r / rc;
		float sa = abs(s);
		air += axis * (force.shape.w * sa * exp(-q * q) * fh);
		if (r > 1.0e-4) {
			vec3 radial = rv / r;
			air += cross(axis, radial) * (s * min(q, rc / r) * fade);
			air -= radial * (force.shape.z * sa * min(q, 1.0) * fade * fh);
		}
	}
	return air;
}

vec3 fx_rest_normal(EmitterFrame p_frame, uint p_collider, vec3 p_pos) {
	vec3 n = p_frame.colliders[p_collider * 3u + 1u].xyz;
	if ((floatBitsToUint(params.p.colliders[p_collider].z) & 15u) == FX_COLLIDER_SPHERE) {
		vec3 d = p_pos - p_frame.colliders[p_collider * 3u].xyz;
		float len = length(d);
		if (len > 1.0e-6) {
			n = d / len;
		}
	}
	return n;
}

uint fx_rest_collider(Particle p_part) {
	return uint(max(-p_part.extra.w - 0.5, 0.0));
}

vec4 fx_rest_state(EmitterFrame p_frame, Particle p_part) {
	uint collider_count = min((params.p.info.w >> 16u) & 7u, FX_MAX_COLLIDERS);
	if (p_part.velocity_life.w <= 0.0 || !fx_resting(p_part) || fx_rest_collider(p_part) >= collider_count) {
		return vec4(0.0);
	}
	return vec4(fx_rest_normal(p_frame, fx_rest_collider(p_part), p_part.position_age.xyz), 1.0);
}

bool fx_rest_step(EmitterFrame p_frame, inout Particle r_part, float p_age, float p_dt) {
	if (!fx_resting(r_part)) {
		return false;
	}
	uint collider_count = min((params.p.info.w >> 16u) & 7u, FX_MAX_COLLIDERS);
	uint rc = fx_rest_collider(r_part);
	if (rc >= collider_count) {
		r_part.extra.w = 0.0;
		return false;
	}
	vec3 pos = r_part.position_age.xyz;
	vec3 n = fx_rest_normal(p_frame, rc, pos);
	float lift = params.p.speed.y;
	if (lift > 0.0) {
		vec3 air = fx_air(p_frame, pos);
		float up = dot(air, n);
		vec3 tangent = air - n * up;
		float slide = length(tangent);
		float limit = lift * (0.6 + 0.8 * fx_unit_hash(r_part, 0x2f6b7a91u));
		if (slide > limit || up * p_frame.forces.w > length(p_frame.forces.xyz)) {
			r_part.extra.w = 0.0;
			r_part.position_age.xyz = pos + n * FX_REST_LIFT_CLEAR;
			r_part.velocity_life.xyz = air * 0.3 + n * 0.5;
			return false;
		}
		if (slide > params.p.collision.w * limit) {
			pos += tangent * (0.3 * p_dt);
		}
	}
	vec4 c0 = p_frame.colliders[rc * 3u];
	vec4 c1 = p_frame.colliders[rc * 3u + 1u];
	vec4 c2 = p_frame.colliders[rc * 3u + 2u];
	float offset = params.p.shape_extents.w;
	if ((floatBitsToUint(params.p.colliders[rc].z) & 15u) == FX_COLLIDER_SPHERE) {
		pos = c0.xyz + fx_rest_normal(p_frame, rc, pos) * (c2.w + offset);
	} else {
		pos -= c1.xyz * (dot(c1.xyz, pos - c0.xyz) - offset);
		vec3 rel = pos - c0.xyz;
		bool inside_x = c0.w <= 0.0 || abs(dot(rel, c2.xyz)) <= c0.w;
		bool inside_z = c1.w <= 0.0 || abs(dot(rel, cross(c2.xyz, c1.xyz))) <= c1.w;
		if (!(inside_x && inside_z)) {
			r_part.extra.w = 0.0;
		}
	}
	r_part.position_age = vec4(pos, p_age);
	r_part.velocity_life.xyz = vec3(0.0);
	return true;
}

void fx_write(uint p_instance, Particle p_part, vec4 p_rest, float p_size_scale) {
	uint base = p_instance * push.mm_stride;
	if (p_part.velocity_life.w <= 0.0) {
		for (uint i = 0u; i < 12u; i++) {
			instances.data[base + i] = 0.0;
		}
		for (uint i = 12u; i < push.mm_stride; i++) {
			instances.data[base + i] = 0.0;
		}
		return;
	}
	float t = clamp(p_part.position_age.w / p_part.velocity_life.w, 0.0, 1.0);
	float s = max(p_part.spin.z * fx_curve_size(t) * p_size_scale, 0.0);
	vec3 pos = p_part.position_age.xyz;
	vec3 vel = p_part.velocity_life.xyz;
	float speed = length(vel);
	float rot = fx_angle(p_part);
	float height = s;
	if (params.p.info.z == FX_RENDER_SPRITE) {
		float aspect = params.p.aspect.x;
		if ((params.p.info.y & FX_STATIC_SPEED_ASPECT) != 0u) {
			float range = params.p.aspect.w - params.p.aspect.z;
			float k = range > 1.0e-6 ? clamp((speed - params.p.aspect.z) / range, 0.0, 1.0) : step(params.p.aspect.w, speed);
			aspect = mix(params.p.aspect.x, params.p.aspect.y, k);
		}
		height = s * max(aspect, 0.0) + speed * params.p.speed.w;
	}
	vec3 r0 = vec3(s, 0.0, 0.0);
	vec3 r1 = vec3(0.0, height, 0.0);
	vec3 r2 = vec3(0.0, 0.0, s);
	if (p_rest.w > 0.0 && (params.p.info.y & FX_STATIC_MESH_ROTATION) != 0u) {
		vec3 n = p_rest.xyz;
		vec3 ref = abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0);
		vec3 t = normalize(ref - n * dot(n, ref));
		vec3 side = t * cos(rot) + cross(n, t) * sin(rot);
		mat3 rows = transpose(mat3(side * s, n * height, cross(side, n) * s));
		r0 = rows[0];
		r1 = rows[1];
		r2 = rows[2];
	} else if ((params.p.info.w & 15u) == FX_ALIGN_VELOCITY) {
		vec3 along = speed > 1.0e-6 ? vel / speed : vec3(0.0, 1.0, 0.0);
		vec3 ref = abs(along.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
		vec3 side = normalize(cross(ref, along));
		mat3 rows = transpose(mat3(side * s, along * height, cross(side, along) * s));
		r0 = rows[0];
		r1 = rows[1];
		r2 = rows[2];
	} else if ((params.p.info.y & FX_STATIC_MESH_ROTATION) != 0u) {
		fx_rotation(fx_spin_axis(p_part), rot, r0, r1, r2);
		vec3 scale = vec3(s, height, s);
		r0 *= scale;
		r1 *= scale;
		r2 *= scale;
	}
	instances.data[base + 0u] = r0.x;
	instances.data[base + 1u] = r0.y;
	instances.data[base + 2u] = r0.z;
	instances.data[base + 3u] = pos.x;
	instances.data[base + 4u] = r1.x;
	instances.data[base + 5u] = r1.y;
	instances.data[base + 6u] = r1.z;
	instances.data[base + 7u] = pos.y;
	instances.data[base + 8u] = r2.x;
	instances.data[base + 9u] = r2.y;
	instances.data[base + 10u] = r2.z;
	instances.data[base + 11u] = pos.z;
	if (push.mm_stride < 20u) {
		return;
	}
	vec4 color = params.p.color * fx_curve_color(t);
	instances.data[base + 12u] = color.r;
	instances.data[base + 13u] = color.g;
	instances.data[base + 14u] = color.b;
	instances.data[base + 15u] = color.a;
	float frames = max(params.p.flipbook.x, 1.0);
	float end1 = params.p.flipbook.z + 1.0;
	float frame;
	if ((params.p.info.y & FX_STATIC_FLIPBOOK_FPS) != 0u) {
		float jitter = params.p.flipbook_range.w > 0.0 ? p_part.extra.w : 0.0;
		frame = p_part.extra.y + p_part.position_age.w * max(params.p.flipbook.y + jitter, 0.0);
	} else {
		frame = p_part.extra.y + t * (max(end1 - params.p.flipbook_range.x, 1.0) - 1.0e-3);
	}
	if (frame >= end1) {
		if ((params.p.info.y & FX_STATIC_FLIPBOOK_HOLD) != 0u) {
			frame = end1 - 1.0e-3;
		} else {
			float loop_start = min(params.p.flipbook.w + p_part.extra.x, params.p.flipbook.z);
			frame = loop_start + mod(frame - end1, end1 - loop_start);
		}
	}
	float phase = frame / frames;
	instances.data[base + 16u] = rot;
	instances.data[base + 17u] = t;
	instances.data[base + 18u] = phase;
	instances.data[base + 19u] = p_part.extra.z;
}

void fx_emit_children(vec3 p_pos, vec3 p_vel, float p_generation, uint p_seed) {
	if (p_generation >= float(params.p.spawn_info.y)) {
		return;
	}
	uint seed = p_seed;
	if (params.p.spawn_rule.x < 1.0) {
		if (fx_rand(seed) >= params.p.spawn_rule.x) {
			return;
		}
	}
	uint lo = min(params.p.spawn_info.w & 0xffffu, FX_MAX_CHILDREN_PER_EVENT);
	uint hi = clamp(params.p.spawn_info.w >> 16u, lo, FX_MAX_CHILDREN_PER_EVENT);
	uint count = lo;
	if (hi > lo) {
		count += min(uint(fx_rand(seed) * float(hi - lo + 1u)), hi - lo);
	}
	if (count == 0u) {
		return;
	}
	uint slots = params.p.spawn_info.x;
	uint write = push.event_step % 3u;
	uint base = atomicAdd(events.header[write * 4u], count);
	for (uint j = 0u; j < count && base + j < slots; j++) {
		events.records[write * slots + base + j] = SpawnRecord(vec4(p_pos, p_generation + 1.0), vec4(p_vel, 0.0));
	}
}

void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= push.capacity) {
		return;
	}
	EmitterFrame frame = frames.data[push.frame_index];
	float dt = frame.velocity_dt.w;
	Particle part = particles.data[index];

	uint ring = push.ring;
	uint spawn_start = frame.spawn.x;
	uint spawn_count = frame.spawn.y;
	uint k = index < ring ? (index + ring - spawn_start) % ring : ring;
	bool spawned = index < ring && k < spawn_count;
	uint slots = params.p.spawn_info.x;
	uint read_slot = (push.event_step + 2u) % 3u;
	uint child_count = 0u;
	uint child_cursor = 0u;
	if (slots > 0u) {
		child_count = min(events.header[read_slot * 4u], slots);
		child_cursor = events.header[read_slot * 4u + 1u] % slots;
		if (index == 0u) {
			events.header[(push.event_step % 3u) * 4u + 1u] = (child_cursor + child_count) % slots;
			events.header[((push.event_step + 1u) % 3u) * 4u] = 0u;
		}
	}
	uint kc = index >= ring && slots > 0u ? (index - ring + slots - child_cursor) % slots : slots;
	bool child = kc < child_count;

	if (spawned || child) {
		uint seed;
		vec3 position;
		vec3 velocity;
		float life;
		float age;
		float generation = 0.0;
		bool absolute = (params.p.info.y & FX_STATIC_VARIATION_ABSOLUTE) != 0u;
		if (spawned) {
			seed = fx_hash(frame.spawn.w ^ fx_hash(frame.spawn.z + k));
			vec3 normal = vec3(0.0);
			vec3 local;
			if (params.p.info.x == FX_SHAPE_MESH) {
				local = fx_mesh_point(seed, normal);
			} else {
				local = fx_shape_point(seed);
			}
			vec3 axis = normalize(params.p.direction_spread.xyz);
			if (params.p.info.x == FX_SHAPE_MESH) {
				uint mesh_velocity = (params.p.info.w >> 8u) & 15u;
				if (mesh_velocity == FX_MESH_VELOCITY_NORMALS && dot(normal, normal) > 1.0e-12) {
					axis = normalize(normal);
				} else if (mesh_velocity == FX_MESH_VELOCITY_RANDOM) {
					float rz = fx_rand(seed) * 2.0 - 1.0;
					float ra = fx_rand(seed) * FX_TAU;
					float rs = sqrt(max(1.0 - rz * rz, 0.0));
					axis = vec3(rs * cos(ra), rz, rs * sin(ra));
				}
			}
			vec3 dir = (params.p.info.y & FX_STATIC_DIRECTION_ANGLES) != 0u ? fx_angles(axis, frame.birth_angles, seed) : fx_cone(axis, params.p.direction_spread.w, seed);
			float speed_r = fx_rand(seed) * 2.0 - 1.0;
			float speed = absolute ? frame.birth.x + speed_r * frame.birth.y : frame.birth.x * (1.0 + speed_r * frame.birth.y);
			velocity = normalize(fx_basis(frame, dir)) * speed;
			float life_r = fx_rand(seed);
			life = absolute ? frame.birth.z + (life_r * 2.0 - 1.0) * frame.birth.w : frame.birth.z * (1.0 - frame.birth.w * life_r);
			age = dt * (1.0 - (float(k) + 0.5) / float(max(spawn_count, 1u)));
			position = fx_xform(frame, local);
		} else {
			SpawnRecord rec = events.records[read_slot * slots + kc];
			seed = fx_hash(frame.spawn.w ^ fx_hash(0x632be5abu ^ (push.event_step * 0x9e3779b9u) ^ kc));
			position = rec.position_generation.xyz;
			generation = rec.position_generation.w;
			velocity = rec.velocity.xyz * params.p.spawn_extra.y;
			float speed = length(velocity);
			vec3 dir = speed > 1.0e-6 ? velocity / speed : vec3(0.0, 1.0, 0.0);
			if (params.p.spawn_rule.z < 1.0) {
				dir = fx_cone(dir, params.p.spawn_rule.z, seed);
			}
			if (params.p.spawn_rule.y > 0.0) {
				speed *= max(1.0 + (fx_rand(seed) * 2.0 - 1.0) * params.p.spawn_rule.y, 0.0);
			}
			velocity = dir * speed;
			if (params.p.spawn_rule.w > 0.0) {
				life = params.p.spawn_rule.w * max(1.0 + (fx_rand(seed) * 2.0 - 1.0) * params.p.spawn_extra.x, 0.0);
			} else {
				float life_r = fx_rand(seed);
				life = absolute ? frame.birth.z + (life_r * 2.0 - 1.0) * frame.birth.w : frame.birth.z * (1.0 - frame.birth.w * life_r);
			}
			age = 0.0;
		}
		part.spin.x = frame.birth_size.z + (fx_rand(seed) * 2.0 - 1.0) * frame.birth_size.w;
		part.spin.y = frame.field.x + (fx_rand(seed) * 2.0 - 1.0) * frame.field.y;
		float size_r = fx_rand(seed) * 2.0 - 1.0;
		part.spin.z = max(absolute ? frame.birth_size.x + size_r * frame.birth_size.y : frame.birth_size.x * (1.0 + size_r * frame.birth_size.y), 0.0);
		if (child) {
			part.spin.z *= params.p.spawn_extra.z;
		}
		part.spin.w = generation;
		part.extra.y = params.p.flipbook_range.x + ((params.p.info.y & FX_STATIC_FLIPBOOK_RANDOM) != 0u ? floor(fx_rand(seed) * params.p.flipbook_range.y) : 0.0);
		part.extra.z = fx_rand(seed);
		part.extra.x = params.p.flipbook_range.z > 0.0 ? floor(fx_rand(seed) * params.p.flipbook_range.z) : 0.0;
		part.extra.w = params.p.flipbook_range.w > 0.0 ? (fx_rand(seed) * 2.0 - 1.0) * params.p.flipbook_range.w : 0.0;
		if (spawned) {
			float inherit = params.p.speed.z;
			if (params.p.motion.x < 1.0) {
				if (fx_rand(seed) >= params.p.motion.x) {
					inherit = 0.0;
				}
			}
			if (params.p.motion.y > 0.0) {
				inherit *= 1.0 + (fx_rand(seed) * 2.0 - 1.0) * params.p.motion.y;
			}
			velocity += frame.velocity_dt.xyz * inherit;
			position += (velocity - frame.velocity_dt.xyz) * age;
		}
		if ((params.p.info.y & FX_STATIC_SPIN_RANDOM_SIGN) != 0u) {
			if (fx_rand(seed) < 0.5) {
				part.spin.y = -part.spin.y;
			}
		}
		part.position_age = vec4(position, age);
		part.velocity_life = vec4(velocity, max(life, 1.0e-3));
	} else if (part.velocity_life.w > 0.0 && dt > 0.0) {
		float age = part.position_age.w + dt;
		if (age >= part.velocity_life.w) {
			if ((params.p.spawn_info.z & FX_SPAWN_ON_DEATH) != 0u && slots > 0u) {
				fx_emit_children(part.position_age.xyz, part.velocity_life.xyz, part.spin.w, fx_hash((index * 0x9e3779b9u) ^ frame.spawn.w ^ fx_hash(push.event_step)));
			}
			part.velocity_life.w = 0.0;
		} else if (!fx_rest_step(frame, part, age, dt)) {
			vec3 pos = part.position_age.xyz;
			vec3 v = part.velocity_life.xyz;
			vec3 accel = (params.p.info.y & FX_STATIC_GRAVITY_WORLD) != 0u ? fx_world_dir(frame, frame.forces.xyz) : frame.forces.xyz;
			vec3 away = pos - vec3(frame.emitter_x.w, frame.emitter_y.w, frame.emitter_z.w);
			float away_len = length(away);
			if (frame.field.z != 0.0 && away_len > 1.0e-4) {
				accel += away * (frame.field.z / away_len);
			}
			if (frame.field.w != 0.0) {
				accel += fx_curl(pos * params.p.size.w + vec3(0.0, frame.time.x * 0.25, 0.0)) * frame.field.w;
			}
			uint force_count = min((params.p.info.w >> 12u) & 15u, FX_MAX_FORCES);
			for (uint i = 0u; i < force_count; i++) {
				float scale = frame.force_scale[i >> 2u][i & 3u];
				ForceParams force = params.p.forces[i];
				uint bits = floatBitsToUint(force.center_type.w);
				uint type = bits & 15u;
				if (scale == 0.0 || type == FX_FORCE_DRAG || type == FX_FORCE_AIR_VORTEX) {
					continue;
				}
				vec3 axis = fx_force_axis(frame, force);
				vec3 d = pos - fx_xform(frame, force.center_type.xyz);
				if (type == FX_FORCE_DIRECTIONAL) {
					accel += axis * (scale * fx_force_falloff(force, abs(dot(d, axis))));
				} else if (type == FX_FORCE_RADIAL) {
					uint symmetry = (bits >> 4u) & 15u;
					vec3 dir = symmetry == FX_SYMMETRY_PLANAR ? axis * dot(d, axis) : (symmetry == FX_SYMMETRY_CYLINDRICAL ? d - axis * dot(d, axis) : d);
					float dist = length(dir);
					if (dist > 1.0e-4) {
						accel += dir * (scale * fx_force_falloff(force, dist) / dist);
					}
				} else if (type == FX_FORCE_VORTEX) {
					vec3 radial = d - axis * dot(d, axis);
					float dist = length(radial);
					if (dist > 1.0e-4) {
						accel += cross(axis, radial) * (scale * fx_force_falloff(force, dist) / dist);
					}
				} else if (type == FX_FORCE_TURBULENCE) {
					accel += fx_curl(pos * force.shape.z + vec3(0.0, frame.time.x * force.shape.w, 0.0)) * (scale * fx_force_falloff(force, length(d)));
				}
			}
			vec3 air = fx_air(frame, pos);
			vec3 u = v - air;
			float plate = params.p.rotation_axis.w;
			if (plate > 0.0) {
				vec3 r0;
				vec3 r1;
				vec3 r2;
				fx_rotation(fx_spin_axis(part), fx_angle(part), r0, r1, r2);
				vec3 normal = vec3(r0.y, r1.y, r2.y);
				float un = dot(u, normal);
				float an = dot(accel, normal);
				u = fx_relax(u - normal * un, accel - normal * an, frame.forces.w / plate, dt) + normal * fx_relax(vec3(un), vec3(an), frame.forces.w, dt).x;
			} else {
				u = fx_relax(u, accel, frame.forces.w, dt);
			}
			v = air + u;
			for (uint i = 0u; i < force_count; i++) {
				float scale = frame.force_scale[i >> 2u][i & 3u];
				ForceParams force = params.p.forces[i];
				if (scale <= 0.0 || (floatBitsToUint(force.center_type.w) & 15u) != FX_FORCE_DRAG) {
					continue;
				}
				vec3 axis = fx_force_axis(frame, force);
				float keep = exp(-scale * fx_force_falloff(force, length(pos - fx_xform(frame, force.center_type.xyz))) * dt);
				v = dot(axis, axis) > 0.0 ? v - axis * (dot(v, axis) * (1.0 - keep)) : v * keep;
			}
			vec3 pos_old = pos;
			pos += v * dt;
			if ((params.p.info.y & FX_STATIC_COLLIDE) != 0u) {
				float dist = dot(frame.plane.xyz, pos) + frame.plane.w;
				if (dist < 0.0) {
					pos -= frame.plane.xyz * dist;
					float vn = dot(v, frame.plane.xyz);
					if (vn < 0.0) {
						vec3 tangent = v - frame.plane.xyz * vn;
						v = tangent * (1.0 - params.p.collision.y) - frame.plane.xyz * vn * params.p.collision.x;
					}
				}
			}
			uint collider_count = min((params.p.info.w >> 16u) & 7u, FX_MAX_COLLIDERS);
			vec3 seg = pos - pos_old;
			float hit_t = 2.0;
			uint hit_c = 0u;
			vec3 hit_normal = vec3(0.0);
			vec3 hit_pos = pos;
			for (uint c = 0u; c < collider_count; c++) {
				vec4 c0 = frame.colliders[c * 3u];
				vec4 c1 = frame.colliders[c * 3u + 1u];
				vec4 c2 = frame.colliders[c * 3u + 2u];
				if ((floatBitsToUint(params.p.colliders[c].z) & 15u) == FX_COLLIDER_SPHERE) {
					vec3 d0 = pos_old - c0.xyz;
					float a = dot(seg, seg);
					float b = dot(d0, seg);
					float q = dot(d0, d0) - c2.w * c2.w;
					float disc = b * b - a * q;
					if (c2.w > 0.0 && q >= 0.0 && b < 0.0 && a > 1.0e-12 && disc >= 0.0) {
						float t = (-b - sqrt(disc)) / a;
						if (t <= 1.0 && t < hit_t) {
							hit_t = t;
							hit_c = c;
							hit_normal = (pos_old + seg * t - c0.xyz) / c2.w;
							hit_pos = c0.xyz + hit_normal * (c2.w + FX_COLLIDER_SKIN);
						}
					}
				} else {
					float d1 = dot(c1.xyz, pos - c0.xyz);
					float d0 = dot(c1.xyz, pos_old - c0.xyz);
					if (d1 < 0.0 && d0 >= 0.0) {
						float t = d0 / max(d0 - d1, 1.0e-9);
						vec3 p = pos_old + seg * t;
						vec3 rel = p - c0.xyz;
						bool inside_x = c0.w <= 0.0 || abs(dot(rel, c2.xyz)) <= c0.w;
						bool inside_z = c1.w <= 0.0 || abs(dot(rel, cross(c2.xyz, c1.xyz))) <= c1.w;
						if (inside_x && inside_z && t < hit_t) {
							hit_t = t;
							hit_c = c;
							hit_normal = c1.xyz;
							hit_pos = p + c1.xyz * FX_COLLIDER_SKIN;
						}
					}
				}
			}
			if (hit_t <= 1.0) {
				vec4 response = params.p.colliders[hit_c];
				uint bits = floatBitsToUint(response.z);
				pos = hit_pos;
				float vn = dot(v, hit_normal);
				if (vn < 0.0) {
					v = (v - hit_normal * vn) * (1.0 - response.y) - hit_normal * (vn * response.x);
				}
				float settle = 2.0 * abs(dot(accel, hit_normal)) * dt + FX_COLLIDER_SPAWN_SPEED;
				if ((bits & FX_COLLIDER_SPAWN) != 0u && slots > 0u && -vn > settle) {
					fx_emit_children(pos, v, part.spin.w, fx_hash((index * 0x9e3779b9u) ^ frame.spawn.w ^ fx_hash(push.event_step + (hit_c + 1u) * 0x85ebca6bu)));
				}
				if ((bits & FX_COLLIDER_DIE) != 0u) {
					part.velocity_life.w = 0.0;
				} else if ((bits & FX_COLLIDER_REST) != 0u) {
					part.extra.w = -(1.0 + float(hit_c));
					v = vec3(0.0);
					pos = hit_pos + hit_normal * (params.p.shape_extents.w - FX_COLLIDER_SKIN);
				}
			}
			part.position_age = vec4(pos, age);
			part.velocity_life.xyz = v;
			if (frame.time.y != 0.0 && !fx_flutters(part)) {
				part.spin.x += part.spin.y * dt;
			}
		}
	}
	particles.data[index] = part;

	if ((push.flags & FX_DISPATCH_WRITE) != 0u) {
		vec4 rest = fx_rest_state(frame, part);
		fx_write(push.mm_current + index, part, rest, frame.time.z);
		if (spawned || child || (push.flags & FX_DISPATCH_WRITE_PREVIOUS) != 0u) {
			fx_write(push.mm_previous + index, part, rest, frame.time.z);
		}
	}
}

#endif
