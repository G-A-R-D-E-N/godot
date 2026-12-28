/**************************************************************************/
/*  ray_scene_pt_direct.cpp                                               */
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

#include "ray_scene.h"

#include "core/templates/hashfuncs.h"
#include "servers/rendering/rendering_device.h"

#include <cstring>

namespace RendererRD {

void RayScene::_update_pt_direct_buffers(bool p_proxy_traced) {
	const RID prev_energy_buf = direct_light_energy_buffer;
	_ensure_buffer(direct_light_energy_buffer, direct_light_energy_capacity, max_lights, sizeof(float) * 4, "Ray Scene Direct Energies");
	if (direct_light_energy_buffer != prev_energy_buf) {
		direct_light_energy_uploaded.clear();
	}
	LocalVector<uint32_t> &dex = direct_light_exclude_scratch;
	dex.clear();
	if (lights.size()) {
		LocalVector<float> &de = direct_light_energy_scratch;
		de.resize(lights.size() * 4);
		for (uint32_t i = 0; i < lights.size(); i++) {
			const DirectLightInfo *f = direct_energy_by_pad.getptr(lights[i].pad);
			uint32_t flags = 1u;
			if (f) {
				de[i * 4 + 0] = f->direct_e;
				de[i * 4 + 1] = f->clearance;
				de[i * 4 + 2] = f->radius;
				uint32_t first = dex.size() / 2;
				uint32_t cnt = 0;
				for (uint32_t s = 0; s < f->shell_count; s++) {
					uint32_t off = 0;
					uint32_t mc = 0;
					if (shell_material_range(f->shell_instance[s], off, mc) && mc > 0) {
						if (f->shell_surface[s] < 0) {
							dex.push_back(off);
							dex.push_back(mc);
							cnt++;
						} else if (uint32_t(f->shell_surface[s]) < mc) {
							dex.push_back(off + uint32_t(f->shell_surface[s]));
							dex.push_back(1u);
							cnt++;
						}
					}
				}
				flags = (f->casts_shadow ? 1u : 0u) | (((first << 3u) | MIN(cnt, 7u)) << 1u);
			} else {
				de[i * 4 + 0] = lights[i].energy;
				de[i * 4 + 1] = 0.0f;
				de[i * 4 + 2] = 0.0f;
			}
			memcpy(&de[i * 4 + 3], &flags, sizeof(float));
		}
		_upload_buffer_if_changed(direct_light_energy_buffer, de, direct_light_energy_hash, direct_light_energy_uploaded);
	}
	if (dex.is_empty()) {
		dex.push_back(0u);
		dex.push_back(0u);
	}
	const RID prev_exclude_buf = direct_light_exclude_buffer;
	_ensure_buffer(direct_light_exclude_buffer, direct_light_exclude_capacity, MAX(dex.size() / 2, uint32_t(4)), sizeof(uint32_t) * 2, "Ray Scene Direct Excludes");
	if (direct_light_exclude_buffer != prev_exclude_buf) {
		direct_light_exclude_uploaded.clear();
	}
	_upload_buffer_if_changed(direct_light_exclude_buffer, dex, direct_light_exclude_hash, direct_light_exclude_uploaded);

	if (emitter_cdf_buffer.is_null() || emitter_cdf_generation != triangle_emitter_generation || emitter_cdf_proxy_traced != p_proxy_traced || emitter_cdf_count != triangle_emitter_count) {
		emitter_cdf_generation = triangle_emitter_generation;
		emitter_cdf_proxy_traced = p_proxy_traced;
		emitter_cdf_count = triangle_emitter_count;
		const uint32_t n = triangle_emitter_count;
		LocalVector<float> cdf;
		cdf.resize(n + 1);
		double acc = 0.0;
		cdf[0] = 0.0f;
		const uint32_t mat_count = materials.size();
		for (uint32_t i = 0; i < n; i++) {
			const TriangleEmitter &tri = triangle_emitters[i];
			double power = 0.0;
			if (((tri.flags & TRIANGLE_EMITTER_PROXIED) == 0u || p_proxy_traced) && tri.material < mat_count) {
				const Vector3 e1(tri.v1[0] - tri.v0[0], tri.v1[1] - tri.v0[1], tri.v1[2] - tri.v0[2]);
				const Vector3 e2(tri.v2[0] - tri.v0[0], tri.v2[1] - tri.v0[1], tri.v2[2] - tri.v0[2]);
				const double area = 0.5 * e1.cross(e2).length();
				const Material &mat = materials[tri.material];
				const double flat_lum = 0.2126 * double(mat.emission[0]) + 0.7152 * double(mat.emission[1]) + 0.0722 * double(mat.emission[2]);
				double lum = MAX(double(mat.emission_mean_luminance), flat_lum);
				if (lum <= 1e-6 && mat.emission_texture > 0u) {
					lum = 1e-4;
				}
				if (area > 1e-7 && lum > 1e-6 && Math::is_finite(area * lum)) {
					power = area * lum;
				}
			}
			acc += power;
			cdf[i + 1] = float(acc);
		}
		_ensure_buffer(emitter_cdf_buffer, emitter_cdf_capacity, MAX(n + 1, uint32_t(2)), sizeof(float), "Ray Scene Emitter CDF");
		RD::get_singleton()->buffer_update(emitter_cdf_buffer, 0, cdf.size() * sizeof(float), cdf.ptr());
	}
}

}
