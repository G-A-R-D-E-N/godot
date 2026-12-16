/**************************************************************************/
/*  baker_scenery_mesh.h                                                  */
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

#include <cstdint>
#include <vector>

// Invariant: every expression keeps the C# source's operation order and widths, so both produce the same numbers.
namespace GardenSceneryKernels {

// The seeded System.Random sequence of .NET.
class DotNetRandom {
	int32_t seeds[56] = {};
	int next_index = 0;
	int next_offset = 21;

public:
	explicit DotNetRandom(int32_t seed);
	int32_t next();
	double next_double();
};

struct BvhNode {
	float min[3];
	int32_t first;
	float max[3];
	int32_t count;
};

struct Roofline {
	std::vector<int32_t> first;
	std::vector<std::vector<double>> top;
	double floor = 0;
	double bin = 0;
};

// Constraint: immutable after build, so any number of threads may query it.
class ErrorMesh {
	std::vector<double> triangles;
	std::vector<double> leaf_triangles;
	std::vector<BvhNode> nodes;
	Roofline roofline;

	void build_tree();
	void build_roofline(int azimuths, double bin);
	double one_sided_percentile(const ErrorMesh &to, int samples, double percentile, int seed) const;

public:
	// False for anything the C# code has to handle itself: a ragged array, non-finite or absurd coordinates.
	bool build(const double *values, int64_t count, int azimuths, double bin);

	double distance(double x, double y, double z) const;
	double surface_error(const ErrorMesh &other, int samples, double percentile, int seed) const;
	double lost_error(const ErrorMesh &level, int samples, double percentile, int seed) const;
	double roofline_error(const ErrorMesh &other, double percentile) const;
};

// One byte per grid point (column i at (first_x + i) * step, row j at (first_y - j) * step): 1 inside any triangle.
void raster_mask(const float *triangles, int64_t count, int first_x, int first_y, int columns, int rows, double step, double epsilon, uint8_t *mask);

} // namespace GardenSceneryKernels
