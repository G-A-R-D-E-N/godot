/**************************************************************************/
/*  test_visbuf_cluster_dag_cache.cpp                                     */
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

TEST_FORCE_LINK(test_visbuf_cluster_dag_cache)

#ifdef RD_ENABLED

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag_cache.h"

#include <cmath>
#include <cstring>

namespace TestVisbufClusterDagCache {

using RendererRD::VisbufClusterDag;
using RendererRD::VisbufClusterDagCache;
using RendererRD::VisbufResidentVertexGpu;

static void _make_grid(uint32_t p_w, uint32_t p_h, LocalVector<VisbufResidentVertexGpu> &r_v, LocalVector<uint32_t> &r_i) {
	r_v.clear();
	r_i.clear();
	for (uint32_t y = 0; y <= p_h; y++) {
		for (uint32_t x = 0; x <= p_w; x++) {
			VisbufResidentVertexGpu rv = {};
			rv.px = float(x) * 0.25f;
			rv.py = std::sin(float(x) * 0.3f) * std::cos(float(y) * 0.3f) * 0.5f;
			rv.pz = float(y) * 0.25f;
			rv.normal_oct = uint32_t(uint16_t(32767)) << 16u;
			rv.u = float(x) / float(p_w);
			rv.v = float(y) / float(p_h);
			rv.tangent_oct_sign = 0x80000000u | 32766u | (16383u << 15u);
			rv.color_rgba8 = 0xFFFFFFFFu;
			r_v.push_back(rv);
		}
	}
	const uint32_t stride = p_w + 1u;
	for (uint32_t y = 0; y < p_h; y++) {
		for (uint32_t x = 0; x < p_w; x++) {
			const uint32_t i0 = y * stride + x;
			const uint32_t i1 = i0 + 1u;
			const uint32_t i2 = i0 + stride;
			const uint32_t i3 = i2 + 1u;
			r_i.push_back(i0);
			r_i.push_back(i2);
			r_i.push_back(i1);
			r_i.push_back(i1);
			r_i.push_back(i2);
			r_i.push_back(i3);
		}
	}
}

TEST_CASE("[VisbufClusterDagCache] Key determinism, bit-exact roundtrip, and corrupt rejection") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_make_grid(24u, 24u, verts, indices);

	VisbufClusterDag::Config cfg;
	const uint64_t k1 = VisbufClusterDagCache::compute_key(verts.ptr(), verts.size(), indices.ptr(), indices.size(), cfg);
	const uint64_t k2 = VisbufClusterDagCache::compute_key(verts.ptr(), verts.size(), indices.ptr(), indices.size(), cfg);
	CHECK(k1 == k2);

	verts[0].py += 0.1f;
	const uint64_t k3 = VisbufClusterDagCache::compute_key(verts.ptr(), verts.size(), indices.ptr(), indices.size(), cfg);
	CHECK(k3 != k1);
	verts[0].py -= 0.1f;

	VisbufClusterDag::Result built;
	REQUIRE(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), built, cfg));
	CHECK(built.level_count >= 2u);

	const String tmp_dir = OS::get_singleton()->get_temp_path().path_join("visbuf_dag_cache_test");
	DirAccess::make_dir_recursive_absolute(tmp_dir);
	REQUIRE(VisbufClusterDagCache::store(tmp_dir, k1, verts.size(), built));

	VisbufClusterDag::Result loaded;
	REQUIRE(VisbufClusterDagCache::try_load(tmp_dir, k1, verts.size(), loaded));
	CHECK(loaded.level_count == built.level_count);
	CHECK(loaded.lod0_count == built.lod0_count);
	CHECK(loaded.root_count == built.root_count);
	REQUIRE(loaded.clusters.size() == built.clusters.size());

	for (uint32_t i = 0; i < built.clusters.size(); i++) {
		const VisbufClusterDag::Cluster &a = built.clusters[i];
		const VisbufClusterDag::Cluster &b = loaded.clusters[i];
		CHECK(a.lod_error == b.lod_error);
		CHECK(a.parent_error == b.parent_error);
		CHECK(a.lod_level == b.lod_level);
		CHECK(a.group_id == b.group_id);
		CHECK(a.parent_group_id == b.parent_group_id);
		CHECK(memcmp(a.bound_sphere, b.bound_sphere, sizeof(a.bound_sphere)) == 0);
		CHECK(memcmp(a.normal_cone, b.normal_cone, sizeof(a.normal_cone)) == 0);
		CHECK(memcmp(a.lod_bounds, b.lod_bounds, sizeof(a.lod_bounds)) == 0);
		CHECK(memcmp(a.parent_lod_bounds, b.parent_lod_bounds, sizeof(a.parent_lod_bounds)) == 0);
		REQUIRE(a.vertices.size() == b.vertices.size());
		CHECK(memcmp(a.vertices.ptr(), b.vertices.ptr(), a.vertices.size() * sizeof(uint32_t)) == 0);
		REQUIRE(a.triangles.size() == b.triangles.size());
		CHECK(memcmp(a.triangles.ptr(), b.triangles.ptr(), a.triangles.size()) == 0);
	}

	VisbufClusterDag::Result bad_vcount;
	CHECK_FALSE(VisbufClusterDagCache::try_load(tmp_dir, k1, verts.size() + 1u, bad_vcount));

	const String hex = String::num_uint64(k1, 16).lpad(16, "0");
	const String entry = tmp_dir.path_join(hex + ".vdag");
	{
		Vector<uint8_t> bytes = FileAccess::get_file_as_bytes(entry);
		REQUIRE(!bytes.is_empty());
		bytes.write[bytes.size() - 1] = 255u;
		Ref<FileAccess> tf = FileAccess::open(entry, FileAccess::WRITE);
		REQUIRE(tf.is_valid());
		tf->store_buffer(bytes.ptr(), bytes.size());
	}
	VisbufClusterDag::Result bad_tri;
	CHECK_FALSE(VisbufClusterDagCache::try_load(tmp_dir, k1, verts.size(), bad_tri, cfg));

	{
		Ref<FileAccess> cf = FileAccess::open(entry, FileAccess::WRITE);
		REQUIRE(cf.is_valid());
		cf->store_32(0xDEADBEEFu);
	}
	VisbufClusterDag::Result bad_magic;
	CHECK_FALSE(VisbufClusterDagCache::try_load(tmp_dir, k1, verts.size(), bad_magic, cfg));

	Ref<DirAccess> da = DirAccess::open(tmp_dir);
	if (da.is_valid()) {
		da->remove(entry);
	}
}

} // namespace TestVisbufClusterDagCache

#endif
