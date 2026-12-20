#pragma once

#include <cstdint>

namespace GardenTerrain {

struct EdgeTile {
	int level;
	int x;
	int y;
};

struct EdgeGrid {
	int min_level;
	int root_level;
	int width;
	int height;
};

template <typename Cover, typename External>
uint8_t edge_flags(const EdgeTile &p_tile, const EdgeGrid &p_grid, const Cover &p_cover, const External &p_external) {
	auto edge = [&](int dx, int dy) -> int {
		const int x = p_tile.x + dx;
		const int y = p_tile.y + dy;
		if (x < 0 || y < 0) {
			return 0;
		}
		const int64_t cell_x = p_tile.level < 0 ? x >> -p_tile.level : int64_t(x) << p_tile.level;
		const int64_t cell_y = p_tile.level < 0 ? y >> -p_tile.level : int64_t(y) << p_tile.level;
		if (cell_x >= p_grid.width || cell_y >= p_grid.height) {
			return 0;
		}
		if (p_tile.level <= 0 && p_external(cell_x, cell_y)) {
			return p_tile.level == 0 ? 1 : 2;
		}
		int nx = x;
		int ny = y;
		for (int level = p_tile.level; level <= p_grid.root_level; ++level) {
			if (p_cover(level, nx, ny)) {
				return level == p_tile.level ? 0 : 2;
			}
			nx >>= 1;
			ny >>= 1;
		}
		if (p_tile.level <= p_grid.min_level) {
			return 0;
		}
		const int cx = x * 2 + (dx < 0);
		const int cy = y * 2 + (dy < 0);
		return p_cover(p_tile.level - 1, cx, cy) || p_cover(p_tile.level - 1, cx + (dy != 0), cy + (dx != 0));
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
