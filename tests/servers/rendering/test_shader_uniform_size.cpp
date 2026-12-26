/**************************************************************************/
/*  test_shader_uniform_size.cpp                                          */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_shader_uniform_size)

#include "servers/rendering/shader_language.h"

namespace TestShaderUniformSize {

TEST_CASE("[ShaderLanguage] An array element of a uniform buffer takes at least 16 bytes") {
	typedef ShaderLanguage SL;
	const SL::DataType short_types[] = {
		SL::TYPE_BOOL, SL::TYPE_BVEC2, SL::TYPE_BVEC3, SL::TYPE_BVEC4,
		SL::TYPE_INT, SL::TYPE_IVEC2, SL::TYPE_IVEC3, SL::TYPE_IVEC4,
		SL::TYPE_UINT, SL::TYPE_UVEC2, SL::TYPE_UVEC3, SL::TYPE_UVEC4,
		SL::TYPE_FLOAT, SL::TYPE_VEC2, SL::TYPE_VEC3, SL::TYPE_VEC4
	};
	for (const SL::DataType type : short_types) {
		CHECK(SL::get_uniform_size(type, 0) == SL::get_datatype_size(type));
		CHECK(SL::get_uniform_size(type, 1) == 16);
		CHECK(SL::get_uniform_size(type, 5) == 80);
	}
	CHECK(SL::get_uniform_size(SL::TYPE_MAT2, 0) == 32);
	CHECK(SL::get_uniform_size(SL::TYPE_MAT2, 3) == 96);
	CHECK(SL::get_uniform_size(SL::TYPE_MAT3, 3) == 144);
	CHECK(SL::get_uniform_size(SL::TYPE_MAT4, 3) == 192);
}

} // namespace TestShaderUniformSize
