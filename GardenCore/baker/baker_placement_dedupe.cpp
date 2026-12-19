/**************************************************************************/
/*  baker_placement_dedupe.cpp                                            */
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

#include "baker_placement_dedupe.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace GardenBaker {

namespace {

// Constraint: ASCII-only case folding; .NET OrdinalIgnoreCase also folds non-ASCII layer names.
bool ascii_equal_nocase(const std::string &p_a, const std::string &p_b) {
	if (p_a.size() != p_b.size()) {
		return false;
	}
	for (std::size_t i = 0; i < p_a.size(); i++) {
		if (std::tolower(static_cast<unsigned char>(p_a[i])) != std::tolower(static_cast<unsigned char>(p_b[i]))) {
			return false;
		}
	}
	return true;
}

} // namespace

bool placement_matrices_same(const std::array<double, 12> &p_a, const std::array<double, 12> &p_b) {
	for (std::size_t i = 0; i < p_a.size(); i++) {
		if (!std::isfinite(p_a[i]) || !std::isfinite(p_b[i])) {
			return false;
		}
		if (std::fabs(p_a[i] - p_b[i]) > PLACEMENT_DEDUPE_TOLERANCE) {
			return false;
		}
	}
	return true;
}

bool placement_layers_block(const DedupeItem &p_a, const DedupeItem &p_b) {
	bool same_layer = false;
	if (!p_a.has_layer && !p_b.has_layer) {
		same_layer = true;
	} else if (p_a.has_layer && p_b.has_layer) {
		same_layer = ascii_equal_nocase(p_a.layer, p_b.layer);
	}
	return !same_layer && (p_a.code_layer || p_b.code_layer);
}

std::vector<DedupePair> placement_dedupe_pairs(const std::vector<DedupeItem> &p_items) {
	std::vector<DedupePair> pairs;
	if (p_items.size() < 2) {
		return pairs;
	}
	std::vector<std::size_t> order(p_items.size());
	for (std::size_t i = 0; i < order.size(); i++) {
		order[i] = i;
	}
	// Constraint: the input index is the final tie-break, so the sort is a strict order and matches the C# List.Sort result.
	std::sort(order.begin(), order.end(), [&p_items](std::size_t p_a, std::size_t p_b) {
		const DedupeItem &a = p_items[p_a];
		const DedupeItem &b = p_items[p_b];
		if (a.plugin_order != b.plugin_order) {
			return a.plugin_order < b.plugin_order;
		}
		if (a.form_id != b.form_id) {
			return a.form_id < b.form_id;
		}
		return p_a < p_b;
	});
	std::vector<bool> gone(order.size(), false);
	for (std::size_t i = 0; i < order.size(); i++) {
		if (gone[i]) {
			continue;
		}
		const DedupeItem &kept = p_items[order[i]];
		for (std::size_t j = i + 1; j < order.size(); j++) {
			const DedupeItem &candidate = p_items[order[j]];
			if (gone[j] || !placement_matrices_same(kept.matrix, candidate.matrix) || placement_layers_block(kept, candidate)) {
				continue;
			}
			gone[j] = true;
			pairs.push_back(DedupePair{ order[j], order[i] });
		}
	}
	return pairs;
}

} // namespace GardenBaker
