/**************************************************************************/
/*  fx_instance_3d.h                                                      */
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
