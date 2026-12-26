/**************************************************************************/
/*  ray_scene_pbr.h                                                       */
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

#include "core/templates/rid.h"

namespace RendererRD {

class RayScenePbr {
public:
	static constexpr uint32_t PBR_EXT_COAT_WEIGHT_SHIFT = 1u;
	static constexpr uint32_t PBR_EXT_COAT_WEIGHT_MASK = 0x7Fu;
	static constexpr uint32_t PBR_EXT_COAT_ROUGH_SHIFT = 8u;
	static constexpr uint32_t PBR_EXT_COAT_ROUGH_MASK = 0x7Fu;
	static constexpr uint32_t PBR_EXT_TRANSMISSION_SHIFT = 15u;
	static constexpr uint32_t PBR_EXT_TRANSMISSION_MASK = 0xFFu;
	static constexpr uint32_t PBR_EXT_IOR_SHIFT = 23u;
	static constexpr uint32_t PBR_EXT_IOR_MASK = 0xFFu;
	static constexpr uint32_t PBR_EXT_VALID_BIT = 1u << 31u;

	static constexpr float PBR_IOR_MIN = 1.0f;
	static constexpr float PBR_IOR_MAX = 2.5f;
	static constexpr float PBR_IOR_DEFAULT = 1.5f;

	struct DecodedMaterial {
		float roughness = 0.7f;
		float metallic = 0.0f;
		float f0 = 0.04f;
		float clearcoat_weight = 0.0f;
		float clearcoat_roughness = 0.05f;
		float specular_ior = PBR_IOR_DEFAULT;
		float transmission_weight = 0.0f;
	};

	static uint32_t pack_material_pbr_ext(float p_coat_weight, float p_coat_roughness, float p_transmission_weight, float p_specular_ior);
	static uint32_t pack_declared_material_pbr_ext(RID p_material);
	static DecodedMaterial unpack_material_pbr(uint32_t p_pbr_packed, uint32_t p_emission_flags);
};

} // namespace RendererRD
