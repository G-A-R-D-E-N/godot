#pragma once

#include "fx_assets.h"

#include "scene/3d/node_3d.h"

class FxInstance3D : public Node3D {
	GDCLASS(FxInstance3D, Node3D);

	RID instance;
	RID pushed_medium;
	Ref<FxSystem> system;
	bool emitting = true;
	int seed = 0;
	float speed_scale = 1.0f;
	NodePath medium_target;

	uint32_t _resolve_seed() const;
	RID _resolve_medium() const;
	void _update_medium();
	void _system_changed();
	void _push_all();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void set_system(const Ref<FxSystem> &p_system);
	Ref<FxSystem> get_system() const { return system; }
	void set_emitting(bool p_emitting);
	bool is_emitting() const { return emitting; }
	void set_seed(int p_seed);
	int get_seed() const { return seed; }
	void set_speed_scale(float p_scale);
	float get_speed_scale() const { return speed_scale; }
	void set_medium_target(const NodePath &p_path);
	NodePath get_medium_target() const { return medium_target; }

	void restart();
	RID get_instance() const { return instance; }
	float get_light_flux() const;

	FxInstance3D();
	~FxInstance3D();
};
