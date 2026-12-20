/**************************************************************************/
/*  baker_terrain_lod_pages.cpp                                           */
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

#include "baker_terrain_lod_pages.h"

#include "baker_terrain_lod_pages_internal.h"
#include "core/crypto/crypto_core.h"
#include "core/object/worker_thread_pool.h"
#include "garden_texture_baker.h"

#include <limits>

namespace GardenBaker {
namespace terrain_lod_detail {

namespace {

struct LevelRange {
	int64_t begin = 0;
	int64_t end = 0;
};

struct DenseGrid {
	int64_t i0 = 0;
	int64_t j0 = 0;
	int64_t w = 0;
	int64_t h = 0;
	int32_t shift = 0;
	std::vector<float> data;

	int32_t step() const { return 1 << shift; }
	float get(int64_t p_i, int64_t p_j) const { return data[((p_j - j0) >> shift) * w + ((p_i - i0) >> shift)]; }
};

struct HeightGrids {
	DenseGrid dense;
	DenseGrid lattice;
};

struct SampleCtx {
	const HeightField *hf = nullptr;
	const RingData *ring = nullptr;
	DenseGrid *grid = nullptr;
};

struct NodeMeta {
	float min_h = 0.0f;
	float max_h = 0.0f;
	float error = 0.0f;
	String hash;
};

struct BuildLevelCtx {
	const NodeId *ids = nullptr;
	const int64_t *slots = nullptr;
	const HeightGrids *grids = nullptr;
	const RingLayout *ring_lay = nullptr;
	int64_t origin_i = 0;
	int64_t origin_j = 0;
	float *out_pages = nullptr;
	NodeMeta *out_meta = nullptr;
};

struct HashLevelCtx {
	const NodeId *ids = nullptr;
	const int64_t *slots = nullptr;
	const TreeDesc *tree = nullptr;
	const float *pages = nullptr;
	NodeMeta *meta = nullptr;
};

struct StageFlags {
	bool heights = false;
	bool colours = false;
	bool noise = false;
	bool lod_textures = false;
};

bool can_use_pool(WorkerThreadPool *p_pool, int64_t p_count, int p_max_threads) {
	if (p_count <= 1 || p_max_threads == 1 || p_pool == nullptr || p_pool->get_thread_count() <= 1) {
		return false;
	}
	return p_pool->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			p_pool->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void index_height_cells(const PackedInt32Array &p_coords, int64_t p_count, HeightField &r_hf) {
	r_hf.min_x = std::numeric_limits<int32_t>::max();
	r_hf.min_y = std::numeric_limits<int32_t>::max();
	r_hf.max_x = std::numeric_limits<int32_t>::lowest();
	r_hf.max_y = std::numeric_limits<int32_t>::lowest();
	r_hf.cell_to_idx.reserve(size_t(p_count));
	for (int64_t i = 0; i < p_count; i++) {
		const CellCoord c{ p_coords[i * 2], p_coords[i * 2 + 1] };
		r_hf.cell_to_idx[c] = i;
		r_hf.min_x = std::min(r_hf.min_x, c.x);
		r_hf.min_y = std::min(r_hf.min_y, c.y);
		r_hf.max_x = std::max(r_hf.max_x, c.x);
		r_hf.max_y = std::max(r_hf.max_y, c.y);
	}
}

bool parse_height_field(const Dictionary &p_spec, const PackedInt32Array &p_coords, const PackedFloat32Array &p_data, HeightField &r_hf, String &r_error) {
	if (p_coords.size() <= 0 || (p_coords.size() & 1) != 0) {
		r_error = "height_cell_coords must be non-empty even length";
		return false;
	}
	const int64_t cell_count = p_coords.size() / 2;
	int64_t expected_floats = 0;
	if (mul_overflows_i64(cell_count, k_cell_verts, expected_floats) || p_data.size() != expected_floats) {
		r_error = "height_cell_data length mismatch";
		return false;
	}
	const float def_h = float(double(p_spec.get("default_height", 0.0)));
	if (!is_finite_f32(def_h) || !all_finite(p_data.ptr(), p_data.size())) {
		r_error = "height values must be finite";
		return false;
	}
	r_hf.default_height = def_h;
	r_hf.data = p_data.ptr();
	index_height_cells(p_coords, cell_count, r_hf);
	return true;
}

void sample_row_worker(void *p_userdata, uint32_t p_row) {
	const auto *ctx = static_cast<const SampleCtx *>(p_userdata);
	DenseGrid &g = *ctx->grid;
	const int64_t j = g.j0 + (int64_t(p_row) << g.shift);
	float *dst = g.data.data() + int64_t(p_row) * g.w;
	for (int64_t col = 0; col < g.w; col++) {
		dst[col] = ctx->hf->sample(g.i0 + (col << g.shift), j, *ctx->ring);
	}
}

bool build_dense_grid(const HeightField &p_hf, const RingData &p_ring, DenseGrid &r_grid, int p_max_threads, String &r_error) {
	int64_t total = 0;
	if (r_grid.w <= 0 || r_grid.h <= 0 || mul_overflows_i64(r_grid.w, r_grid.h, total) || total > k_max_sample_grid_elems) {
		r_error = "dense height sample grid exceeds safe limit";
		return false;
	}
	r_grid.data.resize(size_t(total));
	SampleCtx ctx{ &p_hf, &p_ring, &r_grid };
	dispatch_group_task(&sample_row_worker, &ctx, r_grid.h, p_max_threads, "GardenTerrainSample");
	return true;
}

float sample_page_bilinear(const float *p_heights, double p_u, double p_v) {
	const int c0 = std::clamp(int(std::floor(p_u)), 0, k_patch_quads - 1);
	const int r0 = std::clamp(int(std::floor(p_v)), 0, k_patch_quads - 1);
	const float tu = float(p_u - double(c0));
	const float tv = float(p_v - double(r0));
	const int base = (r0 + k_apron) * k_page_verts + (c0 + k_apron);
	const float south = (1.0f - tu) * p_heights[base] + tu * p_heights[base + 1];
	const float north = (1.0f - tu) * p_heights[base + k_page_verts] + tu * p_heights[base + k_page_verts + 1];
	return (1.0f - tv) * south + tv * north;
}

float compute_node_error(const DenseGrid &p_grid, const float *p_page, int64_t p_i0, int64_t p_j0, int32_t p_stride) {
	if (p_stride <= p_grid.step()) {
		return 0.0f;
	}
	float err = 0.0f;
	const double inv = 1.0 / double(p_stride);
	for (int dj = 0; dj <= k_patch_quads * p_stride; dj += p_grid.step()) {
		for (int di = 0; di <= k_patch_quads * p_stride; di += p_grid.step()) {
			const float fine = p_grid.get(p_i0 + di, p_j0 + dj);
			err = std::max(err, std::abs(fine - sample_page_bilinear(p_page, double(di) * inv, double(dj) * inv)));
		}
	}
	return err;
}

void build_node_worker(void *p_userdata, uint32_t p_idx) {
	const auto *ctx = static_cast<const BuildLevelCtx *>(p_userdata);
	const NodeId id = ctx->ids[p_idx];
	const bool use_lat = (ctx->ring_lay != nullptr) && !(id.level <= k_max_root_level && ctx->ring_lay->in_box(id));
	const DenseGrid &grid = use_lat ? ctx->grids->lattice : ctx->grids->dense;
	const int32_t s = id.sample_stride();
	const int64_t i0 = ctx->origin_i + int64_t(id.min_cell_x()) * k_patch_quads;
	const int64_t j0 = ctx->origin_j + int64_t(id.min_cell_y()) * k_patch_quads;
	float *page = ctx->out_pages + ctx->slots[p_idx] * k_page_height_floats;
	float min_h = std::numeric_limits<float>::max();
	float max_h = std::numeric_limits<float>::lowest();
	for (int row = -k_apron; row <= k_patch_quads + k_apron; row++) {
		for (int col = -k_apron; col <= k_patch_quads + k_apron; col++) {
			const float h = grid.get(i0 + int64_t(col) * s, j0 + int64_t(row) * s);
			page[(row + k_apron) * k_page_verts + (col + k_apron)] = h;
			if (col >= 0 && col <= k_patch_quads && row >= 0 && row <= k_patch_quads) {
				min_h = std::min(min_h, h);
				max_h = std::max(max_h, h);
			}
		}
	}
	ctx->out_meta[ctx->slots[p_idx]] = { min_h, max_h, compute_node_error(grid, page, i0, j0, s), String() };
}

void write_le_i32(uint8_t p_dst[4], int32_t p_val) {
	const uint32_t u = uint32_t(p_val);
	p_dst[0] = uint8_t(u & 0xFFu);
	p_dst[1] = uint8_t((u >> 8) & 0xFFu);
	p_dst[2] = uint8_t((u >> 16) & 0xFFu);
	p_dst[3] = uint8_t((u >> 24) & 0xFFu);
}

String hash_node_hex8(const NodeId &p_id, const TreeDesc &p_tree, const float *p_heights, const String p_children[4]) {
	CryptoCore::SHA256Context sha;
	if (sha.start() != OK) {
		return String();
	}
	uint8_t hdr[16];
	write_le_i32(hdr + 0, k_algorithm_version);
	write_le_i32(hdr + 4, p_id.level);
	write_le_i32(hdr + 8, p_tree.origin_cell_x + p_id.min_cell_x());
	write_le_i32(hdr + 12, p_tree.origin_cell_y + p_id.min_cell_y());
	sha.update(hdr, 16);
	sha.update(reinterpret_cast<const uint8_t *>(p_heights), k_page_height_floats * sizeof(float));
	const uint8_t zero = 0;
	for (int q = 0; q < 4; q++) {
		const CharString cs = p_children[q].ascii();
		if (cs.length() > 0) {
			sha.update(reinterpret_cast<const uint8_t *>(cs.get_data()), size_t(cs.length()));
		}
		sha.update(&zero, 1);
	}
	uint8_t digest[32] = {};
	if (sha.finish(digest) != OK) {
		return String();
	}
	static const char k_hex[] = "0123456789abcdef";
	char out[17];
	for (int i = 0; i < 8; i++) {
		out[i * 2 + 0] = k_hex[(digest[i] >> 4) & 0xFu];
		out[i * 2 + 1] = k_hex[digest[i] & 0xFu];
	}
	out[16] = '\0';
	return String(out);
}

void hash_node_worker(void *p_userdata, uint32_t p_idx) {
	const auto *ctx = static_cast<const HashLevelCtx *>(p_userdata);
	const NodeId id = ctx->ids[p_idx];
	const int64_t slot = ctx->slots[p_idx];
	NodeMeta &m = ctx->meta[slot];
	String child_hashes[4];
	if (id.level > 0) {
		for (int q = 0; q < 4; q++) {
			const auto it = ctx->tree->node_to_slot.find(id.child(q));
			if (it == ctx->tree->node_to_slot.end()) {
				continue;
			}
			const NodeMeta &cm = ctx->meta[it->second];
			m.min_h = std::min(m.min_h, cm.min_h);
			m.max_h = std::max(m.max_h, cm.max_h);
			m.error = std::max(m.error, cm.error);
			child_hashes[q] = cm.hash;
		}
	}
	m.hash = hash_node_hex8(id, *ctx->tree, ctx->pages + slot * k_page_height_floats, child_hashes);
}

void collect_tree_nodes(TreeDesc &r_tree, std::vector<LevelRange> &r_ranges) {
	r_tree.nodes.clear();
	r_tree.node_to_slot.clear();
	r_ranges.clear();
	for (int32_t level = 0; level <= r_tree.root_level; level++) {
		const int64_t begin = int64_t(r_tree.nodes.size());
		const int32_t across = nodes_across(r_tree.width_cells, level);
		const int32_t down = nodes_across(r_tree.height_cells, level);
		for (int32_t y = 0; y < down; y++) {
			for (int32_t x = 0; x < across; x++) {
				const NodeId id{ level, x, y };
				if (!r_tree.sparse || r_tree.layout.exists(id)) {
					const int64_t slot = int64_t(r_tree.nodes.size());
					r_tree.nodes.push_back(id);
					r_tree.node_to_slot[id] = slot;
				}
			}
		}
		r_ranges.push_back({ begin, int64_t(r_tree.nodes.size()) });
	}
}

void write_tree_header(const TreeDesc &p_tree, Dictionary &r_out) {
	r_out["origin_cell_x"] = p_tree.origin_cell_x;
	r_out["origin_cell_y"] = p_tree.origin_cell_y;
	r_out["width_cells"] = p_tree.width_cells;
	r_out["height_cells"] = p_tree.height_cells;
	r_out["root_level"] = p_tree.root_level;
	r_out["sparse"] = p_tree.sparse;
	r_out["node_count"] = int64_t(p_tree.nodes.size());
}

bool pack_height_outputs(const TreeDesc &p_tree, const PackedFloat32Array &p_pages, const std::vector<NodeMeta> &p_meta, Dictionary &r_out, String &r_error) {
	const int64_t n = int64_t(p_tree.nodes.size());
	PackedInt32Array ids;
	PackedFloat32Array mins, maxs, errs;
	PackedStringArray hashes;
	if (ids.resize(n * 3) != OK || mins.resize(n) != OK || maxs.resize(n) != OK ||
			errs.resize(n) != OK || hashes.resize(n) != OK) {
		r_error = "failed to allocate height output metadata arrays";
		return false;
	}
	int32_t *idp = ids.ptrw();
	for (int64_t i = 0; i < n; i++) {
		idp[i * 3 + 0] = p_tree.nodes[i].level;
		idp[i * 3 + 1] = p_tree.nodes[i].x;
		idp[i * 3 + 2] = p_tree.nodes[i].y;
		mins.ptrw()[i] = p_meta[i].min_h;
		maxs.ptrw()[i] = p_meta[i].max_h;
		errs.ptrw()[i] = p_meta[i].error;
		hashes.set(i, p_meta[i].hash);
	}
	write_tree_header(p_tree, r_out);
	r_out["node_ids"] = ids;
	r_out["node_min_heights"] = mins;
	r_out["node_max_heights"] = maxs;
	r_out["node_errors"] = errs;
	r_out["node_hashes"] = hashes;
	r_out["height_pages"] = p_pages;
	return true;
}

bool prepare_height_grids(const HeightField &p_hf, const RingData &p_ring, const TreeDesc &p_tree, HeightGrids &r_grids, int p_max_threads, String &r_error) {
	const int64_t oi = int64_t(p_tree.origin_cell_x) * k_patch_quads;
	const int64_t oj = int64_t(p_tree.origin_cell_y) * k_patch_quads;
	if (!p_ring.present) {
		const int32_t pad = k_apron << p_tree.root_level;
		const int64_t si = int64_t(nodes_across(p_tree.width_cells, p_tree.root_level)) * (int64_t(1) << p_tree.root_level) * k_patch_quads;
		const int64_t sj = int64_t(nodes_across(p_tree.height_cells, p_tree.root_level)) * (int64_t(1) << p_tree.root_level) * k_patch_quads;
		r_grids.dense = { oi - pad, oj - pad, si + 1 + 2 * pad, sj + 1 + 2 * pad, 0, {} };
		return build_dense_grid(p_hf, p_ring, r_grids.dense, p_max_threads, r_error);
	}
	const int32_t pad = k_apron << k_max_root_level;
	const int64_t bi = oi + int64_t(p_tree.layout.box_x) * k_patch_quads;
	const int64_t bj = oj + int64_t(p_tree.layout.box_y) * k_patch_quads;
	r_grids.dense = { bi - pad, bj - pad, int64_t(p_tree.layout.box_w) * k_patch_quads + 1 + 2 * pad,
		int64_t(p_tree.layout.box_h) * k_patch_quads + 1 + 2 * pad, 0, {} };
	const int32_t lpad = (k_apron << p_tree.root_level) / k_ring_stride;
	const int64_t lw = ((int64_t(1) << p_tree.root_level) * k_patch_quads) / k_ring_stride + 1 + 2 * lpad;
	r_grids.lattice = { oi - int64_t(lpad) * k_ring_stride, oj - int64_t(lpad) * k_ring_stride, lw, lw, k_ring_level, {} };
	return build_dense_grid(p_hf, p_ring, r_grids.dense, p_max_threads, r_error) &&
			build_dense_grid(p_hf, p_ring, r_grids.lattice, p_max_threads, r_error);
}

bool init_height_tree(const HeightField &p_hf, const RingData &p_ring, TreeDesc &r_tree, String &r_error) {
	if (p_ring.present) {
		RingLayout lay;
		if (!compute_ring_layout(p_hf, p_ring, lay, r_error)) {
			return false;
		}
		r_tree = { lay.origin_cell_x, lay.origin_cell_y, lay.width_cells,
			lay.height_cells, lay.root_level, true, lay, {}, {} };
		return true;
	}
	const int64_t w = int64_t(p_hf.max_x) - int64_t(p_hf.min_x) + 1;
	const int64_t h = int64_t(p_hf.max_y) - int64_t(p_hf.min_y) + 1;
	if (w <= 0 || h <= 0 || w > k_max_cell_span || h > k_max_cell_span) {
		r_error = "height cell bounds span out of range";
		return false;
	}
	int32_t root = 0;
	while (root < k_max_root_level && (1 << root) < std::max(int32_t(w), int32_t(h))) {
		root++;
	}
	r_tree = { p_hf.min_x, p_hf.min_y, int32_t(w), int32_t(h), root, false, {}, {}, {} };
	return true;
}

void run_height_levels(
		const TreeDesc &p_tree,
		const HeightGrids &p_grids,
		const std::vector<LevelRange> &p_ranges,
		int p_max_threads,
		PackedFloat32Array &r_pages,
		std::vector<NodeMeta> &r_meta) {
	std::vector<int64_t> slots(p_tree.nodes.size());
	for (size_t i = 0; i < slots.size(); i++) {
		slots[i] = int64_t(i);
	}
	const int64_t oi = int64_t(p_tree.origin_cell_x) * k_patch_quads;
	const int64_t oj = int64_t(p_tree.origin_cell_y) * k_patch_quads;
	for (const auto &range : p_ranges) {
		const int64_t cnt = range.end - range.begin;
		if (cnt <= 0) {
			continue;
		}
		BuildLevelCtx bctx{ p_tree.nodes.data() + range.begin, slots.data() + range.begin, &p_grids,
			p_tree.sparse ? &p_tree.layout : nullptr, oi, oj, r_pages.ptrw(), r_meta.data() };
		dispatch_group_task(&build_node_worker, &bctx, cnt, p_max_threads, "GardenTerrainBuild");
		HashLevelCtx hctx{ p_tree.nodes.data() + range.begin, slots.data() + range.begin, &p_tree, r_pages.ptr(), r_meta.data() };
		dispatch_group_task(&hash_node_worker, &hctx, cnt, p_max_threads, "GardenTerrainHash");
	}
}

bool bake_height_stage(const Dictionary &p_spec, const RingData &p_ring, TreeDesc &r_tree, int p_max_threads, Dictionary &r_out, String &r_error) {
	const PackedInt32Array coords = p_spec.get("height_cell_coords", PackedInt32Array());
	const PackedFloat32Array data = p_spec.get("height_cell_data", PackedFloat32Array());
	HeightField hf;
	HeightGrids grids;
	if (!parse_height_field(p_spec, coords, data, hf, r_error) || !init_height_tree(hf, p_ring, r_tree, r_error) ||
			!prepare_height_grids(hf, p_ring, r_tree, grids, p_max_threads, r_error)) {
		return false;
	}
	std::vector<LevelRange> ranges;
	collect_tree_nodes(r_tree, ranges);
	PackedFloat32Array pages;
	int64_t total_floats = 0;
	if (mul_overflows_i64(int64_t(r_tree.nodes.size()), k_page_height_floats, total_floats) || pages.resize(total_floats) != OK) {
		r_error = "failed to allocate height_pages buffer";
		return false;
	}
	std::vector<NodeMeta> meta(r_tree.nodes.size());
	run_height_levels(r_tree, grids, ranges, p_max_threads, pages, meta);
	return pack_height_outputs(r_tree, pages, meta, r_out, r_error);
}

bool parse_explicit_tree(const Dictionary &p_spec, TreeDesc &r_tree, String &r_error) {
	r_tree.origin_cell_x = int32_t(int64_t(p_spec.get("tree_origin_x", 0)));
	r_tree.origin_cell_y = int32_t(int64_t(p_spec.get("tree_origin_y", 0)));
	r_tree.width_cells = int32_t(int64_t(p_spec.get("tree_width", 0)));
	r_tree.height_cells = int32_t(int64_t(p_spec.get("tree_height", 0)));
	r_tree.root_level = int32_t(int64_t(p_spec.get("tree_root_level", -1)));
	if (r_tree.width_cells <= 0 || r_tree.height_cells <= 0 ||
			r_tree.width_cells > k_max_cell_span || r_tree.height_cells > k_max_cell_span ||
			r_tree.root_level < 0 || r_tree.root_level > k_max_ring_root_level) {
		r_error = "explicit tree metadata missing or out of range for colour bake";
		return false;
	}
	r_tree.sparse = false;
	std::vector<LevelRange> ranges;
	collect_tree_nodes(r_tree, ranges);
	return true;
}

StageFlags detect_stage_flags(const Dictionary &p_spec) {
	StageFlags f;
	f.heights = p_spec.has("height_cell_coords") || p_spec.has("height_cell_data");
	f.colours = p_spec.has("colour_cell_coords") || p_spec.has("colour_cell_rgb") ||
			p_spec.has("surface_cell_coords") || p_spec.has("surface_cell_data");
	f.noise = p_spec.has("noise_dds_bytes") || p_spec.has("detail_normals_dds_bytes");
	f.lod_textures = p_spec.has("lod_layer_dds_bytes") || p_spec.has("lod_blocks_data");
	return f;
}

bool run_stages(const Dictionary &p_spec, const StageFlags &p_flags, int p_max_threads, Dictionary &r_out, String &r_error) {
	RingData ring;
	if (!parse_ring_data(p_spec, ring, r_error)) {
		return false;
	}
	TreeDesc tree;
	if (p_flags.heights && !bake_height_stage(p_spec, ring, tree, p_max_threads, r_out, r_error)) {
		return false;
	}
	if (p_flags.colours && !p_flags.heights && !parse_explicit_tree(p_spec, tree, r_error)) {
		return false;
	}
	if (p_flags.colours && !bake_colour_stage(p_spec, tree, ring, p_max_threads, r_out, r_error)) {
		return false;
	}
	if (p_flags.noise && !bake_noise_stage(p_spec, p_max_threads, r_out, r_error)) {
		return false;
	}
	return !p_flags.lod_textures || bake_lod_texture_stage(p_spec, r_out, r_error);
}

} // namespace

bool HeightField::try_sample(int64_t p_i, int64_t p_j, float &r_h) const {
	const int32_t gx = int32_t(floor_div(p_i, k_patch_quads));
	const int32_t gy = int32_t(floor_div(p_j, k_patch_quads));
	const int32_t x = int32_t(p_i - int64_t(gx) * k_patch_quads);
	const int32_t y = int32_t(p_j - int64_t(gy) * k_patch_quads);
	auto lookup = [&](int32_t p_cx, int32_t p_cy, int32_t p_lx, int32_t p_ly) {
		const auto it = cell_to_idx.find({ p_cx, p_cy });
		if (it == cell_to_idx.end()) {
			return false;
		}
		r_h = data[it->second * k_cell_verts + p_ly * k_patch_verts + p_lx];
		return true;
	};
	return lookup(gx, gy, x, y) || (x == 0 && lookup(gx - 1, gy, k_patch_quads, y)) ||
			(y == 0 && lookup(gx, gy - 1, x, k_patch_quads)) ||
			(x == 0 && y == 0 && lookup(gx - 1, gy - 1, k_patch_quads, k_patch_quads));
}

float HeightField::sample(int64_t p_i, int64_t p_j, const RingData &p_ring) const {
	float h = 0.0f;
	if (try_sample(p_i, p_j, h)) {
		return h;
	}
	return p_ring.covers(p_i, p_j) ? p_ring.sample_height(p_i, p_j) : default_height;
}

void dispatch_group_task(void (*p_func)(void *, uint32_t), void *p_ctx, int64_t p_count, int p_max_threads, const char *p_desc) {
	if (p_count <= 0) {
		return;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (!can_use_pool(pool, p_count, p_max_threads)) {
		for (int64_t i = 0; i < p_count; i++) {
			p_func(p_ctx, uint32_t(i));
		}
		return;
	}
	const int cap = std::max(1, std::min(int(p_count), pool->get_thread_count()));
	const int tasks = (p_max_threads > 0) ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(p_func, p_ctx, int(p_count), tasks, true, p_desc);
	pool->wait_for_group_task_completion(gid);
}

} // namespace terrain_lod_detail

Dictionary bake_terrain_lod_pages_v1(const Dictionary &p_spec) {
	using namespace terrain_lod_detail;
	const StageFlags flags = detect_stage_flags(p_spec);
	if (!flags.heights && !flags.colours && !flags.noise && !flags.lod_textures) {
		return make_error("no terrain LOD bake inputs provided");
	}
	Dictionary out;
	out["ok"] = true;
	String err;
	if (!run_stages(p_spec, flags, int(int64_t(p_spec.get("max_threads", 0))), out, err)) {
		return make_error(err);
	}
	return out;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_terrain_lod_pages_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_terrain_lod_pages_v1(p_spec);
}
