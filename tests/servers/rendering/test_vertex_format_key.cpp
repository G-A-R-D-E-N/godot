/**************************************************************************/
/*  test_vertex_format_key.cpp                                            */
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

TEST_FORCE_LINK(test_vertex_format_key)

#ifdef RD_ENABLED

#include "servers/rendering/rendering_device.h"

namespace TestVertexFormatKey {

static RenderingDevice::VertexDescriptionKey make_two_stream_key(uint32_t p_first_binding, uint32_t p_second_binding) {
	RenderingDevice::VertexDescriptionKey key;
	const uint32_t bindings[2] = { p_first_binding, p_second_binding };
	for (uint32_t i = 0; i < 2; i++) {
		RD::VertexAttribute attribute;
		attribute.binding = bindings[i];
		attribute.location = i;
		attribute.format = RD::DATA_FORMAT_R32G32B32A32_SFLOAT;
		attribute.stride = 16;
		key.vertex_formats.push_back(attribute);
	}
	return key;
}

TEST_CASE("[RenderingDevice] Vertex formats that differ only in their bindings are cached apart") {
	const RenderingDevice::VertexDescriptionKey straight = make_two_stream_key(0, 1);
	const RenderingDevice::VertexDescriptionKey exchanged = make_two_stream_key(1, 0);

	CHECK(straight == make_two_stream_key(0, 1));
	CHECK_FALSE(straight == exchanged);
	CHECK(straight.hash() != exchanged.hash());

	HashMap<RenderingDevice::VertexDescriptionKey, int, RenderingDevice::VertexDescriptionHash> straight_first;
	straight_first[straight] = 1;
	CHECK_FALSE(straight_first.has(exchanged));

	HashMap<RenderingDevice::VertexDescriptionKey, int, RenderingDevice::VertexDescriptionHash> exchanged_first;
	exchanged_first[exchanged] = 1;
	CHECK_FALSE(exchanged_first.has(straight));
}

} // namespace TestVertexFormatKey

#endif // RD_ENABLED
