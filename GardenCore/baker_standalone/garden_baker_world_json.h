/**************************************************************************/
/*  garden_baker_world_json.h                                             */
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

#include "core/variant/variant.h"

#include <string>

namespace GardenBakerWorldApi {

enum class CoerceMode {
	DEFAULT,
	VEC3_GEOM,
	F32_GEOM,
};

bool is_json_number(const Variant &p_val);
bool json_to_byte_array(const Variant &p_val, PackedByteArray &r_out, std::string &r_err);
bool json_to_i32_array(const Variant &p_val, PackedInt32Array &r_out, std::string &r_err);
bool json_to_f32_array(const Variant &p_val, PackedFloat32Array &r_out, std::string &r_err);
bool json_to_f64_array(const Variant &p_val, PackedFloat64Array &r_out, std::string &r_err);
bool json_to_vec3_array(const Variant &p_val, PackedVector3Array &r_out, std::string &r_err);

bool parse_request_object(const char *p_json, Dictionary &r_out, std::string &r_err);
bool coerce_world_dict(const Dictionary &p_in, CoerceMode p_mode, Dictionary &r_out, std::string &r_err);
bool coerce_world_array(const Array &p_in, CoerceMode p_mode, Array &r_out, std::string &r_err);

void append_world_variant_json(std::string &r_out, const Variant &p_val);
void append_world_dict_json(std::string &r_out, const Dictionary &p_dict);

char *alloc_world_c_string(const std::string &p_str);
bool set_world_result_json(char **r_result_json, const std::string &p_json);
void set_world_error_json_noexcept(char **r_result_json, const char *p_msg) noexcept;

} // namespace GardenBakerWorldApi
