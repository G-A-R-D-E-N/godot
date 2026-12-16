/**************************************************************************/
/*  baker_scenery_geometry.h                                              */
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

#include "baker_scenery_mesh.h"

#include "core/object/ref_counted.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

// One triangle soup with its search tree and roofline: MeshError.cs over plain data.
class GardenSceneryMesh : public RefCounted {
	GDCLASS(GardenSceneryMesh, RefCounted);

	GardenSceneryKernels::ErrorMesh mesh;

protected:
	static void _bind_methods();

public:
	// Invariant: p_version is MeshError.Version; a mismatch is refused so the caller keeps its own code.
	bool set_triangles(int p_version, const PackedFloat64Array &p_triangles, int p_roof_azimuths, double p_roof_bin);
	double surface_error(const Ref<GardenSceneryMesh> &p_other, int p_samples, double p_percentile, int p_seed) const;
	double lost_error(const Ref<GardenSceneryMesh> &p_level, int p_samples, double p_percentile, int p_seed) const;
	double roofline_error(const Ref<GardenSceneryMesh> &p_other, double p_percentile) const;
};

class GardenSceneryGeometry : public RefCounted {
	GDCLASS(GardenSceneryGeometry, RefCounted);

protected:
	static void _bind_methods();

public:
	// Nil when the caller must decimate itself; otherwise one Array of PackedInt32Array (per surface) per level.
	static Variant decimate_levels(const Array &p_surfaces, const PackedInt32Array &p_targets, const Dictionary &p_settings);
	static PackedByteArray raster_mask(const PackedFloat32Array &p_triangles, int p_first_x, int p_first_y, int p_columns, int p_rows, double p_step, double p_epsilon);
};
