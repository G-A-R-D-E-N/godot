/**************************************************************************/
/*  visbuf_cluster_dag_cache.h                                            */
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
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"

#include <cstdint>

namespace RendererRD {

class VisbufClusterDagCache {
public:
	static constexpr uint32_t FORMAT_MAGIC = 0x47414456u;
	static constexpr uint32_t FORMAT_VERSION = 1u;
	static constexpr uint32_t MAX_CACHE_FILES = 16384u;

	static bool is_enabled();
	static String get_cache_dir();

	static uint64_t compute_key(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
			const uint32_t *p_indices, uint32_t p_index_count,
			const VisbufClusterDag::Config &p_config);

	static bool try_load(const String &p_cache_dir, uint64_t p_key, uint32_t p_vertex_count,
			VisbufClusterDag::Result &r_result, const VisbufClusterDag::Config &p_config = VisbufClusterDag::Config());

	static bool store(const String &p_cache_dir, uint64_t p_key, uint32_t p_vertex_count,
			const VisbufClusterDag::Result &p_result);

	static bool build_or_load(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
			const uint32_t *p_indices, uint32_t p_index_count,
			VisbufClusterDag::Result &r_result, const VisbufClusterDag::Config &p_config = VisbufClusterDag::Config());
};

} // namespace RendererRD
