/**************************************************************************/
/*  renderer_scene_seen_depth.cpp                                         */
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

#include "renderer_scene_seen_depth.h"

#include "core/math/vector2.h"

RendererSceneSeenDepth RendererSceneSeenDepth::shared;

void RendererSceneSeenDepth::fill(const View &p_view, const Range *p_ranges) {
	view = View();
	ready = false;
	if (p_view.cell_pixels <= 0 || p_view.projection.is_orthogonal()) {
		return;
	}
	const Size2i cells = get_cells(p_view.size, p_view.cell_pixels);
	ERR_FAIL_COND(cells.x > MAX_CELLS || cells.y > MAX_CELLS);
	view = p_view;
	view_x = view.transform.basis.get_column(0);
	view_y = view.transform.basis.get_column(1);
	view_z = view.transform.basis.get_column(2);
	const Vector2 half = Vector2(view.size) * 0.5;
	scale_x = float(view.projection.columns[0][0] * half.x);
	scale_y = -float(view.projection.columns[1][1] * half.y);
	offset_x = float((1.0 - view.projection.columns[2][0]) * half.x);
	offset_y = float((1.0 + view.projection.columns[2][1]) * half.y);
	margin = 0.5f * float(view.cell_pixels);

	level_sizes[0] = cells;
	level_starts[0] = 0;
	level_count = 1;
	memcpy(ranges, p_ranges, sizeof(Range) * uint32_t(cells.x * cells.y));
	while (level_count < MAX_LEVELS && (level_sizes[level_count - 1].x > 1 || level_sizes[level_count - 1].y > 1)) {
		const Size2i from = level_sizes[level_count - 1];
		const Size2i to(MAX(1, from.x >> 1), MAX(1, from.y >> 1));
		const Range *source = ranges + level_starts[level_count - 1];
		level_sizes[level_count] = to;
		level_starts[level_count] = level_starts[level_count - 1] + uint32_t(from.x * from.y);
		Range *target = ranges + level_starts[level_count];
		for (int y = 0; y < to.y; y++) {
			const int last_y = y == to.y - 1 ? from.y - 1 : y * 2 + 1;
			for (int x = 0; x < to.x; x++) {
				const int last_x = x == to.x - 1 ? from.x - 1 : x * 2 + 1;
				Range range = source[y * 2 * from.x + x * 2];
				for (int sy = y * 2; sy <= last_y; sy++) {
					for (int sx = x * 2; sx <= last_x; sx++) {
						const Range &part = source[sy * from.x + sx];
						range.farthest = MAX(range.farthest, part.farthest);
						range.nearest = MIN(range.nearest, part.nearest);
					}
				}
				target[y * to.x + x] = range;
			}
		}
		level_count++;
	}
}

void RendererSceneSeenDepth::_find_openings(const Vector2 p_corners[4], const Vector3 &p_step, float p_widest) {
	const float width = float(view.size.x);
	const float height = float(view.size.y);
	const float step_x = scale_x * float(view_x.dot(p_step));
	const float step_y = scale_y * float(view_y.dot(p_step));
	const float step_ahead = -float(view_z.dot(p_step));
	const float inwards[4] = { step_x + offset_x * step_ahead, (width - offset_x) * step_ahead - step_x, step_y + offset_y * step_ahead, (height - offset_y) * step_ahead - step_y };
	drift = float(p_step.length()) * MAX(Math::abs(scale_x), Math::abs(scale_y)) * (1.0f + p_widest);
	for (int side = 0; side < 4; side++) {
		Opening opening;
		opening.beside = MAX(0.0f, -inwards[side]);
		const int axis = side >> 1;
		const float edge = (side & 1) ? (axis == 0 ? width : height) : 0.0f;
		for (int i = 0; i < 4; i++) {
			const Vector2 &a = p_corners[i];
			const Vector2 &b = p_corners[(i + 1) & 3];
			const float beyond_a = (side & 1) ? float(a[axis]) - edge : -float(a[axis]);
			const float beyond_b = (side & 1) ? float(b[axis]) - edge : -float(b[axis]);
			const float across_a = float(a[1 - axis]);
			if (beyond_a > MAX_TURNED_PIXELS) {
				opening.from = MIN(opening.from, across_a);
				opening.to = MAX(opening.to, across_a);
			}
			if ((beyond_a > MAX_TURNED_PIXELS) != (beyond_b > MAX_TURNED_PIXELS)) {
				const float across = across_a + (float(b[1 - axis]) - across_a) * (MAX_TURNED_PIXELS - beyond_a) / (beyond_b - beyond_a);
				opening.from = MIN(opening.from, across);
				opening.to = MAX(opening.to, across);
			}
		}
		openings[side] = opening;
	}
}

bool RendererSceneSeenDepth::_shows_more(float p_min_x, float p_min_y, float p_max_x, float p_max_y, float p_ahead) const {
	const float beyond[4] = { -p_min_x, p_max_x - float(view.size.x), -p_min_y, p_max_y - float(view.size.y) };
	const float drifted = drift / p_ahead;
	for (int side = 0; side < 4; side++) {
		const Opening &opening = openings[side];
		const bool steps_out = opening.beside > MAX_TURNED_PIXELS * LEAST_AHEAD;
		if (!(beyond[side] > (steps_out ? -margin : 0.0f))) {
			continue;
		}
		const float from = side < 2 ? p_min_y : p_min_x;
		const float to = side < 2 ? p_max_y : p_max_x;
		if (steps_out || (opening.from <= to + drifted && opening.to >= from - drifted)) {
			return true;
		}
	}
	return false;
}

bool RendererSceneSeenDepth::prepare(ObjectID p_render_buffers, const Transform3D &p_transform, const Projection &p_projection, uint64_t p_picture, uint64_t p_usec, bool p_follows_edges) {
	ready = false;
	if (view.render_buffers.is_null() || view.render_buffers != p_render_buffers || p_picture < view.picture || p_picture - view.picture > MAX_PICTURES_OLD || p_projection.is_orthogonal()) {
		return false;
	}
	const float moved = float(p_transform.origin.distance_to(view.transform.origin));
	const float seconds_old = p_usec > view.usec ? float(double(p_usec - view.usec) * 0.000001) : 0.0f;
	if (moved > MAX_MOVED || seconds_old > MAX_SECONDS_OLD) {
		return false;
	}
	const Transform3D to_view = Transform3D(view.transform.basis.transposed(), Vector3()) * Transform3D(p_transform.basis, Vector3());
	turned = moved > 0.0f;
	float shifted = 0.0f;
	float widest = 0.0f;
	Vector2 corners[4];
	for (int i = 0; i < 4; i++) {
		const Vector2 corner((i & 1) ? 1.0 : -1.0, (i & 2) ? 1.0 : -1.0);
		const Vector3 now((corner.x + p_projection.columns[2][0]) / p_projection.columns[0][0], (corner.y + p_projection.columns[2][1]) / p_projection.columns[1][1], -1.0);
		const Vector3 then = to_view.xform(now);
		if (then.z > -0.05) {
			return false;
		}
		const float x = scale_x * float(then.x / -then.z) + offset_x;
		const float y = scale_y * float(then.y / -then.z) + offset_y;
		corners[i ^ (i >> 1)] = Vector2(x, y);
		widest = MAX(widest, float(MAX(Math::abs(then.x), Math::abs(then.y)) / -then.z));
		shifted = MAX(shifted, MAX(Math::abs(x - 0.5f * float(corner.x + 1.0) * view.size.x), Math::abs(y - 0.5f * float(1.0 - corner.y) * view.size.y)));
		turned = turned || x < -MAX_TURNED_PIXELS || y < -MAX_TURNED_PIXELS || x > view.size.x + MAX_TURNED_PIXELS || y > view.size.y + MAX_TURNED_PIXELS;
	}
	follows_edges = p_follows_edges;
	if (follows_edges) {
		_find_openings(corners, p_transform.origin - view.transform.origin, widest);
	}
	slack = 0.05f + MAX_SPEED * seconds_old;
	nearest_allowed = (moved + NEAR_THINGS_SPEED * seconds_old) * MAX(Math::abs(scale_x), Math::abs(scale_y)) / margin;
	nearest_while_turning = shifted > 1.0f ? NEAREST_WHILE_TURNING : 0.0f;
	ready = true;
	return true;
}

bool RendererSceneSeenDepth::hides(const real_t p_bounds[6]) const {
	const Vector3 &from = view.transform.origin;
	const float low[3] = { float(p_bounds[0] - from.x), float(p_bounds[1] - from.y), float(p_bounds[2] - from.z) };
	const float high[3] = { float(p_bounds[3] - from.x), float(p_bounds[4] - from.y), float(p_bounds[5] - from.z) };

	const float nzx = -float(view_z.x);
	const float nzy = -float(view_z.y);
	const float nzz = -float(view_z.z);
	const float az_x[2] = { nzx * low[0], nzx * high[0] };
	const float az_y[2] = { nzy * low[1], nzy * high[1] };
	const float az_z[2] = { nzz * low[2], nzz * high[2] };
	const float least_ahead = MIN(az_x[0], az_x[1]) + (MIN(az_y[0], az_y[1]) + MIN(az_z[0], az_z[1]));
	if (!(least_ahead >= LEAST_AHEAD)) {
		return false;
	}

	float squared = 0.0f;
	for (int i = 0; i < 3; i++) {
		const float closest = CLAMP(0.0f, low[i], high[i]);
		squared += closest * closest;
	}
	const float distance = Math::sqrt(squared) * 0.99f - slack;
	if (!(distance > 0.0f)) {
		return false;
	}

	const float vx_x[2] = { float(view_x.x) * low[0], float(view_x.x) * high[0] };
	const float vx_y[2] = { float(view_x.y) * low[1], float(view_x.y) * high[1] };
	const float vx_z[2] = { float(view_x.z) * low[2], float(view_x.z) * high[2] };
	const float vy_x[2] = { float(view_y.x) * low[0], float(view_y.x) * high[0] };
	const float vy_y[2] = { float(view_y.y) * low[1], float(view_y.y) * high[1] };
	const float vy_z[2] = { float(view_y.z) * low[2], float(view_y.z) * high[2] };

	float min_x = FLT_MAX;
	float min_y = FLT_MAX;
	float max_x = -FLT_MAX;
	float max_y = -FLT_MAX;
	for (int iz = 0; iz < 2; iz++) {
		const float azz = az_z[iz];
		const float vxz = vx_z[iz];
		const float vyz = vy_z[iz];
		for (int iy = 0; iy < 2; iy++) {
			const float azy = az_y[iy] + azz;
			const float vxy = vx_y[iy] + vxz;
			const float vyy = vy_y[iy] + vyz;
			for (int ix = 0; ix < 2; ix++) {
				const float inv_ahead = 1.0f / (az_x[ix] + azy);
				const float px = (vx_x[ix] + vxy) * inv_ahead;
				const float py = (vy_x[ix] + vyy) * inv_ahead;
				min_x = MIN(min_x, px);
				min_y = MIN(min_y, py);
				max_x = MAX(max_x, px);
				max_y = MAX(max_y, py);
			}
		}
	}
	const float sx_min = scale_x * min_x + offset_x;
	const float sx_max = scale_x * max_x + offset_x;
	const float sy_min = scale_y * min_y + offset_y;
	const float sy_max = scale_y * max_y + offset_y;
	min_x = MIN(sx_min, sx_max);
	max_x = MAX(sx_min, sx_max);
	min_y = MIN(sy_min, sy_max);
	max_y = MAX(sy_min, sy_max);
	const float width = float(view.size.x);
	const float height = float(view.size.y);
	if (!(max_x > 0.0f && max_y > 0.0f && min_x < width && min_y < height)) {
		return false;
	}
	if (turned && (follows_edges ? _shows_more(min_x, min_y, max_x, max_y, least_ahead) : (min_x < 0.0f || min_y < 0.0f || max_x > width || max_y > height))) {
		return false;
	}

	const float wide_x = MAX(Math::abs(min_x - offset_x), Math::abs(max_x - offset_x)) / scale_x;
	const float wide_y = MAX(Math::abs(min_y - offset_y), Math::abs(max_y - offset_y)) / scale_y;
	const float nearest = MAX(nearest_while_turning, nearest_allowed * (1.0f + wide_x * wide_x + wide_y * wide_y));

	const float to_cells = 1.0f / float(view.cell_pixels);
	const Size2i last = level_sizes[0] - Size2i(1, 1);
	const int from_x = CLAMP(int((MAX(min_x, 0.0f) - margin) * to_cells), 0, last.x);
	const int from_y = CLAMP(int((MAX(min_y, 0.0f) - margin) * to_cells), 0, last.y);
	const int to_x = CLAMP(int((MIN(max_x, width) + margin) * to_cells), 0, last.x);
	const int to_y = CLAMP(int((MIN(max_y, height) + margin) * to_cells), 0, last.y);

	const int span = MAX(to_x - from_x, to_y - from_y) + 1;
	int level = 0;
	while (level < level_count - 1 && (span >> level) > 3) {
		level++;
	}
	const int finest = MAX(0, level - 2);
	for (; level >= finest; level--) {
		const Size2i size = level_sizes[level];
		const Range *cells = ranges + level_starts[level];
		const int end_x = MIN(to_x >> level, size.x - 1);
		const int end_y = MIN(to_y >> level, size.y - 1);
		bool covered = true;
		for (int y = MIN(from_y >> level, size.y - 1); y <= end_y && covered; y++) {
			for (int x = MIN(from_x >> level, size.x - 1); x <= end_x && covered; x++) {
				const Range &cell = cells[y * size.x + x];
				covered = cell.farthest < distance && cell.nearest > nearest;
			}
		}
		if (covered) {
			return true;
		}
	}
	return false;
}
