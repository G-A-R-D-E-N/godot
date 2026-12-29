/**************************************************************************/
/*  renderer_scene_cull_shadows.h                                         */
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

#include "core/math/basis.h"
#include "core/math/math_funcs.h"
#include "core/math/vector3.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"

namespace DirectionalShadowGrid {

struct Pivot {
	Basis basis;
	Vector3 origin;

	Vector3 follow(const Basis &p_basis, const Vector3 &p_camera_position) {
		if (basis != p_basis) {
			origin = p_camera_position + p_basis.xform(basis.xform_inv(origin - p_camera_position));
			basis = p_basis;
		}
		return origin;
	}
};

_FORCE_INLINE_ real_t snap(real_t p_value, real_t p_anchor, real_t p_unit) {
	return p_anchor + Math::snapped(p_value - p_anchor, p_unit);
}

} // namespace DirectionalShadowGrid

struct PositionalShadowQueue {
	LocalVector<RID> waiting;
	LocalVector<RID> deferred;
	LocalVector<uint32_t> order;
	LocalVector<bool> placed;

	template <typename KeyOf>
	const LocalVector<uint32_t> &start(uint32_t p_count, const KeyOf &p_key_of) {
		order.clear();
		deferred.clear();
		placed.clear();
		placed.resize_initialized(p_count);
		for (const RID &key : waiting) {
			for (uint32_t i = 0; i < p_count; i++) {
				if (!placed[i] && p_key_of(i) == key) {
					placed[i] = true;
					order.push_back(i);
					break;
				}
			}
		}
		for (uint32_t i = 0; i < p_count; i++) {
			if (!placed[i]) {
				order.push_back(i);
			}
		}
		return order;
	}

	void defer(RID p_key) { deferred.push_back(p_key); }

	void finish() { SWAP(waiting, deferred); }
};
