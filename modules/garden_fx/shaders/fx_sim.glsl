#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#define FX_SHAPE_POINT 0u
#define FX_SHAPE_BOX 1u
#define FX_SHAPE_SPHERE 2u
#define FX_SHAPE_CYLINDER 3u

#define FX_STATIC_COLLIDE 1u
#define FX_STATIC_TURBULENCE 2u
#define FX_STATIC_FLIPBOOK_RANDOM 4u
#define FX_STATIC_MESH_ROTATION 8u
#define FX_STATIC_FLIPBOOK_FPS 16u
#define FX_STATIC_CONSERVE_MASS 32u
#define FX_STATIC_DIRECTION_ANGLES 64u
#define FX_STATIC_VARIATION_ABSOLUTE 128u
#define FX_SPLAT_MAX_AMOUNT 1048576.0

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

struct EmitterParams {
	vec4 shape_extents;
	vec4 direction_spread;
	vec4 speed;
	vec4 gravity_drag;
	vec4 rotation;
	vec4 size;
	vec4 flipbook;
	vec4 color;
	vec4 collision;
	vec4 angles;
	uvec4 info;
	float size_curve[FX_CURVE_SAMPLES];
	vec4 color_curve[FX_CURVE_SAMPLES];
};

struct EmitterFrame {
	vec4 emitter_x;
	vec4 emitter_y;
	vec4 emitter_z;
	vec4 velocity_dt;
	vec4 plane;
	uvec4 spawn;
	vec4 time;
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

layout(push_constant, std430) uniform SimPush {
	uint frame_index;
	uint capacity;
	uint mm_current;
	uint mm_previous;
	uint mm_stride;
	uint flags;
	uint pad0;
	uint pad1;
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
	ivec3 dims = ivec3(push.target.yzw);
	ivec3 lo = max(ivec3(ceil(l - vec3(radius))), ivec3(0));
	ivec3 hi = min(ivec3(floor(l + vec3(radius))), dims - 1);
	float inv_r2 = 1.0 / (radius * radius);
	float scale = push.splat.x * density;
	uint dither = fx_hash(index ^ floatBitsToUint(part.position_age.w));
	for (int z = lo.z; z <= hi.z; z++) {
		for (int y = lo.y; y <= hi.y; y++) {
			for (int x = lo.x; x <= hi.x; x++) {
				vec3 d = vec3(x, y, z) - l;
				float d2 = dot(d, d) * inv_r2;
				if (d2 < 1.0) {
					float w = (1.0 - d2) * (1.0 - d2);
					float jitter = float(fx_hash(dither + uint(x) + 1973u * uint(y) + 9277u * uint(z)) >> 8u) * (1.0 / 16777216.0);
					uint amount = uint(min(w * scale, FX_SPLAT_MAX_AMOUNT) + jitter);
					if (amount > 0u) {
						atomicAdd(accum.data[push.target.x + uint(x) + uint(dims.x) * (uint(y) + uint(dims.y) * uint(z))], amount);
					}
				}
			}
		}
	}
}

#else

float fx_cell_hash(vec3 p_cell) {
	uvec3 q = uvec3(ivec3(p_cell) + ivec3(32768));
	return float(fx_hash(q.x ^ fx_hash(q.y ^ fx_hash(q.z)))) * (1.0 / 4294967295.0);
}

float fx_noise(vec3 p_pos) {
	vec3 i = floor(p_pos);
	vec3 f = p_pos - i;
	vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	float a = mix(fx_cell_hash(i), fx_cell_hash(i + vec3(1, 0, 0)), u.x);
	float b = mix(fx_cell_hash(i + vec3(0, 1, 0)), fx_cell_hash(i + vec3(1, 1, 0)), u.x);
	float c = mix(fx_cell_hash(i + vec3(0, 0, 1)), fx_cell_hash(i + vec3(1, 0, 1)), u.x);
	float d = mix(fx_cell_hash(i + vec3(0, 1, 1)), fx_cell_hash(i + vec3(1, 1, 1)), u.x);
	return mix(mix(a, b, u.y), mix(c, d, u.y), u.z) * 2.0 - 1.0;
}

vec3 fx_potential(vec3 p_pos) {
	return vec3(fx_noise(p_pos), fx_noise(p_pos + vec3(31.416, 17.723, 5.309)), fx_noise(p_pos + vec3(-11.113, 47.207, 23.905)));
}

vec3 fx_curl(vec3 p_pos) {
	const float e = 0.1;
	vec3 x0 = fx_potential(p_pos - vec3(e, 0.0, 0.0));
	vec3 x1 = fx_potential(p_pos + vec3(e, 0.0, 0.0));
	vec3 y0 = fx_potential(p_pos - vec3(0.0, e, 0.0));
	vec3 y1 = fx_potential(p_pos + vec3(0.0, e, 0.0));
	vec3 z0 = fx_potential(p_pos - vec3(0.0, 0.0, e));
	vec3 z1 = fx_potential(p_pos + vec3(0.0, 0.0, e));
	return vec3((y1.z - y0.z) - (z1.y - z0.y), (z1.x - z0.x) - (x1.z - x0.z), (x1.y - x0.y) - (y1.x - y0.x)) * (0.5 / e);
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

void fx_write(uint p_instance, Particle p_part) {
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
	float s = max(p_part.spin.z * fx_curve_size(t), 0.0);
	vec3 pos = p_part.position_age.xyz;
	float rot = p_part.spin.x;
	vec3 r0 = vec3(s, 0.0, 0.0);
	vec3 r1 = vec3(0.0, s, 0.0);
	vec3 r2 = vec3(0.0, 0.0, s);
	if ((params.p.info.y & FX_STATIC_MESH_ROTATION) != 0u) {
		float c = cos(rot);
		float n = sin(rot);
		r0 = vec3(c * s, 0.0, n * s);
		r2 = vec3(-n * s, 0.0, c * s);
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
	float phase;
	if ((params.p.info.y & FX_STATIC_FLIPBOOK_FPS) != 0u) {
		phase = fract((p_part.position_age.w * params.p.flipbook.y + p_part.extra.y) / frames);
	} else {
		phase = fract((p_part.extra.y + t * (frames - 1.0e-3)) / frames);
	}
	instances.data[base + 16u] = rot;
	instances.data[base + 17u] = t;
	instances.data[base + 18u] = phase;
	instances.data[base + 19u] = p_part.extra.z;
}

void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= push.capacity) {
		return;
	}
	EmitterFrame frame = frames.data[push.frame_index];
	float dt = frame.velocity_dt.w;
	Particle part = particles.data[index];

	uint spawn_start = frame.spawn.x;
	uint spawn_count = frame.spawn.y;
	uint k = (index + push.capacity - spawn_start) % push.capacity;
	bool spawned = k < spawn_count;

	if (spawned) {
		uint seed = fx_hash(frame.spawn.w ^ fx_hash(frame.spawn.z + k));
		vec3 local = fx_shape_point(seed);
		bool absolute = (params.p.info.y & FX_STATIC_VARIATION_ABSOLUTE) != 0u;
		vec3 axis = normalize(params.p.direction_spread.xyz);
		vec3 dir = (params.p.info.y & FX_STATIC_DIRECTION_ANGLES) != 0u ? fx_angles(axis, params.p.angles, seed) : fx_cone(axis, params.p.direction_spread.w, seed);
		float speed_r = fx_rand(seed) * 2.0 - 1.0;
		float speed = absolute ? params.p.speed.x + speed_r * params.p.speed.y : params.p.speed.x * (1.0 + speed_r * params.p.speed.y);
		vec3 velocity = normalize(fx_basis(frame, dir)) * speed + frame.velocity_dt.xyz * params.p.speed.z;
		float life_r = fx_rand(seed);
		float life = absolute ? params.p.flipbook.w + (life_r * 2.0 - 1.0) * params.p.speed.w : params.p.flipbook.w * (1.0 - params.p.speed.w * life_r);
		float age = dt * (1.0 - (float(k) + 0.5) / float(max(spawn_count, 1u)));
		part.position_age = vec4(fx_xform(frame, local) + (velocity - frame.velocity_dt.xyz) * age, age);
		part.velocity_life = vec4(velocity, max(life, 1.0e-3));
		part.spin.x = params.p.rotation.x + (fx_rand(seed) * 2.0 - 1.0) * params.p.rotation.y;
		part.spin.y = params.p.rotation.z + (fx_rand(seed) * 2.0 - 1.0) * params.p.rotation.w;
		float size_r = fx_rand(seed) * 2.0 - 1.0;
		part.spin.z = max(absolute ? params.p.size.x + size_r * params.p.size.y : params.p.size.x * (1.0 + size_r * params.p.size.y), 0.0);
		part.spin.w = 0.0;
		part.extra.x = 0.0;
		part.extra.y = (params.p.info.y & FX_STATIC_FLIPBOOK_RANDOM) != 0u ? floor(fx_rand(seed) * max(params.p.flipbook.x, 1.0)) : 0.0;
		part.extra.z = fx_rand(seed);
		part.extra.w = 0.0;
	} else if (part.velocity_life.w > 0.0 && dt > 0.0) {
		float age = part.position_age.w + dt;
		if (age >= part.velocity_life.w) {
			part.velocity_life.w = 0.0;
		} else {
			vec3 pos = part.position_age.xyz;
			vec3 v = part.velocity_life.xyz;
			vec3 accel = params.p.gravity_drag.xyz;
			vec3 away = pos - vec3(frame.emitter_x.w, frame.emitter_y.w, frame.emitter_z.w);
			float away_len = length(away);
			if (params.p.flipbook.z != 0.0 && away_len > 1.0e-4) {
				accel += away * (params.p.flipbook.z / away_len);
			}
			if ((params.p.info.y & FX_STATIC_TURBULENCE) != 0u) {
				accel += fx_curl(pos * params.p.size.w + vec3(0.0, frame.time.x * 0.25, 0.0)) * params.p.size.z;
			}
			v += accel * dt;
			v *= exp(-params.p.gravity_drag.w * dt);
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
			part.position_age = vec4(pos, age);
			part.velocity_life.xyz = v;
			part.spin.x += part.spin.y * dt;
		}
	}
	particles.data[index] = part;

	if ((push.flags & FX_DISPATCH_WRITE) != 0u) {
		fx_write(push.mm_current + index, part);
		if (spawned || (push.flags & FX_DISPATCH_WRITE_PREVIOUS) != 0u) {
			fx_write(push.mm_previous + index, part);
		}
	}
}

#endif
