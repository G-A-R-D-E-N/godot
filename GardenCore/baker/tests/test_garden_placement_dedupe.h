/**************************************************************************/
/*  test_garden_placement_dedupe.h                                        */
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

#include "tests/test_macros.h"

#include "GardenCore/baker/baker_placement_dedupe.h"

#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace TestGardenPlacementDedupe {

// Mirrors the seeded generator in the scratch C# harness that runs the verbatim
// DuplicatePlacements.Group. Same draws in the same order, so the digest must match.
struct Lcg {
	uint64_t s;
	explicit Lcg(uint64_t p_seed) :
			s(p_seed) {}
	int next(int p_n) {
		s = s * 6364136223846793005ULL + 1442695040888963407ULL;
		return static_cast<int>((s >> 33) % static_cast<uint64_t>(p_n));
	}
};

inline const char *plugin_name(int p_sel) {
	static const char *names[4] = { "Fallout4.esm", "DLC01.esm", "Mod.esp", "Unknown.esp" };
	return names[p_sel];
}

inline int plugin_order_of(int p_sel) {
	return p_sel < 3 ? p_sel : std::numeric_limits<int>::max();
}

inline bool starts_with_nocase(const char *p_text, const char *p_prefix) {
	for (std::size_t i = 0; p_prefix[i] != '\0'; i++) {
		if (p_text[i] == '\0' || std::tolower(static_cast<unsigned char>(p_text[i])) != std::tolower(static_cast<unsigned char>(p_prefix[i]))) {
			return false;
		}
	}
	return true;
}

inline bool code_layer_editor(const char *p_editor) {
	if (p_editor == nullptr) {
		return false;
	}
	return starts_with_nocase(p_editor, "Video") || starts_with_nocase(p_editor, "WorkshopBorder");
}

inline uint64_t fnv_append(uint64_t p_hash, const std::string &p_text) {
	for (unsigned char b : p_text) {
		p_hash ^= b;
		p_hash *= 1099511628211ULL;
	}
	return p_hash;
}

inline GardenBaker::DedupeItem make_item(int p_plugin, uint32_t p_id, const std::array<double, 12> &p_matrix) {
	GardenBaker::DedupeItem item;
	item.plugin_order = plugin_order_of(p_plugin);
	item.form_id = p_id;
	item.matrix = p_matrix;
	return item;
}

inline std::array<double, 12> zero_matrix() {
	std::array<double, 12> m = {};
	return m;
}

TEST_CASE("[GardenTextureBaker] Placement dedupe digest matches the C# DuplicatePlacements.Group over 3000 seeded cases") {
	static const double pert[6] = { 0.0, 1e-5, -1e-5, 1e-4, 1.5e-4, -9.9999e-5 };
	static const char *layers[4] = { nullptr, "L1", "l1", "L2" };
	static const char *editors[5] = { nullptr, "Video01", "video_x", "WorkshopBorderA", "Main" };

	Lcg rng(20261219ULL);
	uint64_t hash = 1469598103934665603ULL;
	std::size_t total_drops = 0;
	int cases_with_drops = 0;
	const int cases = 3000;
	for (int c = 0; c < cases; c++) {
		int n = 1 + rng.next(12);
		std::vector<GardenBaker::DedupeItem> items;
		std::vector<std::string> form_keys;
		std::vector<std::array<double, 12>> matrices;
		for (int i = 0; i < n; i++) {
			int id = rng.next(16);
			int plugin = rng.next(4);
			int layer_sel = rng.next(4);
			int editor_sel = rng.next(5);
			int mode = rng.next(3);
			std::array<double, 12> m = zero_matrix();
			if (mode == 0 || i == 0) {
				for (int e = 0; e < 12; e++) {
					int b = rng.next(9);
					int p = rng.next(6);
					int nan = rng.next(200);
					m[e] = nan == 0 ? std::nan("") : (static_cast<double>(b) - 4.0) * 0.5 + pert[p];
				}
			} else {
				int j = rng.next(i);
				m = matrices[j];
				int k = rng.next(12);
				int p = rng.next(6);
				m[k] = m[k] + pert[p];
			}
			GardenBaker::DedupeItem item = make_item(plugin, static_cast<uint32_t>(id), m);
			item.has_layer = layers[layer_sel] != nullptr;
			if (item.has_layer) {
				item.layer = layers[layer_sel];
			}
			item.code_layer = code_layer_editor(editors[editor_sel]);
			char key[64];
			std::snprintf(key, sizeof(key), "%X:%s", static_cast<unsigned>(id), plugin_name(plugin));
			items.push_back(item);
			form_keys.push_back(key);
			matrices.push_back(m);
		}

		std::vector<GardenBaker::DedupePair> pairs = GardenBaker::placement_dedupe_pairs(items);
		if (!pairs.empty()) {
			cases_with_drops++;
		}
		total_drops += pairs.size();

		std::string text = "c" + std::to_string(c) + " " + std::to_string(pairs.size()) + "\n";
		for (const GardenBaker::DedupePair &pair : pairs) {
			text += form_keys[pair.dropped] + ">" + form_keys[pair.kept] + "\n";
		}
		hash = fnv_append(hash, text);
	}
	CHECK(total_drops == 4938u);
	CHECK(cases_with_drops == 2035);
	CHECK(hash == 0x458674108201AB0FULL);
}

TEST_CASE("[GardenTextureBaker] Placement dedupe keeps the lower form id and drops the other") {
	std::vector<GardenBaker::DedupeItem> items = {
		make_item(0, 2, zero_matrix()),
		make_item(0, 1, zero_matrix()),
	};
	std::vector<GardenBaker::DedupePair> pairs = GardenBaker::placement_dedupe_pairs(items);
	REQUIRE(pairs.size() == 1u);
	CHECK(pairs[0].dropped == 0u);
	CHECK(pairs[0].kept == 1u);
}

TEST_CASE("[GardenTextureBaker] Placement dedupe sorts an unknown plugin last") {
	std::vector<GardenBaker::DedupeItem> items = {
		make_item(3, 1, zero_matrix()),
		make_item(0, 9, zero_matrix()),
	};
	std::vector<GardenBaker::DedupePair> pairs = GardenBaker::placement_dedupe_pairs(items);
	REQUIRE(pairs.size() == 1u);
	CHECK(pairs[0].dropped == 0u);
	CHECK(pairs[0].kept == 1u);
}

TEST_CASE("[GardenTextureBaker] Placement dedupe matrix tolerance is 1e-4 per element") {
	std::array<double, 12> base = zero_matrix();
	base[3] = 0.5;
	std::array<double, 12> near = base;
	near[3] = 0.5 + 5e-5;
	std::array<double, 12> far = base;
	far[3] = 0.5 + 1e-3;
	std::vector<GardenBaker::DedupeItem> items = {
		make_item(0, 1, base),
		make_item(0, 2, near),
		make_item(0, 3, far),
	};
	std::vector<GardenBaker::DedupePair> pairs = GardenBaker::placement_dedupe_pairs(items);
	REQUIRE(pairs.size() == 1u);
	CHECK(pairs[0].dropped == 1u);
	CHECK(pairs[0].kept == 0u);
}

TEST_CASE("[GardenTextureBaker] Placement dedupe never matches a non-finite matrix") {
	std::array<double, 12> nan_matrix = zero_matrix();
	nan_matrix[5] = std::nan("");
	std::vector<GardenBaker::DedupeItem> items = {
		make_item(0, 1, nan_matrix),
		make_item(0, 2, nan_matrix),
	};
	CHECK(GardenBaker::placement_dedupe_pairs(items).empty());
	CHECK(GardenBaker::placement_dedupe_pairs({ make_item(0, 1, zero_matrix()) }).empty());
}

TEST_CASE("[GardenTextureBaker] Placement dedupe layers block only across a code layer") {
	GardenBaker::DedupeItem plain_a = make_item(0, 1, zero_matrix());
	GardenBaker::DedupeItem plain_b = make_item(0, 2, zero_matrix());
	plain_a.has_layer = true;
	plain_a.layer = "L1";
	plain_b.has_layer = true;
	plain_b.layer = "L2";
	CHECK_FALSE(GardenBaker::placement_layers_block(plain_a, plain_b));

	GardenBaker::DedupeItem code_b = plain_b;
	code_b.code_layer = true;
	CHECK(GardenBaker::placement_layers_block(plain_a, code_b));

	GardenBaker::DedupeItem code_same_name = plain_a;
	code_same_name.layer = "l1";
	code_same_name.code_layer = true;
	CHECK_FALSE(GardenBaker::placement_layers_block(plain_a, code_same_name));

	GardenBaker::DedupeItem no_layer_a = make_item(0, 1, zero_matrix());
	GardenBaker::DedupeItem no_layer_b = make_item(0, 2, zero_matrix());
	CHECK_FALSE(GardenBaker::placement_layers_block(no_layer_a, no_layer_b));
}

TEST_CASE("[GardenTextureBaker] Placement dedupe with fewer than two items returns no pairs") {
	CHECK(GardenBaker::placement_dedupe_pairs({}).empty());
	CHECK(GardenBaker::placement_dedupe_pairs({ make_item(0, 1, zero_matrix()) }).empty());
}

} // namespace TestGardenPlacementDedupe
