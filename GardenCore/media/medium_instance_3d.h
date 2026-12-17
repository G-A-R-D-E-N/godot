/**************************************************************************/
/*  medium_instance_3d.h                                                  */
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

#include "media_server.h"

#include "scene/3d/node_3d.h"

class MediumInstance3D : public Node3D {
	GDCLASS(MediumInstance3D, Node3D);

public:
	enum Shape {
		SHAPE_BOX = GardenMediaServer::SOURCE_BOX,
		SHAPE_ELLIPSOID = GardenMediaServer::SOURCE_ELLIPSOID,
		SHAPE_PARTICLES = GardenMediaServer::SOURCE_SPLAT,
	};

private:
	RID instance;
	Ref<MediumMaterial> material;
	Shape shape = SHAPE_ELLIPSOID;
	Vector3 size = Vector3(2, 2, 2);
	float voxel_size = 0.05f;
	float density = 1.0f;
	float edge_softness = 0.3f;
	float noise_frequency = 1.5f;
	float noise_amount = 0.6f;
	float noise_contrast = 1.0f;
	float noise_stretch = 1.0f;
	float detail_amount = 0.0f;
	float detail_frequency = 14.0f;
	float detail_contrast = 4.0f;
	float detail_stretch = 2.0f;
	float detail_core = 4.0f;
	Vector3 detail_scroll;
	Vector3 noise_scroll = Vector3(0, 0.3, 0);
	Vector3 noise_offset;
	float temperature = 0.0f;

	void _update_bounds();
	void _update_shape();
	void _update_visibility();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void set_material(const Ref<MediumMaterial> &p_material);
	Ref<MediumMaterial> get_material() const { return material; }
	void set_shape(Shape p_shape);
	Shape get_shape() const { return shape; }
	void set_size(const Vector3 &p_size);
	Vector3 get_size() const { return size; }
	void set_voxel_size(float p_size);
	float get_voxel_size() const { return voxel_size; }
	void set_density(float p_density);
	float get_density() const { return density; }
	void set_edge_softness(float p_softness);
	float get_edge_softness() const { return edge_softness; }
	void set_noise_frequency(float p_frequency);
	float get_noise_frequency() const { return noise_frequency; }
	void set_noise_amount(float p_amount);
	float get_noise_amount() const { return noise_amount; }
	void set_noise_contrast(float p_contrast);
	float get_noise_contrast() const { return noise_contrast; }
	void set_noise_stretch(float p_stretch);
	float get_noise_stretch() const { return noise_stretch; }
	void set_detail_amount(float p_amount);
	float get_detail_amount() const { return detail_amount; }
	void set_detail_frequency(float p_frequency);
	float get_detail_frequency() const { return detail_frequency; }
	void set_detail_contrast(float p_contrast);
	float get_detail_contrast() const { return detail_contrast; }
	void set_detail_stretch(float p_stretch);
	float get_detail_stretch() const { return detail_stretch; }
	void set_detail_core(float p_core);
	float get_detail_core() const { return detail_core; }
	void set_detail_scroll(const Vector3 &p_scroll);
	Vector3 get_detail_scroll() const { return detail_scroll; }
	void set_noise_scroll(const Vector3 &p_scroll);
	Vector3 get_noise_scroll() const { return noise_scroll; }
	void set_noise_offset(const Vector3 &p_offset);
	Vector3 get_noise_offset() const { return noise_offset; }
	void set_temperature(float p_kelvin);
	float get_temperature() const { return temperature; }

	RID get_instance() const { return instance; }

	MediumInstance3D();
	~MediumInstance3D();
};

VARIANT_ENUM_CAST(MediumInstance3D::Shape);
