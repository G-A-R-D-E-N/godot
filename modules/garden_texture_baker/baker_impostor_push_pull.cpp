/**************************************************************************/
/*  baker_impostor_push_pull.cpp                                          */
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

#include "baker_impostor_push_pull.h"

#include <algorithm>
#include <vector>

namespace GardenBaker {

namespace {

double push_pull_accumulate_cell(const double *p_values, const double *p_weights, int p_size, int p_channels, int p_x, int p_y, double *r_sum) {
	double w = 0;
	for (int dy = 0; dy < 2; dy++) {
		for (int dx = 0; dx < 2; dx++) {
			const int fx = std::min(p_size - 1, p_x * 2 + dx);
			const int fy = std::min(p_size - 1, p_y * 2 + dy);
			const int f = fy * p_size + fx;
			if (p_weights[f] <= 0) {
				continue;
			}
			w += p_weights[f];
			for (int ch = 0; ch < p_channels; ch++) {
				r_sum[ch] += p_weights[f] * p_values[f * p_channels + ch];
			}
		}
	}
	return w;
}

} // namespace

void impostor_push_pull(double *p_values, const double *p_weights, int p_size, int p_channels) {
	if (p_size <= 1) {
		return;
	}
	const int half = std::max(1, p_size / 2);
	std::vector<double> coarse(half * half * p_channels, 0.0);
	std::vector<double> coarse_weights(half * half, 0.0);
	for (int y = 0; y < half; y++) {
		for (int x = 0; x < half; x++) {
			const int c = y * half + x;
			const double w = push_pull_accumulate_cell(p_values, p_weights, p_size, p_channels, x, y, coarse.data() + c * p_channels);
			if (w <= 0) {
				continue;
			}
			for (int ch = 0; ch < p_channels; ch++) {
				coarse[c * p_channels + ch] /= w;
			}
			coarse_weights[c] = std::min(1.0, w);
		}
	}
	bool any_empty = false;
	for (double cw : coarse_weights) {
		any_empty |= cw <= 0;
	}
	if (any_empty && half > 1) {
		impostor_push_pull(coarse.data(), coarse_weights.data(), half, p_channels);
	}
	for (int y = 0; y < p_size; y++) {
		for (int x = 0; x < p_size; x++) {
			const int f = y * p_size + x;
			if (p_weights[f] > 0) {
				continue;
			}
			const int c = std::min(half - 1, y / 2) * half + std::min(half - 1, x / 2);
			for (int ch = 0; ch < p_channels; ch++) {
				p_values[f * p_channels + ch] = coarse[c * p_channels + ch];
			}
		}
	}
}

} // namespace GardenBaker
