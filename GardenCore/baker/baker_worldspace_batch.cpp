/**************************************************************************/
/*  baker_worldspace_batch.cpp                                            */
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

#include "baker_worldspace_batch.h"

#include "baker_worldspace_tscn.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/variant_parser.h"

#include <algorithm>
#include <atomic>
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#include <exception>
#endif
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef WINDOWS_ENABLED
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace GardenBaker {

namespace {

constexpr int MIN_WORKER_THREADS = 1;
constexpr int MAX_WORKER_THREADS = 64;

std::atomic<uint64_t> g_ws_atomic_seq{ 1 };

struct WorldspaceBatchCounters {
	std::atomic<int> compiled{ 0 };
	std::atomic<int> skipped{ 0 };
	std::atomic<int> failed{ 0 };
	std::mutex results_mutex;
	std::vector<std::string> compiled_stems;
	std::vector<std::pair<std::string, std::string>> errors;

	void add_compiled(const std::string &p_stem) {
		std::lock_guard<std::mutex> lock(results_mutex);
		compiled_stems.push_back(p_stem);
	}

	void add_error(const std::string &p_stem, const std::string &p_error) {
		std::lock_guard<std::mutex> lock(results_mutex);
		errors.emplace_back(p_stem, p_error);
	}
};

std::string to_std_utf8(const String &p_str) {
	const CharString cs = p_str.utf8();
	return std::string(cs.get_data(), static_cast<size_t>(cs.length()));
}

std::string globalize_to_utf8(const String &p_path) {
	if (p_path.is_empty()) {
		return std::string();
	}
	const String resolved = ProjectSettings::get_singleton()
			? ProjectSettings::get_singleton()->globalize_path(p_path)
			: p_path;
	return to_std_utf8(resolved);
}

std::string encode_variant_value(const Variant &p_val) {
	String encoded;
	VariantWriter::write_to_string(p_val, encoded, false);
	return to_std_utf8(encoded);
}

void parse_sorted_kv_dict(const Dictionary &p_dict, std::vector<std::pair<std::string, std::string>> &r_out) {
	const Array keys = p_dict.keys();
	r_out.reserve(static_cast<size_t>(keys.size()));
	for (int i = 0; i < keys.size(); i++) {
		const String key = String(keys[i]).strip_edges();
		if (key.is_empty()) {
			continue;
		}
		r_out.emplace_back(to_std_utf8(key), encode_variant_value(p_dict[keys[i]]));
	}
	std::sort(r_out.begin(), r_out.end(), [](const auto &a, const auto &b) {
		return a.first < b.first;
	});
}

void parse_string_list(const Variant &p_val, std::vector<std::string> &r_out) {
	if (p_val.get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray arr = p_val;
		r_out.reserve(static_cast<size_t>(arr.size()));
		for (int i = 0; i < arr.size(); i++) {
			r_out.push_back(to_std_utf8(arr[i]));
		}
	} else if (p_val.get_type() == Variant::ARRAY) {
		const Array arr = p_val;
		r_out.reserve(static_cast<size_t>(arr.size()));
		for (int i = 0; i < arr.size(); i++) {
			r_out.push_back(to_std_utf8(String(arr[i])));
		}
	}
}

void fill_transform_from_godot(const Transform3D &p_xf, WorldspaceTransform &r_out) {
	r_out.has_transform = true;
	const Basis &b = p_xf.basis;
	const Vector3 &o = p_xf.origin;
	r_out.m[0] = b.rows[0][0];
	r_out.m[1] = b.rows[0][1];
	r_out.m[2] = b.rows[0][2];
	r_out.m[3] = b.rows[1][0];
	r_out.m[4] = b.rows[1][1];
	r_out.m[5] = b.rows[1][2];
	r_out.m[6] = b.rows[2][0];
	r_out.m[7] = b.rows[2][1];
	r_out.m[8] = b.rows[2][2];
	r_out.m[9] = o.x;
	r_out.m[10] = o.y;
	r_out.m[11] = o.z;
}

void parse_node_transform(const Dictionary &p_dict, WorldspaceNodeSpec &r_node) {
	if (p_dict.has("transform_raw")) {
		r_node.transform.raw = to_std_utf8(String(p_dict["transform_raw"]));
	}
	if (p_dict.has("transform") && p_dict["transform"].get_type() == Variant::TRANSFORM3D) {
		fill_transform_from_godot(Transform3D(p_dict["transform"]), r_node.transform);
	} else if (p_dict.has("basis") || p_dict.has("position")) {
		Basis b;
		if (p_dict.has("basis") && p_dict["basis"].get_type() == Variant::BASIS) {
			b = Basis(p_dict["basis"]);
		}
		Vector3 pos;
		if (p_dict.has("position") && p_dict["position"].get_type() == Variant::VECTOR3) {
			pos = Vector3(p_dict["position"]);
		}
		fill_transform_from_godot(Transform3D(b, pos), r_node.transform);
	}
	if (p_dict.has("scale") && p_dict["scale"].get_type() == Variant::VECTOR3) {
		const Vector3 sc = Vector3(p_dict["scale"]);
		r_node.has_scale = true;
		r_node.scale[0] = sc.x;
		r_node.scale[1] = sc.y;
		r_node.scale[2] = sc.z;
	}
}

void parse_node_resources(const Dictionary &p_dict, WorldspaceNodeSpec &r_node) {
	r_node.instance_path = to_std_utf8(String(p_dict.get("instance_path", "")));
	r_node.instance_ext_id = to_std_utf8(String(p_dict.get("instance_ext_id", "")));
	r_node.mesh_path = to_std_utf8(String(p_dict.get("mesh_path", "")));
	r_node.mesh_type = to_std_utf8(String(p_dict.get("mesh_type", "")));
	r_node.mesh_ext_id = to_std_utf8(String(p_dict.get("mesh_ext_id", "")));
	r_node.mesh_sub_id = to_std_utf8(String(p_dict.get("mesh_sub_id", "")));
	r_node.material_path = to_std_utf8(String(p_dict.get("material_path", "")));
	r_node.material_type = to_std_utf8(String(p_dict.get("material_type", "")));
	r_node.material_ext_id = to_std_utf8(String(p_dict.get("material_ext_id", "")));
	r_node.occluder_sub_id = to_std_utf8(String(p_dict.get("occluder_sub_id", "")));
	r_node.occluder_ext_id = to_std_utf8(String(p_dict.get("occluder_ext_id", "")));
}

WorldspaceNodeSpec parse_node_spec(const Variant &p_val) {
	WorldspaceNodeSpec node;
	if (p_val.get_type() == Variant::STRING || p_val.get_type() == Variant::STRING_NAME) {
		node.raw_section = to_std_utf8(String(p_val));
		return node;
	}
	if (p_val.get_type() != Variant::DICTIONARY) {
		return node;
	}
	const Dictionary d = p_val;
	if (d.has("raw_section")) {
		node.raw_section = to_std_utf8(String(d["raw_section"]));
		return node;
	}
	node.name = to_std_utf8(String(d.get("name", "")));
	node.parent = to_std_utf8(String(d.get("parent", "")));
	node.layer = to_std_utf8(String(d.get("layer", "")));
	node.type = to_std_utf8(String(d.get("type", "")));
	node.visible = bool(d.get("visible", true));
	node.disabled = bool(d.get("disabled", false));
	node.unique_name = bool(d.get("unique_name", true));
	node.visibility_range_end = double(d.get("visibility_range_end", 0.0));
	node.visibility_range_end_margin = double(d.get("visibility_range_end_margin", 0.0));
	node.visibility_range_fade_mode = int(d.get("visibility_range_fade_mode", 1));
	node.raw_lines = to_std_utf8(String(d.get("raw_lines", "")));

	parse_node_resources(d, node);
	parse_node_transform(d, node);
	if (d.has("groups")) {
		parse_string_list(d["groups"], node.groups);
	}
	if (d.has("metadata") && d["metadata"].get_type() == Variant::DICTIONARY) {
		parse_sorted_kv_dict(Dictionary(d["metadata"]), node.metadata);
	}
	if (d.has("properties") && d["properties"].get_type() == Variant::DICTIONARY) {
		parse_sorted_kv_dict(Dictionary(d["properties"]), node.properties);
	}
	return node;
}

void parse_ext_resources(const Array &p_arr, std::vector<WorldspaceExtResource> &r_out) {
	r_out.reserve(static_cast<size_t>(p_arr.size()));
	for (int i = 0; i < p_arr.size(); i++) {
		if (p_arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = p_arr[i];
		WorldspaceExtResource ext;
		ext.type = to_std_utf8(String(d.get("type", "Resource")));
		ext.path = to_std_utf8(String(d.get("path", "")));
		ext.id = to_std_utf8(String(d.get("id", "")));
		if (!ext.path.empty()) {
			r_out.push_back(std::move(ext));
		}
	}
}

void parse_sub_resources(const Array &p_arr, std::vector<WorldspaceSubResource> &r_out) {
	r_out.reserve(static_cast<size_t>(p_arr.size()));
	for (int i = 0; i < p_arr.size(); i++) {
		WorldspaceSubResource sr;
		if (p_arr[i].get_type() == Variant::STRING || p_arr[i].get_type() == Variant::STRING_NAME) {
			sr.raw_block = to_std_utf8(String(p_arr[i]));
			if (!sr.raw_block.empty()) {
				r_out.push_back(std::move(sr));
			}
			continue;
		}
		if (p_arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = p_arr[i];
		sr.raw_block = to_std_utf8(String(d.get("raw_block", "")));
		sr.type = to_std_utf8(String(d.get("type", "Resource")));
		sr.id = to_std_utf8(String(d.get("id", "")));
		sr.raw_body = to_std_utf8(String(d.get("raw_body", "")));
		if (d.has("properties") && d["properties"].get_type() == Variant::DICTIONARY) {
			parse_sorted_kv_dict(Dictionary(d["properties"]), sr.properties);
		}
		r_out.push_back(std::move(sr));
	}
}

void parse_layers(const Array &p_arr, std::vector<WorldspaceLayerSpec> &r_out) {
	r_out.reserve(static_cast<size_t>(p_arr.size()));
	for (int i = 0; i < p_arr.size(); i++) {
		if (p_arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = p_arr[i];
		WorldspaceLayerSpec l;
		l.key = to_std_utf8(String(d.get("key", d.get("form_key", ""))));
		l.editor_id = to_std_utf8(String(d.get("editor_id", "")));
		l.parent = to_std_utf8(String(d.get("parent", "")));
		if (!l.key.empty()) {
			r_out.push_back(std::move(l));
		}
	}
}

void parse_node_array(const Array &p_arr, std::vector<WorldspaceNodeSpec> &r_out) {
	r_out.reserve(static_cast<size_t>(p_arr.size()));
	for (int i = 0; i < p_arr.size(); i++) {
		r_out.push_back(parse_node_spec(p_arr[i]));
	}
}

bool is_safe_stem(const std::string &p_stem) {
	if (p_stem.empty()) {
		return false;
	}
	if (p_stem.find("..") != std::string::npos) {
		return false;
	}
	for (char c : p_stem) {
		if (c == '/' || c == '\\' || c == '\0') {
			return false;
		}
	}
	return true;
}

void parse_cell_optional_blocks(const Dictionary &p_dict, WorldspaceCellSpec &r_cell) {
	if (p_dict.has("layers") && p_dict["layers"].get_type() == Variant::ARRAY) {
		parse_layers(Array(p_dict["layers"]), r_cell.layers);
	}
	if (p_dict.has("refs") && p_dict["refs"].get_type() == Variant::ARRAY) {
		parse_node_array(Array(p_dict["refs"]), r_cell.refs);
	}
	if (p_dict.has("nodes") && p_dict["nodes"].get_type() == Variant::ARRAY) {
		parse_node_array(Array(p_dict["nodes"]), r_cell.nodes);
	}
	if (p_dict.has("terrain") && p_dict["terrain"].get_type() != Variant::NIL) {
		r_cell.has_terrain = true;
		r_cell.terrain = parse_node_spec(p_dict["terrain"]);
	}
	if (p_dict.has("pocket_probes") && p_dict["pocket_probes"].get_type() == Variant::ARRAY) {
		parse_node_array(Array(p_dict["pocket_probes"]), r_cell.pocket_probes);
	}
	if (p_dict.has("occluder") && p_dict["occluder"].get_type() != Variant::NIL) {
		r_cell.has_occluder = true;
		r_cell.occluder = parse_node_spec(p_dict["occluder"]);
	}
	if (p_dict.has("extra_sections")) {
		parse_string_list(p_dict["extra_sections"], r_cell.extra_sections);
	}
}

WorldspaceCellSpec parse_cell_spec(const Variant &p_val, int p_index) {
	WorldspaceCellSpec cell;
	if (p_val.get_type() != Variant::DICTIONARY) {
		cell.stem = "cell_" + std::to_string(p_index);
		cell.valid = false;
		cell.parse_error = "cell entry is not a Dictionary";
		return cell;
	}
	const Dictionary d = p_val;
	cell.stem = to_std_utf8(String(d.get("stem", "")).strip_edges());
	if (!is_safe_stem(cell.stem)) {
		cell.valid = false;
		cell.parse_error = cell.stem.empty() ? "missing cell stem" : "invalid cell stem (path separator or '..' not allowed)";
		return cell;
	}

	const String root_name = String(d.get("root_name", "Cell")).strip_edges();
	cell.root_name = root_name.is_empty() ? "Cell" : to_std_utf8(root_name);
	const String root_type = String(d.get("root_type", "Node3D")).strip_edges();
	cell.root_type = root_type.is_empty() ? "Node3D" : to_std_utf8(root_type);
	cell.root_raw_lines = to_std_utf8(String(d.get("root_raw_lines", "")));

	if (d.has("root_metadata") && d["root_metadata"].get_type() == Variant::DICTIONARY) {
		parse_sorted_kv_dict(Dictionary(d["root_metadata"]), cell.root_metadata);
	}
	if (d.has("root_properties") && d["root_properties"].get_type() == Variant::DICTIONARY) {
		parse_sorted_kv_dict(Dictionary(d["root_properties"]), cell.root_properties);
	}
	if (d.has("ext_resources") && d["ext_resources"].get_type() == Variant::ARRAY) {
		parse_ext_resources(Array(d["ext_resources"]), cell.ext_resources);
	}
	if (d.has("sub_resources") && d["sub_resources"].get_type() == Variant::ARRAY) {
		parse_sub_resources(Array(d["sub_resources"]), cell.sub_resources);
	}
	parse_cell_optional_blocks(d, cell);

	const String marker_path = String(d.get("failure_marker_path", "")).strip_edges();
	if (!marker_path.is_empty()) {
		cell.failure_marker_path = globalize_to_utf8(marker_path);
	}
	cell.failure_marker_text = to_std_utf8(String(d.get("failure_marker_text", "")));
	return cell;
}

// --- Pure OS file I/O helpers (safe on worker threads, zero Godot API calls) ---

#ifdef WINDOWS_ENABLED

std::wstring utf8_to_wide(const std::string &p_utf8) {
	if (p_utf8.empty()) {
		return std::wstring();
	}
	const int needed = MultiByteToWideChar(CP_UTF8, 0, p_utf8.data(), static_cast<int>(p_utf8.size()), nullptr, 0);
	if (needed <= 0) {
		return std::wstring();
	}
	std::wstring out(static_cast<size_t>(needed), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, p_utf8.data(), static_cast<int>(p_utf8.size()), out.data(), needed);
	return out;
}

bool file_exists_non_empty(const std::string &p_path) {
	WIN32_FILE_ATTRIBUTE_DATA fad;
	const std::wstring wide = utf8_to_wide(p_path);
	if (!GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &fad)) {
		return false;
	}
	if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
		return false;
	}
	const uint64_t size = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | static_cast<uint64_t>(fad.nFileSizeLow);
	return size > 0;
}

bool write_bytes_to_file(const std::string &p_path, const char *p_data, size_t p_len, std::string &r_error) {
	const std::wstring wide = utf8_to_wide(p_path);
	HANDLE h = CreateFileW(wide.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		r_error = "CreateFileW failed for '" + p_path + "' (winerr=" + std::to_string(GetLastError()) + ")";
		return false;
	}
	size_t written_total = 0;
	while (written_total < p_len) {
		const DWORD chunk = static_cast<DWORD>(std::min<size_t>(p_len - written_total, 1u << 20));
		DWORD written = 0;
		if (!WriteFile(h, p_data + written_total, chunk, &written, nullptr) || written == 0) {
			const DWORD err = GetLastError();
			CloseHandle(h);
			r_error = "WriteFile failed for '" + p_path + "' (winerr=" + std::to_string(err) + ")";
			return false;
		}
		written_total += written;
	}
	CloseHandle(h);
	return true;
}

void remove_file_quiet(const std::string &p_path) {
	const std::wstring wide = utf8_to_wide(p_path);
	DeleteFileW(wide.c_str());
}

bool atomic_replace_os(
		const std::string &p_tmp,
		const std::string &p_dst,
		bool p_overwrite,
		bool &r_skipped,
		std::string &r_error) {
	r_skipped = false;
	const std::wstring wtmp = utf8_to_wide(p_tmp);
	const std::wstring wdst = utf8_to_wide(p_dst);
	const DWORD flags = MOVEFILE_WRITE_THROUGH | (p_overwrite ? MOVEFILE_REPLACE_EXISTING : 0);
	if (!MoveFileExW(wtmp.c_str(), wdst.c_str(), flags)) {
		const DWORD err = GetLastError();
		if (!p_overwrite && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)) {
			if (file_exists_non_empty(p_dst)) {
				r_skipped = true;
				return true;
			}
			// Existing destination is 0-byte; replace it atomically.
			if (MoveFileExW(wtmp.c_str(), wdst.c_str(), MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING)) {
				return true;
			}
		}
		r_error = "MoveFileExW failed '" + p_tmp + "' -> '" + p_dst + "' (winerr=" + std::to_string(GetLastError()) + ")";
		return false;
	}
	return true;
}

#else

bool file_exists_non_empty(const std::string &p_path) {
	struct stat st;
	if (::stat(p_path.c_str(), &st) != 0) {
		return false;
	}
	return S_ISREG(st.st_mode) && st.st_size > 0;
}

bool write_bytes_to_file(const std::string &p_path, const char *p_data, size_t p_len, std::string &r_error) {
	const int fd = ::open(p_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		r_error = "open failed for '" + p_path + "' (errno=" + std::to_string(errno) + ")";
		return false;
	}
	size_t written_total = 0;
	while (written_total < p_len) {
		const ssize_t n = ::write(fd, p_data + written_total, p_len - written_total);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			const int err = errno;
			::close(fd);
			r_error = "write failed for '" + p_path + "' (errno=" + std::to_string(err) + ")";
			return false;
		}
		written_total += static_cast<size_t>(n);
	}
	if (::close(fd) != 0) {
		r_error = "close failed for '" + p_path + "' (errno=" + std::to_string(errno) + ")";
		return false;
	}
	return true;
}

void remove_file_quiet(const std::string &p_path) {
	::unlink(p_path.c_str());
}

bool atomic_replace_os(
		const std::string &p_tmp,
		const std::string &p_dst,
		bool p_overwrite,
		bool &r_skipped,
		std::string &r_error) {
	r_skipped = false;
	if (p_overwrite) {
		if (::rename(p_tmp.c_str(), p_dst.c_str()) != 0) {
			r_error = "rename failed '" + p_tmp + "' -> '" + p_dst + "' (errno=" + std::to_string(errno) + ")";
			return false;
		}
		return true;
	}
	if (::link(p_tmp.c_str(), p_dst.c_str()) != 0) {
		const int err = errno;
		if (err == EEXIST) {
			if (file_exists_non_empty(p_dst)) {
				r_skipped = true;
				return true;
			}
			if (::rename(p_tmp.c_str(), p_dst.c_str()) == 0) {
				return true;
			}
		}
		r_error = "link failed '" + p_tmp + "' -> '" + p_dst + "' (errno=" + std::to_string(errno) + ")";
		return false;
	}
	::unlink(p_tmp.c_str());
	return true;
}

#endif

std::string join_path_utf8(const std::string &p_dir, const std::string &p_file) {
	if (p_dir.empty()) {
		return p_file;
	}
	const char last = p_dir.back();
	if (last == '/' || last == '\\') {
		return p_dir + p_file;
	}
	return p_dir + "/" + p_file;
}

void process_single_cell_job(
		const WorldspaceCellSpec &p_job,
		const std::string &p_out_dir,
		bool p_overwrite,
		int64_t p_pid,
		WorldspaceBatchCounters &r_counters) {
	if (!p_job.valid) {
		r_counters.failed.fetch_add(1, std::memory_order_relaxed);
		r_counters.add_error(p_job.stem, p_job.parse_error);
		return;
	}

	const std::string dst_path = join_path_utf8(p_out_dir, p_job.stem + ".tscn");
	if (!p_overwrite && file_exists_non_empty(dst_path)) {
		r_counters.skipped.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	std::string tscn_text;
	std::string emit_err;
	if (!emit_worldspace_cell_tscn(p_job, tscn_text, emit_err)) {
		r_counters.failed.fetch_add(1, std::memory_order_relaxed);
		r_counters.add_error(p_job.stem, emit_err);
		return;
	}

	const size_t tid_hash = std::hash<std::thread::id>{}(std::this_thread::get_id());
	const uint64_t seq = g_ws_atomic_seq.fetch_add(1, std::memory_order_relaxed);
	const std::string tmp_path = dst_path + ".tmp." + std::to_string(p_pid) + "." + std::to_string(tid_hash) + "." + std::to_string(seq);

	std::string io_err;
	if (!write_bytes_to_file(tmp_path, tscn_text.data(), tscn_text.size(), io_err)) {
		remove_file_quiet(tmp_path);
		r_counters.failed.fetch_add(1, std::memory_order_relaxed);
		r_counters.add_error(p_job.stem, io_err);
		return;
	}

	if (!p_job.failure_marker_path.empty() && !p_job.failure_marker_text.empty()) {
		std::string marker_err;
		write_bytes_to_file(p_job.failure_marker_path, p_job.failure_marker_text.data(), p_job.failure_marker_text.size(), marker_err);
	}

	bool skipped_existing = false;
	if (!atomic_replace_os(tmp_path, dst_path, p_overwrite, skipped_existing, io_err)) {
		remove_file_quiet(tmp_path);
		r_counters.failed.fetch_add(1, std::memory_order_relaxed);
		r_counters.add_error(p_job.stem, io_err);
		return;
	}
	if (skipped_existing) {
		remove_file_quiet(tmp_path);
		r_counters.skipped.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	if (!p_job.failure_marker_path.empty() && p_job.failure_marker_text.empty()) {
		remove_file_quiet(p_job.failure_marker_path);
	}

	r_counters.compiled.fetch_add(1, std::memory_order_relaxed);
	r_counters.add_compiled(p_job.stem);
}

Dictionary make_empty_result(int p_threads_used, int64_t p_elapsed_ms) {
	Dictionary out;
	out["compiled"] = 0;
	out["skipped"] = 0;
	out["failed"] = 0;
	out["threads_used"] = p_threads_used;
	out["elapsed_ms"] = p_elapsed_ms;
	out["compiled_stems"] = PackedStringArray();
	out["errors"] = Array();
	return out;
}

Dictionary build_batch_result(const WorldspaceBatchCounters &p_counters, int p_threads_used, int64_t p_elapsed_ms) {
	Dictionary out;
	out["compiled"] = p_counters.compiled.load(std::memory_order_relaxed);
	out["skipped"] = p_counters.skipped.load(std::memory_order_relaxed);
	out["failed"] = p_counters.failed.load(std::memory_order_relaxed);
	out["threads_used"] = p_threads_used;
	out["elapsed_ms"] = p_elapsed_ms;

	PackedStringArray stems;
	stems.resize(static_cast<int64_t>(p_counters.compiled_stems.size()));
	for (size_t i = 0; i < p_counters.compiled_stems.size(); i++) {
		stems.write[static_cast<int64_t>(i)] = String::utf8(p_counters.compiled_stems[i].c_str(), static_cast<int>(p_counters.compiled_stems[i].size()));
	}
	out["compiled_stems"] = stems;

	Array errs;
	errs.resize(static_cast<int64_t>(p_counters.errors.size()));
	for (size_t i = 0; i < p_counters.errors.size(); i++) {
		Dictionary ed;
		ed["stem"] = String::utf8(p_counters.errors[i].first.c_str(), static_cast<int>(p_counters.errors[i].first.size()));
		ed["error"] = String::utf8(p_counters.errors[i].second.c_str(), static_cast<int>(p_counters.errors[i].second.size()));
		errs[static_cast<int>(i)] = ed;
	}
	out["errors"] = errs;
	return out;
}

uint64_t now_ticks_msec() {
	return Time::get_singleton() ? Time::get_singleton()->get_ticks_msec() : 0;
}

Dictionary make_batch_error_result(int p_failed_count, const std::string &p_error, uint64_t p_start_ms) {
	WorldspaceBatchCounters counters;
	counters.failed.store(p_failed_count, std::memory_order_relaxed);
	counters.add_error("", p_error);
	return build_batch_result(counters, 0, static_cast<int64_t>(now_ticks_msec() - p_start_ms));
}

size_t run_worldspace_cell_jobs(
		const std::vector<WorldspaceCellSpec> &p_jobs,
		const std::string &p_out_dir,
		bool p_overwrite,
		int64_t p_pid,
		size_t p_worker_count,
		WorldspaceBatchCounters &r_counters) {
	if (p_worker_count <= 1u) {
		for (const WorldspaceCellSpec &job : p_jobs) {
			process_single_cell_job(job, p_out_dir, p_overwrite, p_pid, r_counters);
		}
		return 1u;
	}
	std::atomic<size_t> next_index{ 0 };
	auto drain_jobs = [&]() {
		while (true) {
			const size_t idx = next_index.fetch_add(1, std::memory_order_relaxed);
			if (idx >= p_jobs.size()) {
				break;
			}
			process_single_cell_job(p_jobs[idx], p_out_dir, p_overwrite, p_pid, r_counters);
		}
	};
	std::vector<std::thread> workers;
	workers.reserve(p_worker_count - 1u);
	for (size_t t = 1u; t < p_worker_count; t++) {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
		try {
			workers.emplace_back(drain_jobs);
		} catch (const std::exception &) {
			break;
		}
#else
		workers.emplace_back(drain_jobs);
#endif
	}
	// Calling thread participates as a worker so all jobs still complete if spawning extra threads fails.
	drain_jobs();
	for (std::thread &w : workers) {
		if (w.joinable()) {
			w.join();
		}
	}
	return workers.size() + 1u;
}

} // namespace

Dictionary execute_worldspace_cells_batch(const Dictionary &p_spec) {
	const uint64_t start_ms = now_ticks_msec();

	const Array cells_arr = (p_spec.has("cells") && p_spec["cells"].get_type() == Variant::ARRAY)
			? Array(p_spec["cells"])
			: Array();
	if (cells_arr.is_empty()) {
		return make_empty_result(0, 0);
	}

	const String raw_out_dir = String(p_spec.get("out_dir", "")).strip_edges();
	const String resolved_out_dir = ProjectSettings::get_singleton()
			? ProjectSettings::get_singleton()->globalize_path(raw_out_dir)
			: raw_out_dir;
	if (resolved_out_dir.is_empty()) {
		return make_batch_error_result(cells_arr.size(), "out_dir is empty", start_ms);
	}

	const Error mk_err = DirAccess::make_dir_recursive_absolute(resolved_out_dir);
	if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
		const std::string err_msg = "failed to create out_dir '" + to_std_utf8(resolved_out_dir) +
				"' (err=" + std::to_string(static_cast<int>(mk_err)) + ")";
		return make_batch_error_result(cells_arr.size(), err_msg, start_ms);
	}

	const std::string out_dir_utf8 = to_std_utf8(resolved_out_dir);
	const bool overwrite = bool(p_spec.get("overwrite", true));
	const int64_t pid = OS::get_singleton() ? static_cast<int64_t>(OS::get_singleton()->get_process_id()) : 0;

	// Pre-parse all Godot Variants into pure C++ structs on the calling thread.
	std::vector<WorldspaceCellSpec> jobs;
	jobs.reserve(static_cast<size_t>(cells_arr.size()));
	for (int i = 0; i < cells_arr.size(); i++) {
		jobs.push_back(parse_cell_spec(cells_arr[i], i));
	}

	const int hw = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
	const int requested = p_spec.has("threads") && int(p_spec["threads"]) > 0 ? int(p_spec["threads"]) : hw;
	const int clamped = std::clamp(requested, MIN_WORKER_THREADS, MAX_WORKER_THREADS);
	const size_t worker_count = std::max<size_t>(1u, std::min<size_t>(static_cast<size_t>(clamped), jobs.size()));

	WorldspaceBatchCounters counters;
	const size_t threads_used = run_worldspace_cell_jobs(jobs, out_dir_utf8, overwrite, pid, worker_count, counters);

	return build_batch_result(counters, static_cast<int>(threads_used), static_cast<int64_t>(now_ticks_msec() - start_ms));
}

} // namespace GardenBaker
