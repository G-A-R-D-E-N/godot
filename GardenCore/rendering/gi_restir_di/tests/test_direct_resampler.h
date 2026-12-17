/**************************************************************************/
/*  test_direct_resampler.h                                               */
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

#include "GardenCore/rendering/gi_restir_di/direct_resampler.h"

#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/string/ustring.h"
#include "tests/test_macros.h"

#include <cstddef>
#include <cstdint>

namespace TestDirectResampler {

TEST_CASE("[DirectResampler] Settings keep head and tail inside DI-1's entries") {
	DirectResamplerRD::Settings settings = DirectResamplerRD::clamp_settings(true, 4, 1, 0.0625f, 0);
	CHECK(settings.head == 4);
	CHECK(settings.tail_samples == 1);
	CHECK(settings.floor_value == doctest::Approx(0.0625f));
	CHECK_FALSE(settings.live_energy);

	settings = DirectResamplerRD::clamp_settings(true, 6, 2, 0.25f, 1);
	CHECK(settings.head == 5);
	CHECK(settings.tail_samples == 2);
	CHECK(settings.live_energy);

	settings = DirectResamplerRD::clamp_settings(true, 9, 9, 0.0f, 3);
	CHECK(settings.tail_samples == 7);
	CHECK(settings.head == 0);
	CHECK(settings.floor_value == doctest::Approx(0.0001f));
	CHECK_FALSE(settings.live_energy);

	settings = DirectResamplerRD::clamp_settings(false, -1, 0, 2.0f, 0);
	CHECK_FALSE(settings.enabled);
	CHECK(settings.head == 0);
	CHECK(settings.tail_samples == 1);
	CHECK(settings.floor_value == doctest::Approx(1.0f));

	for (int head = -2; head < 10; head++) {
		for (int tail = -2; tail < 10; tail++) {
			settings = DirectResamplerRD::clamp_settings(true, head, tail, 0.0625f, 0);
			CHECK(settings.tail_samples >= 1);
			CHECK(settings.head + settings.tail_samples + 1 <= 8);
		}
	}
}

TEST_CASE("[DirectResampler] Params match the entry pass's std140 block") {
	CHECK(offsetof(DirectResamplerRD::Params, prev_view_from_view) == 64);
	CHECK(offsetof(DirectResamplerRD::Params, prev_projection) == 128);
	CHECK(offsetof(DirectResamplerRD::Params, prev_inv_projection) == 192);
	CHECK(offsetof(DirectResamplerRD::Params, camera_basis) == 256);
	CHECK(offsetof(DirectResamplerRD::Params, region_half) == 304);
	CHECK(offsetof(DirectResamplerRD::Params, floor_value) == 316);
	CHECK(offsetof(DirectResamplerRD::Params, size) == 320);
	CHECK(offsetof(DirectResamplerRD::Params, pixel_size) == 328);
	CHECK(offsetof(DirectResamplerRD::Params, cluster_shift) == 336);
	CHECK(offsetof(DirectResamplerRD::Params, z_far) == 352);
	CHECK(offsetof(DirectResamplerRD::Params, head_entries) == 360);
	CHECK(offsetof(DirectResamplerRD::Params, history_valid) == 368);
	CHECK(offsetof(DirectResamplerRD::Params, live_energy) == 372);
	CHECK(offsetof(DirectResamplerRD::Params, debug_flags) == 376);
	CHECK(offsetof(DirectResamplerRD::Params, reservoirs) == 380);
	CHECK(offsetof(DirectResamplerRD::Params, c_full) == 384);
	CHECK(offsetof(DirectResamplerRD::Params, m_temporal_cap) == 388);
	CHECK(offsetof(DirectResamplerRD::Params, dynamic_cap) == 392);
	CHECK(offsetof(DirectResamplerRD::Params, m_stored_cap) == 396);
	CHECK(offsetof(DirectResamplerRD::Params, spatial_neighbors) == 400);
	CHECK(offsetof(DirectResamplerRD::Params, spatial_radius) == 404);
	CHECK(offsetof(DirectResamplerRD::Params, counter) == 408);
	CHECK(offsetof(DirectResamplerRD::Params, head_rank) == 412);
	CHECK(offsetof(DirectResamplerRD::Params, head_swap_margin) == 416);
	CHECK(offsetof(DirectResamplerRD::Params, head_swap_frames) == 420);
	CHECK(offsetof(DirectResamplerRD::Params, temporal_reuse) == 424);
	CHECK(offsetof(DirectResamplerRD::Params, head_window) == 428);
	CHECK(offsetof(DirectResamplerRD::Params, jitter_delta) == 456);
	CHECK(sizeof(DirectResamplerRD::Params) == 512);
	CHECK(DirectResamplerRD::DEBUG_BYTES == (4 + 65536) * 4);
}

static String shader_block_body(const String &p_source, const String &p_name) {
	const int at = p_source.find(p_name);
	if (at < 0) {
		return String();
	}
	const int open = p_source.find("{", at);
	const int close = p_source.find("}", open);
	if (open < 0 || close < 0) {
		return String();
	}
	return p_source.substr(open + 1, close - open - 1);
}

static int std140_align(const String &p_type) {
	if (p_type.begins_with("mat4") || p_type.begins_with("vec4") || p_type.begins_with("uvec4") || p_type.begins_with("ivec4") || p_type.begins_with("vec3")) {
		return 16;
	}
	if (p_type.begins_with("vec2") || p_type.begins_with("ivec2") || p_type.begins_with("uvec2")) {
		return 8;
	}
	return 4;
}

static int std140_size(const String &p_type) {
	if (p_type.begins_with("mat4")) {
		return 64;
	}
	if (p_type.begins_with("vec4") || p_type.begins_with("uvec4") || p_type.begins_with("ivec4")) {
		return 16;
	}
	if (p_type.begins_with("vec3")) {
		return 12;
	}
	if (p_type.begins_with("vec2") || p_type.begins_with("ivec2") || p_type.begins_with("uvec2")) {
		return 8;
	}
	return 4;
}

static int std140_block_size(const String &p_body) {
	int offset = 0;
	for (const String &raw : p_body.split(";")) {
		const String line = raw.strip_edges();
		if (line.is_empty()) {
			continue;
		}
		const PackedStringArray parts = line.split(" ", false);
		if (parts.size() < 2) {
			continue;
		}
		const String type = parts[0];
		String declarator = parts[parts.size() - 1];
		int count = 1;
		const int bracket = declarator.find("[");
		if (bracket >= 0) {
			count = declarator.substr(bracket + 1, declarator.find("]", bracket) - bracket - 1).to_int();
			declarator = declarator.substr(0, bracket);
		}
		const int align = std140_align(type);
		const int size = std140_size(type);
		offset = ((offset + align - 1) / align) * align;
		if (count > 1) {
			const int stride = ((size + 15) / 16) * 16;
			offset += stride * count;
		} else {
			offset += size;
		}
	}
	return ((offset + 15) / 16) * 16;
}

static String find_shader_source() {
	const String relative = "GardenCore/rendering/gi_restir_di/shaders/di_resample.glsl";
	if (FileAccess::exists(relative)) {
		return FileAccess::get_file_as_string(relative);
	}
	String base = OS::get_singleton()->get_executable_path().get_base_dir();
	for (int i = 0; i < 6; i++) {
		const String candidate = base.path_join(relative);
		if (FileAccess::exists(candidate)) {
			return FileAccess::get_file_as_string(candidate);
		}
		base = base.get_base_dir();
	}
	return String();
}

TEST_CASE("[DirectResampler] Shader parameter blocks match the CPU structs") {
	const String source = find_shader_source();
	REQUIRE(!source.is_empty());

	const String params = shader_block_body(source, "uniform Params");
	REQUIRE(!params.is_empty());
	CHECK(std140_block_size(params) == int(sizeof(DirectResamplerRD::Params)));

	const String counters = shader_block_body(source, "buffer EmitterReuseCounters");
	REQUIRE(!counters.is_empty());
	int words = 0;
	for (const String &raw : counters.split(";")) {
		const String line = raw.strip_edges();
		if (!line.is_empty() && line.begins_with("uint ")) {
			words++;
		}
	}
	CHECK(words == int(sizeof(DirectResamplerRD::EmitterReuseCounters) / sizeof(uint32_t)));
	CHECK(words * 4 == int(DirectResamplerRD::EMITTER_REUSE_COUNTER_BYTES));
}

TEST_CASE("[DirectResampler] Reservoir settings stay inside the record's fields") {
	DirectResamplerRD::Settings settings = DirectResamplerRD::clamp_settings(true, 4, 1, 0.0625f, 0);
	CHECK(settings.reservoirs == DirectResamplerRD::RESERVOIRS_OFF);
	CHECK_FALSE(settings.head_rank_visible);

	DirectResamplerRD::clamp_reservoir_settings(settings, 1, true, 2, 16.0f, 32, 20, 255, 2, 0, 0.25f, 4, false);
	CHECK(settings.reservoirs == DirectResamplerRD::RESERVOIRS_B1);
	CHECK(settings.temporal_reuse);
	CHECK(settings.spatial_neighbors == 2);
	CHECK(settings.spatial_radius == doctest::Approx(16.0f));
	CHECK(settings.c_full == 32);
	CHECK(settings.m_temporal_cap == 20);
	CHECK(settings.m_stored_cap == 255);
	CHECK(settings.dynamic_cap == 2);
	CHECK_FALSE(settings.head_rank_visible);
	CHECK(settings.head_swap_margin == doctest::Approx(0.25f));
	CHECK(settings.head_swap_frames == 4);
	CHECK_FALSE(settings.head_window);

	DirectResamplerRD::clamp_reservoir_settings(settings, 7, false, 9, 500.0f, 900, 0, 4096, -3, 1, -1.0f, 12, true);
	CHECK(settings.reservoirs == DirectResamplerRD::RESERVOIRS_U1);
	CHECK_FALSE(settings.temporal_reuse);
	CHECK(settings.spatial_neighbors == DirectResamplerRD::MAX_NEIGHBORS);
	CHECK(settings.spatial_radius == doctest::Approx(64.0f));
	CHECK(settings.c_full == DirectResamplerRD::MAX_MASS);
	CHECK(settings.m_temporal_cap == 1);
	CHECK(settings.m_stored_cap == DirectResamplerRD::MAX_MASS);
	CHECK(settings.dynamic_cap == 1);
	CHECK(settings.head_rank_visible);
	CHECK(settings.head_swap_margin == doctest::Approx(0.0f));
	CHECK(settings.head_swap_frames == DirectResamplerRD::MAX_SWAP_FRAMES);
	CHECK(settings.head_window);

	DirectResamplerRD::clamp_reservoir_settings(settings, -4, true, -1, 0.0f, 0, 20, 0, 2, 3, 9.0f, 0, false);
	CHECK(settings.reservoirs == DirectResamplerRD::RESERVOIRS_OFF);
	CHECK(settings.spatial_neighbors == 0);
	CHECK(settings.spatial_radius == doctest::Approx(1.0f));
	CHECK(settings.c_full == 1);
	CHECK(settings.m_stored_cap == 1);
	CHECK_FALSE(settings.head_rank_visible);
	CHECK(settings.head_swap_margin == doctest::Approx(4.0f));
	CHECK(settings.head_swap_frames == 1);

	for (int tail = 2; tail < 8; tail++) {
		settings = DirectResamplerRD::clamp_settings(true, 0, tail, 0.0625f, 0);
		DirectResamplerRD::clamp_reservoir_settings(settings, 2, true, 2, 16.0f, 32, 20, 255, 2, 0, 0.25f, 4, false);
		CHECK(settings.reservoirs == DirectResamplerRD::RESERVOIRS_OFF);
	}
}

TEST_CASE("[DirectResampler] The frame counter steps by one on a continuous frame and by two otherwise") {
	CHECK(DirectResamplerRD::advance_counter(1, true) == 2);
	CHECK(DirectResamplerRD::advance_counter(1, false) == 3);
	CHECK(DirectResamplerRD::advance_counter(0xffffffffu, true) == 1);
	CHECK(DirectResamplerRD::advance_counter(0xfffffffeu, false) == 1);
	CHECK(DirectResamplerRD::advance_counter(0xffffffffu, false) == 1);

	uint32_t counter = 1;
	for (int frame = 0; frame < 4096; frame++) {
		const bool continuous = (frame % 7) != 3;
		const uint32_t next = DirectResamplerRD::advance_counter(counter, continuous);
		CHECK(next != 0);
		const bool temporal_accepts = ((next - 1) & 127u) == (counter & 127u);
		CHECK(temporal_accepts == continuous);
		CHECK((next & 127u) != (counter & 127u));
		counter = next;
	}
}

TEST_CASE("[DirectResampler] Default settings are off and use the live energy arm") {
	const DirectResamplerRD::Settings settings;
	CHECK_FALSE(settings.enabled);
	CHECK(settings.live_energy);
}

#ifdef DI_RESAMPLER_LAB
TEST_CASE("[DirectResampler] The lab mass bound is the registered one at the gated settings") {
	DirectResamplerRD::Settings settings;
	settings.c_full = 8;
	settings.m_temporal_cap = 20;
	settings.m_stored_cap = 255;
	settings.spatial_neighbors = 4;
	CHECK(DirectResamplerRD::lab_mass_bound(settings) == 1076);
	settings.c_full = 255;
	CHECK(DirectResamplerRD::lab_mass_bound(settings) == 1570);
	CHECK(DirectResamplerRD::lab_settings_text(settings).ends_with(" mass_bound=1570"));
	CHECK(DirectResamplerRD::lab_settings_text(settings).contains(" stale_prior=0 no_stamp=0 mass_bound="));
	settings.no_stamp = true;
	CHECK(DirectResamplerRD::lab_settings_text(settings).contains(" no_stamp=1 mass_bound=1570"));
}
#endif

} // namespace TestDirectResampler

TEST_CASE("[DirectResampler] Params field order matches di_resample.glsl") {
	const String source = TestDirectResampler::find_shader_source();
	REQUIRE_MESSAGE(!source.is_empty(), "shader source not found from CWD or executable path");
	const int at = source.find("uniform Params");
	REQUIRE(at >= 0);
	const int open = source.find("{", at);
	const int close = source.find("}", open);
	REQUIRE(open >= 0);
	REQUIRE(close > open);

	struct Field {
		const char *name;
		size_t offset;
	};
	const Field fields[] = {
		{ "inv_projection", offsetof(DirectResamplerRD::Params, inv_projection) },
		{ "prev_view_from_view", offsetof(DirectResamplerRD::Params, prev_view_from_view) },
		{ "prev_projection", offsetof(DirectResamplerRD::Params, prev_projection) },
		{ "prev_inv_projection", offsetof(DirectResamplerRD::Params, prev_inv_projection) },
		{ "camera_basis", offsetof(DirectResamplerRD::Params, camera_basis) },
		{ "region_half", offsetof(DirectResamplerRD::Params, region_half) },
		{ "floor_value", offsetof(DirectResamplerRD::Params, floor_value) },
		{ "size", offsetof(DirectResamplerRD::Params, size) },
		{ "pixel_size", offsetof(DirectResamplerRD::Params, pixel_size) },
		{ "cluster_shift", offsetof(DirectResamplerRD::Params, cluster_shift) },
		{ "cluster_width", offsetof(DirectResamplerRD::Params, cluster_width) },
		{ "cluster_type_size", offsetof(DirectResamplerRD::Params, cluster_type_size) },
		{ "max_cluster_element_count_div_32", offsetof(DirectResamplerRD::Params, max_cluster_element_count_div_32) },
		{ "z_far", offsetof(DirectResamplerRD::Params, z_far) },
		{ "frame", offsetof(DirectResamplerRD::Params, frame) },
		{ "head_entries", offsetof(DirectResamplerRD::Params, head_entries) },
		{ "tail_samples", offsetof(DirectResamplerRD::Params, tail_samples) },
		{ "history_valid", offsetof(DirectResamplerRD::Params, history_valid) },
		{ "live_energy", offsetof(DirectResamplerRD::Params, live_energy) },
		{ "debug_flags", offsetof(DirectResamplerRD::Params, debug_flags) },
		{ "reservoirs", offsetof(DirectResamplerRD::Params, reservoirs) },
		{ "c_full", offsetof(DirectResamplerRD::Params, c_full) },
		{ "m_temporal_cap", offsetof(DirectResamplerRD::Params, m_temporal_cap) },
		{ "dynamic_cap", offsetof(DirectResamplerRD::Params, dynamic_cap) },
		{ "m_stored_cap", offsetof(DirectResamplerRD::Params, m_stored_cap) },
		{ "spatial_neighbors", offsetof(DirectResamplerRD::Params, spatial_neighbors) },
		{ "spatial_radius", offsetof(DirectResamplerRD::Params, spatial_radius) },
		{ "counter", offsetof(DirectResamplerRD::Params, counter) },
		{ "head_rank", offsetof(DirectResamplerRD::Params, head_rank) },
		{ "head_swap_margin", offsetof(DirectResamplerRD::Params, head_swap_margin) },
		{ "head_swap_frames", offsetof(DirectResamplerRD::Params, head_swap_frames) },
		{ "temporal_reuse", offsetof(DirectResamplerRD::Params, temporal_reuse) },
		{ "head_window", offsetof(DirectResamplerRD::Params, head_window) },
		{ "emitter_clamp", offsetof(DirectResamplerRD::Params, emitter_clamp) },
		{ "emitter_clamp_pad0", offsetof(DirectResamplerRD::Params, emitter_clamp_pad0) },
		{ "emitter_clamp_pad1", offsetof(DirectResamplerRD::Params, emitter_clamp_pad1) },
		{ "emitter_clamp_pad2", offsetof(DirectResamplerRD::Params, emitter_clamp_pad2) },
		{ "reuse_normal", offsetof(DirectResamplerRD::Params, reuse_normal) },
		{ "reuse_depth", offsetof(DirectResamplerRD::Params, reuse_depth) },
		{ "jitter_delta", offsetof(DirectResamplerRD::Params, jitter_delta) },
		{ "emitter_room_pick", offsetof(DirectResamplerRD::Params, emitter_room_pick) },
		{ "emitter_room_pad0", offsetof(DirectResamplerRD::Params, emitter_room_pad0) },
		{ "emitter_room_pad1", offsetof(DirectResamplerRD::Params, emitter_room_pad1) },
		{ "emitter_room_pad2", offsetof(DirectResamplerRD::Params, emitter_room_pad2) },
		{ "emitter_half", offsetof(DirectResamplerRD::Params, emitter_half) },
		{ "emitter_count_misses", offsetof(DirectResamplerRD::Params, emitter_count_misses) },
		{ "emitter_spatial_taps", offsetof(DirectResamplerRD::Params, emitter_spatial_taps) },
		{ "pad_emitter_c", offsetof(DirectResamplerRD::Params, pad_emitter_c) },
		{ "emitter_visibility", offsetof(DirectResamplerRD::Params, emitter_visibility) },
		{ "pad_visibility_a", offsetof(DirectResamplerRD::Params, pad_visibility_a) },
		{ "pad_visibility_b", offsetof(DirectResamplerRD::Params, pad_visibility_b) },
		{ "pad_visibility_c", offsetof(DirectResamplerRD::Params, pad_visibility_c) },
	};
	const int count = int(sizeof(fields) / sizeof(fields[0]));

	int index = 0;
	int cursor = open + 1;
	while (true) {
		const int semi = source.find(";", cursor);
		if (semi < 0 || semi > close) {
			break;
		}
		const String line = source.substr(cursor, semi - cursor).strip_edges();
		cursor = semi + 1;
		if (line.is_empty()) {
			continue;
		}
		String name = line.get_slice(" ", line.get_slice_count(" ") - 1).strip_edges();
		const int bracket = name.find("[");
		if (bracket >= 0) {
			name = name.substr(0, bracket);
		}
		REQUIRE_MESSAGE(index < count, vformat("shader block has unexpected extra field %s at index %d", name, index));
		CHECK_MESSAGE(name == fields[index].name, vformat("field %d is %s in the shader and %s in C++", index, name, fields[index].name));
		index++;
	}
	CHECK_MESSAGE(index == count, vformat("the shader block has %d fields and C++ expects %d", index, count));
}
