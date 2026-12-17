/**************************************************************************/
/*  baker_ao_api.h                                                        */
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

#include "baker_ao_occlusion.h"
#include "baker_proxy_input.h"

#include "core/object/class_db.h"
#include "core/object/ref_counted.h"
#include "core/string/ustring.h"
#include "core/variant/dictionary.h"

// Invariant: a created scene is immutable, so threads may sample one instance at the same time.
class GardenAmbientOcclusion : public RefCounted {
	GDCLASS(GardenAmbientOcclusion, RefCounted);

	GardenScenery::TreeData tree;
	PackedByteArray alpha;
	PackedInt32Array objects;
	PackedInt32Array slots;
	PackedFloat32Array lattice;
	PackedFloat32Array block_max;
	GardenScenery::AoLattice ground;
	GardenScenery::OcclusionScene scene;
	bool created = false;

	const char *read_scene(const Dictionary &p_scene);
	const char *read_receivers(const Dictionary &p_scene);
	const char *read_lattice(const Dictionary &p_scene);
	const char *build_slots(int64_t p_object_count);

protected:
	static void _bind_methods();

public:
	enum SampleFlag {
		SAMPLE_VALID = GardenScenery::AO_SAMPLE_VALID_BIT,
		SAMPLE_BURIED = GardenScenery::AO_SAMPLE_BURIED_BIT,
		SAMPLE_NEEDS_CALLBACK = GardenScenery::AO_SAMPLE_NEEDS_CALLBACK_BIT,
	};

	String create_scene(const Dictionary &p_scene);
	Dictionary sample(const Dictionary &p_params, const Dictionary &p_points) const;
};

VARIANT_BITFIELD_CAST(GardenAmbientOcclusion::SampleFlag);
