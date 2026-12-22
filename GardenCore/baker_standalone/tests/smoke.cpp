/**************************************************************************/
/*  smoke.cpp                                                             */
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

#include "garden_baker_c_api.h"

#include <cstdio>
#include <cstring>
#include <string>

int main() {
	if (garden_baker_abi_version() != GARDEN_BAKER_ABI_VERSION) {
		std::fprintf(stderr, "ABI version mismatch\n");
		return 1;
	}

	// 1. Pack two in-memory entries (with dedup) into a GPAK v1 memory buffer.
	const std::string payload = "Hello standalone garden_baker GPAK v1 payload! Repeated text for zstd compression check 1234567890 1234567890.";
	garden_baker_gpak_entry entries[2] = {
		{ "data/a.txt", reinterpret_cast<const uint8_t *>(payload.data()), payload.size(), 1 },
		{ "data/b.txt", reinterpret_cast<const uint8_t *>(payload.data()), payload.size(), 1 },
	};
	garden_baker_gpak_batch_options gpak_opts = {};
	gpak_opts.zstd_level = 3;
	gpak_opts.max_threads = 2;

	uint8_t *archive = nullptr;
	size_t archive_size = 0;
	char *json = nullptr;
	int32_t rc = garden_baker_pack_resources_batch(entries, 2, nullptr, &gpak_opts, &archive, &archive_size, &json);
	std::printf("pack_resources_batch rc=%d size=%zu json=%s\n", rc, archive_size, json ? json : "(null)");
	garden_baker_free_string(json);
	if (rc != 0 || archive == nullptr || archive_size < 128 || std::memcmp(archive, "GPAK", 4) != 0) {
		std::fprintf(stderr, "pack_resources_batch failed or bad GPAK header\n");
		garden_baker_free_bytes(archive);
		return 2;
	}
	garden_baker_free_bytes(archive);

	// 2. Compile a minimal 1-track animation clip to RSRC v6.
	const char *anim_json = R"json([
		{
			"path": "anims/idle.anim",
			"clip": {
				"length": 1.0,
				"key_count": 2,
				"loop_mode": 1,
				"track_paths": ["Skeleton3D:Hips"],
				"translations": [0, 0, 0, 0, 1, 0],
				"rotations": [0, 0, 0, 1, 0, 0, 0, 1],
				"scales": [1, 1, 1, 1, 1, 1],
				"meta": { "source": "smoke" }
			}
		}
	])json";
	char *compile_json = nullptr;
	rc = garden_baker_compile_animations_v1(anim_json, 2, 0, &compile_json);
	std::printf("compile_animations_v1 rc=%d json=%s\n", rc, compile_json ? compile_json : "(null)");
	const bool compile_ok = (rc == 0 && compile_json != nullptr && std::strstr(compile_json, "\"ok\":true") != nullptr);
	garden_baker_free_string(compile_json);
	if (!compile_ok) {
		std::fprintf(stderr, "compile_animations_v1 failed\n");
		return 3;
	}

	// 3. Pack the same animation clip into a GPAK v1 memory buffer.
	uint8_t *anim_archive = nullptr;
	size_t anim_archive_size = 0;
	char *anim_pack_json = nullptr;
	rc = garden_baker_pack_animations_v1(anim_json, nullptr, &gpak_opts, &anim_archive, &anim_archive_size, &anim_pack_json);
	std::printf("pack_animations_v1 rc=%d size=%zu json=%s\n", rc, anim_archive_size, anim_pack_json ? anim_pack_json : "(null)");
	garden_baker_free_string(anim_pack_json);
	if (rc != 0 || anim_archive == nullptr || anim_archive_size < 128 || std::memcmp(anim_archive, "GPAK", 4) != 0) {
		std::fprintf(stderr, "pack_animations_v1 failed or bad GPAK header\n");
		garden_baker_free_bytes(anim_archive);
		return 4;
	}
	garden_baker_free_bytes(anim_archive);

	std::printf("garden_baker_smoke PASSED\n");
	return 0;
}
