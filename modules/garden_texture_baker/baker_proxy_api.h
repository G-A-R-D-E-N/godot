/**************************************************************************/
/*  baker_proxy_api.h                                                     */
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

#include "baker_proxy_bake.h"

#include "core/object/class_db.h"
#include "core/object/ref_counted.h"
#include "core/variant/dictionary.h"

class GardenSceneryBaker : public RefCounted {
	GDCLASS(GardenSceneryBaker, RefCounted);

protected:
	static void _bind_methods();

public:
	enum MaterialFlag {
		MATERIAL_ALPHA_TEST = GardenScenery::MATERIAL_ALPHA_TEST_BIT,
		MATERIAL_DECAL = GardenScenery::MATERIAL_DECAL_BIT,
		MATERIAL_SMOOTHNESS_IN_G = GardenScenery::MATERIAL_SMOOTHNESS_IN_G_BIT,
		MATERIAL_PACKED_SMOOTH_SPEC = GardenScenery::MATERIAL_PACKED_SMOOTH_SPEC_BIT,
		MATERIAL_OVERLAY = GardenScenery::MATERIAL_OVERLAY_BIT,
		MATERIAL_CULL_BACK = GardenScenery::MATERIAL_CULL_BACK_BIT,
		MATERIAL_EMISSION_SCALED = GardenScenery::MATERIAL_EMISSION_SCALED_BIT,
		MATERIAL_SPECULAR_FROM_DIFFUSE = GardenScenery::MATERIAL_SPECULAR_FROM_DIFFUSE_BIT,
		MATERIAL_SPECULAR_COLOR_FROM_WEIGHT = GardenScenery::MATERIAL_SPECULAR_COLOR_FROM_WEIGHT_BIT,
	};

	enum BakeFlag {
		BAKE_FROM_OUTSIDE = GardenScenery::BAKE_FROM_OUTSIDE_BIT,
		BAKE_COVERAGE = GardenScenery::BAKE_COVERAGE_BIT,
		BAKE_FAR_VIEW = GardenScenery::BAKE_FAR_VIEW_BIT,
	};

	static Dictionary bake_proxy(const Dictionary &p_source, const Dictionary &p_mesh, const Dictionary &p_settings);
};

VARIANT_BITFIELD_CAST(GardenSceneryBaker::MaterialFlag);
VARIANT_BITFIELD_CAST(GardenSceneryBaker::BakeFlag);
