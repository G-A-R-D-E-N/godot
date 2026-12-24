/**************************************************************************/
/*  baker_loose_cache.h                                                   */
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
#include "core/templates/hash_map.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <functional>

namespace GardenBaker {

// Returns 0 when the Radicle library cannot be loaded or the roots cannot be opened.
int64_t open_loose_cache_session(const String &p_radicle_lib_path, const PackedStringArray &p_roots);
String locate_loose_cached(int64_t p_session_id, const PackedStringArray &p_rel_paths);
void close_loose_cache_session(int64_t p_session_id);
// Releases all active loose cache sessions and backing map storage during engine shutdown.
void clear_loose_cache_sessions();

// Keeps case; strips slashes at both ends and a leading "Data/". Empty result means unusable path.
String normalize_loose_rel(const String &p_raw);
// Cached lookup. p_locate gets the lower-case key and returns the host path, or "" when not found.
// Misses are cached too, so a missing directory is asked for once.
String locate_loose_with_cache(HashMap<String, String> &r_cache, const String &p_raw, const std::function<String(const String &)> &p_locate);

} // namespace GardenBaker
