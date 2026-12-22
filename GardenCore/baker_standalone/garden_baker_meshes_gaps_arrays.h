/**************************************************************************/
/*  garden_baker_meshes_gaps_arrays.h                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "core/variant/variant.h"

#include <string>

namespace GardenBakerMeshesGaps {

bool is_num(const Variant &p_v);
bool all_nums(const Array &p_a, int64_t p_count);
Dictionary clone_without(const Dictionary &p_src, const char *p_skip);
bool decode_b64_key(const Dictionary &p_src, const char *p_b64, const char *p_dst, Dictionary &r_dst);

bool read_i32_array(const Variant &p_v, PackedInt32Array &r_out, std::string &r_err);
bool read_f32_array(const Variant &p_v, PackedFloat32Array &r_out, std::string &r_err);
bool read_byte_field(const Variant &p_v, PackedByteArray &r_out, std::string &r_err);
bool read_str_array(const Variant &p_v, PackedStringArray &r_out, std::string &r_err);
bool read_vec2_array(const Variant &p_v, PackedVector2Array &r_out, std::string &r_err);
bool read_vec3_array(const Variant &p_v, PackedVector3Array &r_out, std::string &r_err);
bool read_color_array(const Variant &p_v, PackedColorArray &r_out, std::string &r_err);

} // namespace GardenBakerMeshesGaps
