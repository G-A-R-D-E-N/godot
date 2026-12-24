/**************************************************************************/
/*  baker_cluster_trees.h                                                 */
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

#include "baker_scene_spec.h"

#include "core/error/error_list.h"
#include "core/string/ustring.h"

#include <cstdint>
#include <vector>

namespace GardenBaker {

struct ClusterTree {
	String mesh_path;
	uint8_t mesh_key[16] = {};
	uint8_t set_hash[16] = {};
	uint32_t block_count = 0;
	uint32_t source_triangles = 0;
	std::vector<uint8_t> bytes;
};

struct ClusterTreeOutput {
	String pack_path;
	String names_root;

	bool is_wanted() const { return !pack_path.is_empty(); }
};

String get_cluster_tree_names_path(const String &p_pack_path);

bool build_cluster_trees(const SceneSpec &p_scene, const String &p_names_root, std::vector<ClusterTree> &r_trees, String &r_error);
Error write_cluster_tree_pack(const String &p_path, const std::vector<ClusterTree> &p_trees);

} // namespace GardenBaker
