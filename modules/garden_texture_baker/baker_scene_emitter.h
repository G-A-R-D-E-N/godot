/**************************************************************************/
/*  baker_scene_emitter.h                                                 */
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

#include "core/io/gpak_writer.h"
#include "core/variant/array.h"

#include <cstdint>
#include <vector>

namespace GardenBaker {

// Pure off-main-thread C++ entry point (zero Dictionary/Variant marshaling).
// Thread-safe; never touches RenderingServer, PhysicsServer, Node, or SceneTree.
bool emit_scene_rsrc_bytes(const SceneSpec &p_spec, std::vector<uint8_t> &r_out, String &r_error);
bool emit_scene_rsrc_bytes(const SceneSpec &p_spec, PackedByteArray &r_out, String &r_error);

// Batch entry point bound to GardenTextureBaker.bake_mesh_scenes_batch_to_gpak.
Array execute_mesh_scenes_batch(const Array &p_specs, const Ref<GpakWriter> &p_writer);

} // namespace GardenBaker
