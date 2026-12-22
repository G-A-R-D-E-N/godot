/**************************************************************************/
/*  baker_audio_batch.h                                                   */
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

#ifndef GARDEN_BAKER_STANDALONE
#include "baker_resource_batch.h"
#endif

#include "GardenCore/gpak/gpak_writer.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace GardenBaker {

// Game path -> "audio/<name>_<ext>.gfuz". False for absolute, drive, or ".." paths.
bool build_virtual_gfuz_path(const String &p_game_path, String &r_virtual_path);

// Plan filter for one listed path (normalised, lower-case): audio archive path, optional name filter, valid virtual path.
bool audio_candidate_accepted(const String &p_norm_path, const String &p_filter_lower, String &r_virtual_path);
// False when a listed entry is larger than the per-entry cap, so it is never read into memory.
bool audio_entry_size_within_limit(uint64_t p_bytes);

// Lists and reads audio through Radicle only. Fails when the Radicle library cannot be loaded.
Dictionary execute_ba2_audio_batch(
		const String &p_radicle_lib_path,
		const PackedStringArray &p_ba2_paths,
		const Dictionary &p_options,
		const Ref<GpakWriter> &p_writer);

} // namespace GardenBaker
