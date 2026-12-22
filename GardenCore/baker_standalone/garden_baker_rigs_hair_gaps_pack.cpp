/**************************************************************************/
/*  garden_baker_rigs_hair_gaps_pack.cpp                                  */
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

#include "garden_baker_rigs_hair_gaps.h"
#include "garden_baker_rigs_hair_gaps_pack.h"

#include "GardenCore/gpak/gpak_writer.h"
#include "baker_npc_rig_scene.h"
#include "garden_baker_json.h"
#include "garden_baker_rigs_hair_json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

namespace GardenBakerGaps {

namespace {

FILE *open_read_binary(const String &p_path) {
#ifdef _WIN32
	const Char16String u16 = p_path.utf16();
	return ::_wfopen(reinterpret_cast<const wchar_t *>(u16.get_data()), L"rb");
#else
	const CharString u8 = p_path.utf8();
	return std::fopen(u8.get_data(), "rb");
#endif
}

bool read_file_bytes(const String &p_path, std::vector<uint8_t> &r_out, std::string &r_err) {
	FILE *fp = open_read_binary(p_path);
	if (fp == nullptr) {
		r_err = "Failed to open input file: " + p_path.std_string();
		return false;
	}
	r_out.clear();
	uint8_t buf[16384];
	while (true) {
		const size_t n = std::fread(buf, 1, sizeof(buf), fp);
		if (n > 0) {
			r_out.insert(r_out.end(), buf, buf + n);
		}
		if (n < sizeof(buf)) {
			break;
		}
	}
	const bool failed = std::ferror(fp) != 0;
	std::fclose(fp);
	if (failed) {
		r_err = "Failed reading input file: " + p_path.std_string();
	}
	return !failed;
}

std::string format_color_line(const char *p_key, const Color &p_c) {
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << "metadata/" << p_key << " = Color(" << p_c.r << ", " << p_c.g << ", " << p_c.b << ", " << p_c.a << ")\n";
	return oss.str();
}

void split_lines_preserve(const std::string &p_text, std::vector<std::string> &r_lines) {
	r_lines.clear();
	size_t pos = 0;
	while (pos < p_text.size()) {
		const size_t nl = p_text.find('\n', pos);
		if (nl == std::string::npos) {
			r_lines.push_back(p_text.substr(pos));
			break;
		}
		r_lines.push_back(p_text.substr(pos, nl - pos + 1));
		pos = nl + 1;
	}
}

bool find_first_node_bounds(const std::vector<std::string> &p_lines, size_t &r_start, size_t &r_end) {
	r_start = p_lines.size();
	r_end = p_lines.size();
	for (size_t i = 0; i < p_lines.size(); i++) {
		if (r_start == p_lines.size() && p_lines[i].rfind("[node ", 0) == 0) {
			r_start = i + 1;
			continue;
		}
		if (r_start < p_lines.size() && !p_lines[i].empty() && p_lines[i][0] == '[') {
			r_end = i;
			return true;
		}
	}
	return r_start < p_lines.size();
}

bool is_tint_meta_line(const std::string &p_line, bool p_drop_skin, bool p_drop_hair) {
	if (p_drop_skin && p_line.rfind("metadata/skin_tint =", 0) == 0) {
		return true;
	}
	return p_drop_hair && p_line.rfind("metadata/hair_tint =", 0) == 0;
}

std::string splice_tints_into_lines(const std::vector<std::string> &p_lines, size_t p_start, size_t p_end, const std::string &p_insert) {
	std::string out;
	bool inserted = false;
	for (size_t i = 0; i < p_lines.size(); i++) {
		if (!inserted && i == p_end) {
			out.append(p_insert);
			inserted = true;
		}
		if (i < p_start || i >= p_end) {
			out.append(p_lines[i]);
			continue;
		}
		if (!is_tint_meta_line(p_lines[i], p_insert.find("skin_tint") != std::string::npos, p_insert.find("hair_tint") != std::string::npos)) {
			out.append(p_lines[i]);
		}
	}
	if (!inserted) {
		if (!out.empty() && out.back() != '\n') {
			out.push_back('\n');
		}
		out.append(p_insert);
	}
	return out;
}

bool load_entry_bytes(const Dictionary &p_entry, std::vector<uint8_t> &r_bytes, std::string &r_err) {
	std::string raw;
	if (p_entry.has("tscn_text")) {
		raw = String(p_entry["tscn_text"]).std_string();
	} else if (p_entry.has("source_path")) {
		if (!read_file_bytes(String(p_entry["source_path"]), r_bytes, r_err)) {
			return false;
		}
		if (!p_entry.has("skin_tint") && !p_entry.has("hair_tint")) {
			return true;
		}
		raw.assign(r_bytes.begin(), r_bytes.end());
	} else {
		r_err = "Entry requires tscn_text or source_path";
		return false;
	}
	bool ok = true;
	const std::string patched = inject_root_tints_tscn(raw, p_entry, ok, r_err);
	if (!ok) {
		return false;
	}
	r_bytes.assign(patched.begin(), patched.end());
	return true;
}

bool pack_one_gpak_entry(GpakWriter &r_writer, const Variant &p_raw, std::string &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "entries elements must be JSON objects";
		return false;
	}
	const Dictionary entry = p_raw;
	const String vpath = String(entry.get("virtual_path", "")).strip_edges();
	if (vpath.is_empty()) {
		r_err = "GPAK entry requires virtual_path";
		return false;
	}
	std::vector<uint8_t> bytes;
	if (!load_entry_bytes(entry, bytes, r_err)) {
		return false;
	}
	PackedByteArray pba;
	pba.resize(static_cast<int64_t>(bytes.size()));
	if (!bytes.empty()) {
		std::memcpy(pba.ptrw(), bytes.data(), bytes.size());
	}
	const bool compress = bool(entry.get("compress", true));
	const auto mode = compress ? GpakWriter::COMPRESSION_ZSTD : GpakWriter::COMPRESSION_RAW;
	const Error err = r_writer.add_bytes(vpath, pba, mode);
	if (err != OK) {
		r_err = "Failed adding GPAK entry " + vpath.std_string();
		return false;
	}
	return true;
}

bool write_rig_stamp_entry(GpakWriter &r_writer, const Dictionary &p_root, std::string &r_err) {
	if (!p_root.has("rig_stamp")) {
		return true;
	}
	const CharString u8 = String(p_root["rig_stamp"]).utf8();
	String vpath = String(p_root.get("rig_stamp_path", ".rig_stamp")).strip_edges();
	PackedByteArray pba;
	pba.resize(u8.length());
	if (u8.length() > 0) {
		std::memcpy(pba.ptrw(), u8.get_data(), static_cast<size_t>(u8.length()));
	}
	if (r_writer.add_bytes(vpath.is_empty() ? String(".rig_stamp") : vpath, pba, GpakWriter::COMPRESSION_ZSTD) != OK) {
		r_err = "Failed adding .rig_stamp metadata to GPAK";
		return false;
	}
	return true;
}

bool write_sidecar_rig_stamp(const Dictionary &p_root, std::string &r_err) {
	const String sidecar = p_root.has("rig_stamp") ? String(p_root.get("sidecar_stamp_path", "")).strip_edges() : String();
	if (sidecar.is_empty()) {
		return true;
	}
	bool skipped = false;
	String werr;
	if (!GardenBaker::write_npc_rig_file_atomic(sidecar, String(p_root["rig_stamp"]), true, skipped, werr)) {
		r_err = werr.std_string();
		return false;
	}
	return true;
}

} // namespace

bool write_json_out(char **r_out, const std::string &p_json) {
	if (r_out == nullptr) {
		return true;
	}
	char *buf = static_cast<char *>(std::malloc(p_json.size() + 1));
	if (buf != nullptr) {
		if (!p_json.empty()) {
			std::memcpy(buf, p_json.data(), p_json.size());
		}
		buf[p_json.size()] = '\0';
	}
	*r_out = buf;
	return buf != nullptr;
}

void write_gap_error(char **r_out, const char *p_msg) noexcept {
	if (r_out == nullptr) {
		return;
	}
	*r_out = nullptr;
	try {
		write_json_out(r_out, GardenBakerCApi::make_error_json(p_msg != nullptr ? p_msg : "Unhandled exception"));
	} catch (...) {
		*r_out = nullptr;
	}
}

void append_b64_field(std::string &r_out, const char *p_key, const void *p_ptr, size_t p_bytes) {
	r_out.push_back(','); GardenBakerCApi::append_json_string(r_out, p_key); r_out.push_back(':');
	GardenBakerCApi::append_json_string(r_out, GardenBakerCApi::base64_encode(static_cast<const uint8_t *>(p_ptr), p_bytes));
}
void append_i64_field(std::string &r_out, const char *p_key, int64_t p_val) {
	r_out.push_back(','); GardenBakerCApi::append_json_string(r_out, p_key); r_out.push_back(':');
	r_out.append(std::to_string(p_val));
}
void append_f64_field(std::string &r_out, const char *p_key, double p_val) {
	r_out.push_back(','); GardenBakerCApi::append_json_string(r_out, p_key); r_out.push_back(':');
	GardenBakerCApi::append_variant_json(r_out, p_val);
}
void append_bool_field(std::string &r_out, const char *p_key, bool p_val) {
	r_out.push_back(','); GardenBakerCApi::append_json_string(r_out, p_key);
	r_out.append(p_val ? ":true" : ":false");
}

bool read_f64_array(const Variant &p_val, int64_t p_stride, PackedFloat64Array &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "Expected a JSON array of numbers";
		return false;
	}
	const Array src = p_val;
	if (p_stride > 0 && src.size() % p_stride != 0) {
		r_err = "Numeric array length is not aligned to expected stride";
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (!GardenBakerCApi::is_json_num(src[i]) || !std::isfinite(double(src[i]))) {
			r_err = "Numeric array elements must be finite numbers";
			return false;
		}
		r_out.push_back(double(src[i]));
	}
	return true;
}

bool copy_dict_f64(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedFloat64Array arr;
	if (!read_f64_array(p_src[p_key], 1, arr, r_err)) {
		r_err = std::string(p_key) + ": " + r_err;
		return false;
	}
	r_dst[p_key] = arr;
	return true;
}

bool read_opt_color4(const Dictionary &p_src, const char *p_key, bool &r_present, Color &r_out) {
	r_present = false;
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedFloat32Array f;
	std::string err;
	if (!GardenBakerCApi::read_f32_array(p_src[p_key], 1, f, { p_key, &err }) || (f.size() != 3 && f.size() != 4)) {
		return false;
	}
	r_present = true;
	r_out = Color(f[0], f[1], f[2], f.size() == 4 ? f[3] : 1.0f);
	return true;
}

std::string inject_root_tints_tscn(const std::string &p_tscn, const Dictionary &p_spec, bool &r_ok, std::string &r_err) {
	bool has_skin = false;
	bool has_hair = false;
	Color skin_c;
	Color hair_c;
	if (!read_opt_color4(p_spec, "skin_tint", has_skin, skin_c) || !read_opt_color4(p_spec, "hair_tint", has_hair, hair_c)) {
		r_ok = false;
		r_err = "skin_tint/hair_tint must be arrays of 3 or 4 finite numbers";
		return std::string();
	}
	if (!has_skin && !has_hair) {
		r_ok = true;
		return p_tscn;
	}
	std::vector<std::string> lines;
	split_lines_preserve(p_tscn, lines);
	size_t nstart = 0;
	size_t nend = 0;
	if (!find_first_node_bounds(lines, nstart, nend)) {
		r_ok = false;
		r_err = "No [node ...] section found in .tscn text";
		return std::string();
	}
	std::string insert;
	if (has_skin) {
		insert.append(format_color_line("skin_tint", skin_c));
	}
	if (has_hair) {
		insert.append(format_color_line("hair_tint", hair_c));
	}
	r_ok = true;
	return splice_tints_into_lines(lines, nstart, nend, insert);
}

bool load_tint_source(const Dictionary &p_spec, std::string &r_raw, std::string &r_err) {
	if (p_spec.has("tscn_text")) {
		r_raw = String(p_spec["tscn_text"]).std_string();
		return true;
	}
	const String in_path = String(p_spec.get("tscn_path", "")).strip_edges();
	if (in_path.is_empty()) {
		r_err = "Requires tscn_text or tscn_path";
		return false;
	}
	std::vector<uint8_t> bytes;
	if (!read_file_bytes(in_path, bytes, r_err)) {
		return false;
	}
	r_raw.assign(bytes.begin(), bytes.end());
	return true;
}

int32_t fail_json(char **r_out, int32_t p_code, const std::string &p_msg) {
	write_json_out(r_out, GardenBakerCApi::make_error_json(p_msg));
	return p_code;
}

template <typename Fn>
int32_t run_pack_guarded(char **r_out, const char *p_label, Fn &&p_fn) {
	if (r_out != nullptr) {
		*r_out = nullptr;
	}
	try {
		return p_fn();
	} catch (const std::exception &e) {
		write_gap_error(r_out, e.what());
		return 1;
	} catch (...) {
		write_gap_error(r_out, p_label);
		return 1;
	}
}

int32_t run_inject_tints(const char *p_request_json, char **r_result_json) {
	Variant root;
	std::string err;
	if (!GardenBakerCApi::parse_json_value(p_request_json, root, err) || root.get_type() != Variant::DICTIONARY) {
		return fail_json(r_result_json, static_cast<int32_t>(ERR_INVALID_PARAMETER), err.empty() ? "Expected JSON object" : err);
	}
	const Dictionary spec = root;
	std::string raw;
	if (!load_tint_source(spec, raw, err)) {
		return fail_json(r_result_json, static_cast<int32_t>(ERR_INVALID_PARAMETER), err);
	}
	bool ok = true;
	const std::string patched = inject_root_tints_tscn(raw, spec, ok, err);
	if (!ok) {
		return fail_json(r_result_json, static_cast<int32_t>(ERR_INVALID_PARAMETER), err);
	}
	const String in_path = String(spec.get("tscn_path", "")).strip_edges();
	const String out_path = String(spec.get("output_path", in_path)).strip_edges();
	if (!out_path.is_empty()) {
		bool skipped = false;
		String werr;
		const String txt = String::utf8(patched.c_str(), static_cast<int>(patched.size()));
		if (!GardenBaker::write_npc_rig_file_atomic(out_path, txt, true, skipped, werr)) {
			return fail_json(r_result_json, 1, werr.std_string());
		}
	}
	std::string out = "{\"ok\":true,\"tscn_text\":";
	GardenBakerCApi::append_json_string(out, patched);
	out.push_back('}');
	return write_json_out(r_result_json, out) ? 0 : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

int32_t run_pack_rig_gpak(const char *p_request_json, char **r_result_json) {
	Variant root_v;
	std::string err;
	if (!GardenBakerCApi::parse_json_value(p_request_json, root_v, err) || root_v.get_type() != Variant::DICTIONARY) {
		return fail_json(r_result_json, static_cast<int32_t>(ERR_INVALID_PARAMETER), err.empty() ? "Expected JSON object" : err);
	}
	const Dictionary root = root_v;
	const String out_gpak = String(root.get("output_gpak_path", "")).strip_edges();
	if (out_gpak.is_empty() || !root.has("entries") || root["entries"].get_type() != Variant::ARRAY) {
		return fail_json(r_result_json, static_cast<int32_t>(ERR_INVALID_PARAMETER), "Requires output_gpak_path and entries array");
	}
	Ref<GpakWriter> writer;
	writer.instantiate();
	if (writer->open(out_gpak, 0, String(root.get("mount_prefix", "")), bool(root.get("is_delta", false)), int(root.get("zstd_level", 3))) != OK) {
		return fail_json(r_result_json, 1, "Failed opening GpakWriter");
	}
	const Array entries = root["entries"];
	for (int64_t i = 0; i < entries.size(); i++) {
		if (!pack_one_gpak_entry(*writer, entries[i], err)) {
			writer->abort();
			return fail_json(r_result_json, 1, err);
		}
	}
	if (!write_rig_stamp_entry(*writer, root, err) || writer->finish() != OK) {
		writer->abort();
		return fail_json(r_result_json, 1, err.empty() ? "GpakWriter finish failed" : err);
	}
	if (!write_sidecar_rig_stamp(root, err)) {
		return fail_json(r_result_json, 1, err);
	}
	std::string out = "{\"ok\":true,\"written_chunks\":";
	GardenBakerCApi::append_variant_json(out, writer->get_written_chunks());
	append_i64_field(out, "entry_count", static_cast<int64_t>(writer->get_entry_count()));
	append_bool_field(out, "has_rig_stamp", root.has("rig_stamp"));
	out.push_back('}');
	return write_json_out(r_result_json, out) ? 0 : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

} // namespace GardenBakerGaps

extern "C" {

int32_t garden_baker_inject_rig_tints_tscn_v1(const char *p_req, char **r_out) {
	return GardenBakerGaps::run_pack_guarded(r_out, "Unhandled exception in garden_baker_inject_rig_tints_tscn_v1", [&]() { return GardenBakerGaps::run_inject_tints(p_req, r_out); });
}

int32_t garden_baker_pack_rig_gpak_v1(const char *p_req, char **r_out) {
	return GardenBakerGaps::run_pack_guarded(r_out, "Unhandled exception in garden_baker_pack_rig_gpak_v1", [&]() { return GardenBakerGaps::run_pack_rig_gpak(p_req, r_out); });
}

} // extern "C"
