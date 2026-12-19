#pragma once

#include <cstdint>

namespace GardenTerrain {

template <typename Cover, typename External>
uint8_t edge_flags(int p_level, int p_x, int p_y, int p_min_level, int p_root_level, int p_width, int p_height, const Cover &p_cover, const External &p_external) {
	auto edge = [&](int dx, int dy) -> int {
		const int x = p_x + dx;
		const int y = p_y + dy;
		if (x < 0 || y < 0) {
			return 0;
		}
		const int64_t cell_x = p_level < 0 ? x >> -p_level : int64_t(x) << p_level;
		const int64_t cell_y = p_level < 0 ? y >> -p_level : int64_t(y) << p_level;
		if (cell_x >= p_width || cell_y >= p_height) {
			return 0;
		}
		if (p_level <= 0 && p_external(cell_x, cell_y)) {
			return p_level == 0 ? 1 : 2;
		}
		int nx = x;
		int ny = y;
		for (int level = p_level; level <= p_root_level; ++level) {
			if (p_cover(level, nx, ny)) {
				return level == p_level ? 0 : 2;
			}
			nx >>= 1;
			ny >>= 1;
		}
		if (p_level <= p_min_level) {
			return 0;
		}
		const int cx = x * 2 + (dx < 0);
		const int cy = y * 2 + (dy < 0);
		return p_cover(p_level - 1, cx, cy) || p_cover(p_level - 1, cx + (dy != 0), cy + (dx != 0));
	};
	return edge(-1, 0) | (edge(1, 0) << 2) | (edge(0, -1) << 4) | (edge(0, 1) << 6);
}

inline bool intersects(const double *p_box, const double *p_planes, int p_count) {
	for (int i = 0; i < p_count; ++i) {
		const double *p = p_planes + i * 4;
		const double x = p_box[p[0] >= 0 ? 3 : 0];
		const double y = p_box[p[1] >= 0 ? 4 : 1];
		const double z = p_box[p[2] >= 0 ? 5 : 2];
		if (p[0] * x + p[1] * y + p[2] * z + p[3] < 0) {
			return false;
		}
	}
	return true;
}

} // namespace GardenTerrain
