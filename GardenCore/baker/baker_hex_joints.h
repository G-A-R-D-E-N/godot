/**************************************************************************/
/*  baker_hex_joints.h                                                    */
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

namespace GardenBaker {

struct HexOptions {
	int max_side = 256;
	double min_lattice_corr = 0.5;
	double max_stochastic_corr = 0.2;
	double far_radius_tiles = 0.125;
	int max_offsets = 64;
	bool slab_grids = true;
	int joint_segments = 16;
	double joint_sigma = 3.0;
	double joint_peak_fraction = 0.5;
	double joint_grid_coverage = 0.6;
	double joint_bond_coverage = 0.35;
	double joint_line_coverage = 0.75;
	int joint_max_count = 32;
	int joint_min_side = 128;
	double joint_bond_contrast = 1.25;
};

struct HexGridResult {
	int kind = 0; // 0=None, 1=Grid, 2=Joints
	int u = 0;
	int v = 0;
	int phase_u = 0;
	int phase_v = 0;
	double score = 0.0;
	int bond = 0; // 0=None, 1=Rows, 2=Columns
	double cell_phase_u = 0.0;
	double cell_phase_v = 0.0;
};

HexGridResult measure_hex_joints(const std::vector<uint8_t> &p_px, int p_w, int p_h, const HexOptions &p_o);

} // namespace GardenBaker
