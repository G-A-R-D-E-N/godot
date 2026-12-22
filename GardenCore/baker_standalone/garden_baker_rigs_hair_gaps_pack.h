/**************************************************************************/
/*  garden_baker_rigs_hair_gaps_pack.h                                    */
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

#include <cstddef>
#include <string>

namespace GardenBakerGaps {

bool write_json_out(char **r_out, const std::string &p_json);
void write_gap_error(char **r_out, const char *p_msg) noexcept;

void append_b64_field(std::string &r_out, const char *p_key, const void *p_ptr, size_t p_bytes);
void append_i64_field(std::string &r_out, const char *p_key, int64_t p_val);
void append_f64_field(std::string &r_out, const char *p_key, double p_val);
void append_bool_field(std::string &r_out, const char *p_key, bool p_val);

bool read_f64_array(const Variant &p_val, int64_t p_stride, PackedFloat64Array &r_out, std::string &r_err);
bool copy_dict_f64(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err);
bool read_opt_color4(const Dictionary &p_src, const char *p_key, bool &r_present, Color &r_out);
std::string inject_root_tints_tscn(const std::string &p_tscn, const Dictionary &p_spec, bool &r_ok, std::string &r_err);

} // namespace GardenBakerGaps
