/**************************************************************************/
/*  baker_npc_rig_scene.h                                                 */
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

#include "core/math/transform_3d.h"
#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace GardenBaker {

struct NpcBoneSpec {
	String name;
	int32_t parent = -1;
	Transform3D rest_transform;
};

struct NpcShapeSpec {
	bool hidden = false;
	bool dismember_cap = false;
	int32_t material_index = -1;
	std::vector<std::pair<String, Variant>> node_metadata;
};

struct NpcPartMeshData {
	String name;
	String material_path;
	String bgsm_override;
	bool is_head_part = false;
	float body_weight = 0.0f;
	NpcShapeSpec shape;

	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedFloat32Array tangents;
	PackedVector2Array uvs;
	PackedColorArray colors;
	PackedInt32Array indices;

	// Optional skinning data (4 influences per vertex).
	PackedInt32Array bone_indices;
	PackedFloat32Array bone_weights;
	std::vector<String> skin_bone_names;
	std::vector<Transform3D> skin_inverse_binds;
};

struct NpcRigSceneData {
	String npc_key;
	String output_path;
	String skeleton_path;
	String race;
	bool female = false;
	float scale = 1.0f;
	std::vector<std::pair<String, Variant>> node_metadata;
	std::vector<NpcBoneSpec> bones;
	std::vector<MaterialSpec> materials;
	std::vector<NpcPartMeshData> parts;
};

// Thread-safe: pure text .tscn emission without touching SceneTree or RenderingServer.
bool emit_npc_rig_tscn(const NpcRigSceneData &p_rig, String &r_tscn, String &r_error);

// Thread-safe atomic file write (temp file in target directory + rename).
// When p_overwrite is false and the destination already exists, returns true with r_skipped = true.
bool write_npc_rig_file_atomic(
		const String &p_output_path,
		const String &p_content,
		bool p_overwrite,
		bool &r_skipped,
		String &r_error);

} // namespace GardenBaker
