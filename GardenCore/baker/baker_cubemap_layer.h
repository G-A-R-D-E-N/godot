/**************************************************************************/
/*  baker_cubemap_layer.h                                                 */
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

namespace GardenBaker {

PackedByteArray bake_cubemap_layer(
		const PackedByteArray &p_rgba,
		int p_width,
		int p_height,
		const PackedFloat64Array &p_layer,
		int p_layer_width,
		int p_layer_height,
		bool p_chain);

struct CubemapAtlasLayerArgs {
	int layer_width = 0;
	int layer_height = 0;
	int diffuse_width = 0;
	int atlas_width = 0;
	int atlas_height = 0;
	PackedInt32Array source_levels;
	PackedFloat32Array source_uvs;
	bool clamp = false;
};

PackedByteArray bake_cubemap_atlas_layer(
		const PackedByteArray &p_rgba,
		const PackedFloat64Array &p_layer,
		const CubemapAtlasLayerArgs &p_args);

} // namespace GardenBaker
