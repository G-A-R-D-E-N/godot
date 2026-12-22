/**************************************************************************/
/*  garden_baker_world_extras_parse.h                                     */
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

namespace GardenBakerWorldExtras {

bool read_bytes_field(const Dictionary &p_dict, const char *p_key, PackedByteArray &r_out, std::string &r_err);
bool read_i32_field(const Dictionary &p_dict, const char *p_key, PackedInt32Array &r_out, std::string &r_err);
bool read_f32_field(const Dictionary &p_dict, const char *p_key, PackedFloat32Array &r_out, std::string &r_err);
bool read_f64_field(const Dictionary &p_dict, const char *p_key, PackedFloat64Array &r_out, std::string &r_err);
bool read_vec3_array_field(const Dictionary &p_dict, const char *p_key, PackedVector3Array &r_out, std::string &r_err);
bool read_string_array_field(const Dictionary &p_dict, const char *p_key, PackedStringArray &r_out, std::string &r_err);

bool read_dict_bytes_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err);
bool read_dict_i32_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err);
bool read_dict_f32_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err);
bool read_dict_f64_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err);

bool convert_tree_dict(const Dictionary &p_in, Dictionary &r_out, std::string &r_err);
bool convert_proxy_source(const Dictionary &p_in, Dictionary &r_out, std::string &r_err);
bool convert_proxy_mesh(const Dictionary &p_in, Dictionary &r_out, std::string &r_err);
bool convert_impostor_views(const Array &p_in, Array &r_out, std::string &r_err);
bool convert_ao_points(const Dictionary &p_in, Dictionary &r_out, std::string &r_err);

Dictionary make_extras_error(const std::string &p_msg);

} // namespace GardenBakerWorldExtras
