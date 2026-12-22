/**************************************************************************/
/*  garden_baker_rigs_hair_json.h                                         */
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

#include "core/variant/typed_array.h"
#include "core/variant/variant.h"

#include <string>

namespace GardenBakerCApi {

struct FieldErr {
	const char *name;
	std::string *msg;
};

struct SkinTintRequest {
	Array items;
	String output_gpak_path;
	String mount_prefix;
	bool is_delta = false;
	int zstd_level = 3;
};

struct NpcRigRequest {
	String radicle_lib_path;
	TypedArray<Dictionary> specs;
	int max_threads = 0;
};

bool is_json_num(const Variant &p_val);
bool read_f32_array(const Variant &p_val, int64_t p_stride, PackedFloat32Array &r_out, const FieldErr &p_err);
bool read_i32_array(const Variant &p_val, PackedInt32Array &r_out, const FieldErr &p_err);
bool read_b64_bytes(const Variant &p_val, PackedByteArray &r_out, const FieldErr &p_err);
bool read_vec2_array(const Variant &p_val, PackedVector2Array &r_out, const FieldErr &p_err);
bool read_vec3_array(const Variant &p_val, PackedVector3Array &r_out, const FieldErr &p_err);
bool read_color_array(const Variant &p_val, PackedColorArray &r_out, const FieldErr &p_err);
bool read_string_array(const Variant &p_val, PackedStringArray &r_out, const FieldErr &p_err);
bool read_transform3d(const Variant &p_val, Transform3D &r_out, const FieldErr &p_err);

bool parse_hair_request_json(const char *p_json, Dictionary &r_spec, std::string &r_err);
bool parse_skin_tint_request_json(const char *p_json, SkinTintRequest &r_req, std::string &r_err);
bool parse_npc_rig_request_json(const char *p_json, NpcRigRequest &r_req, std::string &r_err);

std::string build_hair_result_json(const Dictionary &p_res);

} // namespace GardenBakerCApi
