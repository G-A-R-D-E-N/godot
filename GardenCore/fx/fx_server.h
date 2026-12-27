/**************************************************************************/
/*  fx_server.h                                                           */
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

#include "fx_assets.h"

#include "core/math/vector4.h"
#include "core/object/object.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid_owner.h"
#include "core/templates/safe_refcount.h"
#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"

#include "GardenCore/fx/shaders/fx_sim.glsl.gen.h"

class FxServer : public Object {
	GDCLASS(FxServer, Object);

	static inline FxServer *singleton = nullptr;

public:
	static constexpr uint32_t PARTICLE_BYTES = 64;
	static constexpr uint32_t EVENT_HEADER_BYTES = 48;
	static constexpr uint32_t GROUP_SIZE = 64;
	static constexpr uint32_t SPLAT_MOST_GROUPS = 16384;
	static constexpr uint32_t SPLAT_MOST_ROWS = 6;
	static constexpr uint32_t DISPATCH_WRITE = 1;
	static constexpr uint32_t DISPATCH_WRITE_PREVIOUS = 2;
	static constexpr double MAX_INHERIT_SPEED = 100.0;

	struct SimPushGPU {
		uint32_t frame_index;
		uint32_t capacity;
		uint32_t mm_current;
		uint32_t mm_previous;
		uint32_t mm_stride;
		uint32_t flags;
		uint32_t ring;
		uint32_t event_step;
	};
	static_assert(sizeof(SimPushGPU) == 32, "SimPushGPU must match SimPush in fx_sim.glsl");

	struct SplatPushGPU {
		float lattice_rows[12];
		uint32_t target[4];
		float splat[4];
		uint32_t info[4];
		float heat[4];
	};
	static_assert(sizeof(SplatPushGPU) == 112, "SplatPushGPU must match SplatPush in fx_sim.glsl");

	enum SimVariant {
		SIM_VARIANT_SIM,
		SIM_VARIANT_SPLAT,
		SIM_VARIANT_MAX,
	};

private:
	struct LightBatch {
		double born = 0.0;
		float life = 1.0f;
		float spread = 0.0f;
		bool absolute = false;
		uint32_t count = 0;
	};

	struct EmitterState {
		uint64_t id = 0;
		uint32_t index = 0;
		Ref<FxEmitter> emitter;
		uint64_t revision = 0;
		uint32_t capacity = 0;
		FxEmitter::RenderMode render_mode = FxEmitter::RENDER_SPRITE;
		FxEmitter::Alignment alignment = FxEmitter::ALIGN_CAMERA;
		Ref<Mesh> mesh;
		Ref<Material> material;
		bool cast_shadows = false;
		bool local_space = false;
		AABB aabb;
		RID multimesh;
		RID instance;
		double spawn_accum = 0.0;
		double light_accum = 0.0;
		uint32_t cursor = 0;
		uint32_t serial = 0;
		double time = 0.0;
		bool burst_done = false;
		bool reset = true;
		bool has_previous = false;
		Vector3 previous_origin;
		Vector4 fade;
		double since_spawn = 1.0e9;
		double longest_life = 0.0;
		uint32_t ring = 0;
		uint32_t child_capacity = 0;
		uint32_t event_step = 0;
		LocalVector<LightBatch> light_batches;
		float light_flux = 0.0f;
		double held_dt = 0.0;
		double held_raw_dt = 0.0;
		bool held_emitting = false;
	};

	struct Instance {
		Ref<FxSystem> system;
		Transform3D transform;
		Vector3 anchor;
		bool anchored = false;
		RID scenario;
		RID medium_target;
		uint32_t seed = 0;
		float speed_scale = 1.0f;
		bool emitting = true;
		bool visible = true;
		bool paused = false;
		bool preprocess_pending = true;
		bool dirty = true;
		float light_flux = 0.0f;
		LocalVector<EmitterState> emitters;
	};

	struct PacketEmitter {
		uint64_t id = 0;
		uint32_t capacity = 0;
		bool reset = false;
		RID multimesh;
		int32_t params_index = -1;
		bool emission_update = false;
		Vector<float> emission;
		uint32_t frame_first = 0;
		uint32_t frame_count = 0;
		RID medium_target;
		Transform3D sim_to_world;
		float medium_density = 1.0f;
		float medium_max_radius = 3.0f;
		float medium_temperature[2] = { 0.0f, 0.0f };
		uint32_t ring = 0;
		uint32_t child_capacity = 0;
		uint32_t event_step = 0;
	};

	struct Packet {
		LocalVector<PacketEmitter> emitters;
		LocalVector<GardenFx::EmitterParamsGPU> params;
		LocalVector<GardenFx::EmitterFrameGPU> frames;
		LocalVector<uint64_t> freed;
	};

	struct RenderEmitter {
		RID particles;
		RID params;
		RID emission;
		RID events;
		uint32_t capacity = 0;
		uint32_t emission_bytes = 0;
		uint32_t event_bytes = 0;
	};

	RID_Owner<Instance> instance_owner;
	LocalVector<RID> instances;
	LocalVector<uint64_t> freed_ids;
	uint64_t next_emitter_id = 1;
	bool frame_connected = false;
	SafeFlag fx_active;
	uint64_t medium_updated_usec = 0;
	Vector3 wind;
	Ref<Mesh> default_quad;
	Ref<Material> default_material;
	Ref<Material> default_velocity_material;

	Mutex queue_mutex;
	LocalVector<Packet> queue;

	HashMap<uint64_t, RenderEmitter> render_emitters;
	bool device_tried = false;
	bool device_ok = false;
	FxSimShaderRD *sim_shader = nullptr;
	RID sim_version;
	PipelineDeferredRD pipelines[SIM_VARIANT_MAX];
	RID frame_buffer;
	uint32_t frame_capacity = 0;
	RID dummy_buffer;

	Ref<Mesh> _get_default_quad();
	Ref<Material> _get_default_material();
	Ref<Material> _get_default_velocity_material();
	Transform3D _sim_to_world(const Instance *p_instance, const EmitterState &p_state) const;
	Transform3D _sim_emitter(const Instance *p_instance, const EmitterState &p_state) const;
	void _free_emitters(Instance *p_instance);
	void _build_emitters(Instance *p_instance);
	void _update_rs(Instance *p_instance);
	bool _needs_rebuild(const Instance *p_instance) const;
	static float _light_flux(EmitterState &r_state);
	void _frame_pre_draw();
	void _frame_post_draw();
	void _render_frame();
	bool _ensure_device();
	void _free_render_emitter(RenderEmitter &r_emitter);

protected:
	static void _bind_methods();

public:
	static FxServer *get_singleton() { return singleton; }

	RID instance_create();
	void instance_free(RID p_instance);
	void instance_set_system(RID p_instance, const Ref<FxSystem> &p_system);
	void instance_set_transform(RID p_instance, const Transform3D &p_transform);
	void instance_set_scenario(RID p_instance, RID p_scenario);
	void instance_set_emitting(RID p_instance, bool p_emitting);
	void instance_set_visible(RID p_instance, bool p_visible);
	void instance_set_paused(RID p_instance, bool p_paused);
	void instance_set_seed(RID p_instance, uint32_t p_seed);
	void instance_set_speed_scale(RID p_instance, float p_scale);
	void instance_set_medium_target(RID p_instance, RID p_medium);
	void instance_restart(RID p_instance);
	float instance_get_light_flux(RID p_instance);
	int get_instance_count() const;
	void set_wind(const Vector3 &p_wind);
	Vector3 get_wind() const { return wind; }

	void connect_frame();
	void shutdown();
	void free_device_resources();

	FxServer();
	~FxServer();
};
