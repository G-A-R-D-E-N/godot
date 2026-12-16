/**************************************************************************/
/*  baker_proxy_surface.h                                                 */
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

#include "baker_proxy_bvh.h"
#include "baker_proxy_texture.h"

namespace GardenScenery {

// Invariant: per-triangle arrays hold 9 positions, 6 uvs, 9 normals, 12 tangents, 12 colours and 1 material index.
struct ProxySource {
	const double *triangles{ nullptr };
	const float *uvs{ nullptr };
	const float *normals{ nullptr };
	const float *tangents{ nullptr };
	const float *colours{ nullptr };
	const int32_t *materials{ nullptr };
	const ProxyMaterial *material_table{ nullptr };
	const float *srgb_to_linear{ nullptr };
	Bvh surface;
	Bvh occluders;
	const uint8_t *occluder_alpha{ nullptr };
	int32_t triangle_count{ 0 };
	int32_t material_count{ 0 };
};

struct Shade {
	Vec albedo, normal;
	double smoothness, specular;
	Vec emission;
};

struct Layers {
	Vec over{ 0, 0, 0 };
	double through{ 1 };
};

class Surface {
public:
	explicit Surface(const ProxySource &source);

	int64_t decal_hits() const { return decal_hit_count; }
	Vec point(int tri, double u, double v) const;
	Vec geometric_normal(int tri) const;
	bool front(Vec o, Vec d, double span, Hit &hit) const;
	Hit shaded(Vec o, Vec d, const Hit &hit);
	void layers(Vec o, Vec d, double to, Layers &out) const;
	Shade shade(const Hit &hit, Vec ray_direction) const;

private:
	enum class Pick {
		SOLID,
		LAYERS,
		DECAL,
	};

	const ProxyMaterial &material(int tri) const { return s.material_table[s.materials[tri]]; }
	void uv(int tri, double u, double v, double &tu, double &tv) const;
	double colour(int tri, double u, double v, int c) const;
	Vec attribute(const float *base, int stride, int tri, double u, double v) const;
	bool accepts(int tri, Vec o, Vec d, Pick pick) const;
	bool passes(int tri, double u, double v) const;
	void overlay(const Hit &hit, Vec &out_colour, double &out_alpha) const;
	Vec albedo_at(int tri, double u, double v) const;
	Vec bent_normal(const Hit &hit, Vec ray_direction) const;
	void gloss(const Hit &hit, double &smooth, double &spec) const;
	Vec emission(const ProxyMaterial &m, double u, double v) const;

	const ProxySource &s;
	bool has_decals{ false };
	bool has_decal_layers{ false };
	int64_t decal_hit_count{ 0 };
};

} // namespace GardenScenery
