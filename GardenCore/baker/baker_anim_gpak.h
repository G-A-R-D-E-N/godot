/**************************************************************************/
/*  baker_anim_gpak.h                                                     */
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

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace GardenBaker {

// Compiles animation clip specs to binary RSRC v6 Animation payloads and/or
// forwards pre-built raw bytes (e.g. HKX/BA2 buffers or serialized .res blobs)
// in parallel across WorkerThreadPool into a single deterministic .gpak v1
// archive via execute_gpak_batch_v1 (zero wave flush loop, zero game-data reads).
//
// Each Dictionary entry in p_entries accepts:
//   - "path": String (required virtual path)
//   - "compress"?: bool (optional, defaults to true)
//   - EITHER "bytes": PackedByteArray (pre-built payload)
//   - OR "clip": Dictionary (length, key_count, track_paths, translations,
//                            rotations, scales, optional meta, optional loop_mode)
//   - OR inline clip keys on the entry Dictionary itself.
//
// When p_output_path is empty, returns archive bytes in result["bytes"].
// Otherwise writes atomically to p_output_path via execute_gpak_batch_v1.
Dictionary execute_animation_batch_to_gpak_v1(
		const Array &p_entries,
		const String &p_output_path = String(),
		const Dictionary &p_options = Dictionary());

// Compiles each clip entry (same "path"/"clip" shape as above) to its RSRC v6 Animation bytes
// without packing, so callers can write loose .res/.anim files. Clips with zero tracks are
// allowed. Per-entry failures do not stop the batch.
// Returns { ok: bool (all entries compiled), results: Array of { ok, path, bytes, error },
//           thread_count_used }. p_options accepts "max_threads" (>= 0) and "compress_resource" (bool,
//           default false; true writes the zstd-compressed RSRC form ResourceSaver's Compress flag produces).
Dictionary execute_animation_clips_compile_v1(const Array &p_entries, const Dictionary &p_options = Dictionary());

} // namespace GardenBaker
