/**************************************************************************/
/*  baker_anim_gpak.cpp                                                   */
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

#include "baker_anim_gpak.h"

#include "baker_gpak_writer.h"
#include "baker_rsrc_writer.h"

#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

namespace GardenBaker {

namespace {

constexpr int ANIM_META_MAX_DEPTH = 16;
constexpr int64_t ANIM_POS_TRACK_STRIDE = 5;
constexpr int64_t ANIM_ROT_TRACK_STRIDE = 6;
constexpr int64_t ANIM_SCALE_TRACK_STRIDE = 5;
constexpr int ANIM_INTERP_LINEAR = 1;
constexpr int ANIM_LOOP_MAX = 2;

struct AnimClipSpec {
	float length = -1.0f;
	int64_t key_count = 0;
	int loop_mode = 0;
	PackedStringArray track_paths;
	PackedVector3Array translations;
	PackedVector4Array rotations;
	PackedVector3Array scales;
	Dictionary meta;
};

struct AnimBatchItem {
	String path;
	bool compress = true;
	bool is_clip = false;
	bool compress_resource = false;
	PackedByteArray raw_bytes;
	AnimClipSpec clip;
};

struct AnimCompiledItem {
	PackedByteArray bytes;
	Error status = OK;
	String error;
};

struct AnimBatchCounts {
	int64_t item_count = 0;
	int64_t clip_count = 0;
	int64_t raw_count = 0;
};

struct AnimWorkerContext {
	const AnimBatchItem *items = nullptr;
	const size_t *clip_indices = nullptr;
	AnimCompiledItem *outputs = nullptr;
};

bool is_vec3_finite(const Vector3 &p_v) {
	return std::isfinite(p_v.x) && std::isfinite(p_v.y) && std::isfinite(p_v.z);
}

bool is_vec4_finite(const Vector4 &p_v) {
	return std::isfinite(p_v.x) && std::isfinite(p_v.y) && std::isfinite(p_v.z) && std::isfinite(p_v.w);
}

bool all_clip_keys_finite(const AnimClipSpec &p_clip) {
	for (int64_t i = 0; i < p_clip.translations.size(); i++) {
		if (!is_vec3_finite(p_clip.translations[i]) || !is_vec3_finite(p_clip.scales[i])) {
			return false;
		}
	}
	for (int64_t i = 0; i < p_clip.rotations.size(); i++) {
		if (!is_vec4_finite(p_clip.rotations[i])) {
			return false;
		}
	}
	return true;
}

bool check_clip_tracks(const AnimClipSpec &p_clip, bool p_allow_empty, String &r_err) {
	const int64_t track_count = p_clip.track_paths.size();
	if (track_count <= 0) {
		if (p_allow_empty && p_clip.translations.is_empty() && p_clip.rotations.is_empty() && p_clip.scales.is_empty()) {
			return true;
		}
		r_err = "Animation clip has no tracks";
		return false;
	}
	for (int64_t i = 0; i < track_count; i++) {
		if (p_clip.track_paths[i].is_empty()) {
			r_err = "Animation clip has empty track path";
			return false;
		}
	}
	if (p_clip.key_count > std::numeric_limits<int64_t>::max() / track_count) {
		r_err = "Animation clip track/key count overflows int64";
		return false;
	}
	const int64_t total = track_count * p_clip.key_count;
	if (p_clip.translations.size() != total || p_clip.rotations.size() != total || p_clip.scales.size() != total) {
		r_err = "Animation clip key arrays do not match tracks * key_count";
		return false;
	}
	return true;
}

Error parse_clip_spec(const Dictionary &p_dict, AnimClipSpec &r_clip, bool p_allow_empty, String &r_err) {
	r_clip.length = float(p_dict.get("length", -1.0));
	r_clip.key_count = int64_t(p_dict.get("key_count", 0));
	r_clip.loop_mode = int(p_dict.get("loop_mode", 0));
	r_clip.track_paths = p_dict.get("track_paths", PackedStringArray());
	r_clip.translations = p_dict.get("translations", PackedVector3Array());
	r_clip.rotations = p_dict.get("rotations", PackedVector4Array());
	r_clip.scales = p_dict.get("scales", PackedVector3Array());
	r_clip.meta = p_dict.get("meta", Dictionary());
	if (!std::isfinite(r_clip.length) || r_clip.length < 0.0f) {
		r_err = "Animation clip length must be finite and >= 0";
		return ERR_INVALID_PARAMETER;
	}
	if (r_clip.key_count < 1 || r_clip.key_count > std::numeric_limits<int32_t>::max()) {
		r_err = "Animation clip key_count out of range";
		return ERR_INVALID_PARAMETER;
	}
	if (r_clip.loop_mode < 0 || r_clip.loop_mode > ANIM_LOOP_MAX) {
		r_err = "Animation clip loop_mode out of range";
		return ERR_INVALID_PARAMETER;
	}
	if (!check_clip_tracks(r_clip, p_allow_empty, r_err)) {
		return ERR_INVALID_PARAMETER;
	}
	if (!all_clip_keys_finite(r_clip)) {
		r_err = "Animation clip contains non-finite key values";
		return ERR_INVALID_PARAMETER;
	}
	return OK;
}

Error parse_compress_flag(const Dictionary &p_dict, bool &r_compress, String &r_err) {
	r_compress = true;
	if (!p_dict.has("compress")) {
		return OK;
	}
	const Variant cval = p_dict["compress"];
	if (cval.get_type() != Variant::BOOL) {
		r_err = "Entry 'compress' must be bool";
		return ERR_INVALID_PARAMETER;
	}
	r_compress = bool(cval);
	return OK;
}

bool has_inline_clip_keys(const Dictionary &p_dict) {
	return p_dict.has("track_paths") || p_dict.has("key_count") || p_dict.has("length");
}

Error parse_raw_bytes_payload(const Dictionary &p_dict, AnimBatchItem &r_item, String &r_err) {
	if (p_dict["bytes"].get_type() != Variant::PACKED_BYTE_ARRAY) {
		r_err = "Entry 'bytes' must be PackedByteArray";
		return ERR_INVALID_PARAMETER;
	}
	r_item.raw_bytes = PackedByteArray(p_dict["bytes"]);
	if (r_item.raw_bytes.is_empty()) {
		r_err = "Entry 'bytes' must not be empty";
		return ERR_INVALID_PARAMETER;
	}
	r_item.is_clip = false;
	return OK;
}

Error parse_entry_payload(const Dictionary &p_dict, AnimBatchItem &r_item, bool p_allow_empty, String &r_err) {
	const bool has_bytes = p_dict.has("bytes");
	const bool has_clip = p_dict.has("clip");
	if (has_bytes && has_clip) {
		r_err = "Entry cannot specify both 'bytes' and 'clip'";
		return ERR_INVALID_PARAMETER;
	}
	if (has_bytes) {
		return parse_raw_bytes_payload(p_dict, r_item, r_err);
	}
	if (has_clip) {
		if (p_dict["clip"].get_type() != Variant::DICTIONARY) {
			r_err = "Entry 'clip' must be Dictionary";
			return ERR_INVALID_PARAMETER;
		}
		r_item.is_clip = true;
		return parse_clip_spec(Dictionary(p_dict["clip"]), r_item.clip, p_allow_empty, r_err);
	}
	if (has_inline_clip_keys(p_dict)) {
		r_item.is_clip = true;
		return parse_clip_spec(p_dict, r_item.clip, p_allow_empty, r_err);
	}
	r_err = "Entry missing 'bytes' or clip specification";
	return ERR_INVALID_PARAMETER;
}

Error parse_single_entry(const Variant &p_raw, AnimBatchItem &r_item, bool p_allow_empty, String &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "Entry must be a Dictionary";
		return ERR_INVALID_PARAMETER;
	}
	const Dictionary dict = p_raw;
	if (!dict.has("path") || dict["path"].get_type() != Variant::STRING) {
		r_err = "Entry missing String 'path'";
		return ERR_INVALID_PARAMETER;
	}
	r_item.path = String(dict["path"]);
	if (r_item.path.is_empty()) {
		r_err = "Entry 'path' must not be empty";
		return ERR_INVALID_PARAMETER;
	}
	const Error flag_err = parse_compress_flag(dict, r_item.compress, r_err);
	if (flag_err != OK) {
		return flag_err;
	}
	return parse_entry_payload(dict, r_item, p_allow_empty, r_err);
}

Error parse_all_entries(const Array &p_entries, std::vector<AnimBatchItem> &r_items, AnimBatchCounts &r_counts, String &r_err) {
	if (p_entries.is_empty()) {
		r_err = "Animation batch is empty";
		return ERR_INVALID_PARAMETER;
	}
	const int64_t count = p_entries.size();
	r_items.reserve(static_cast<size_t>(count));
	std::unordered_set<std::string> seen;
	seen.reserve(static_cast<size_t>(count));
	for (int64_t i = 0; i < count; i++) {
		AnimBatchItem item;
		const Error err = parse_single_entry(p_entries[i], item, false, r_err);
		if (err != OK) {
			r_err = vformat("entry[%d]: %s", i, r_err);
			return err;
		}
		const CharString utf8 = item.path.utf8();
		if (!seen.insert(std::string(utf8.get_data(), static_cast<size_t>(utf8.length()))).second) {
			r_err = vformat("entry[%d]: Duplicate virtual path '%s'", i, item.path);
			return ERR_ALREADY_EXISTS;
		}
		r_counts.clip_count += item.is_clip ? 1 : 0;
		r_counts.raw_count += item.is_clip ? 0 : 1;
		r_items.push_back(std::move(item));
	}
	r_counts.item_count = count;
	return OK;
}

bool variant_to_rsrc_value(const Variant &p_val, int p_depth, RsrcValue &r_out, String &r_err) {
	if (p_depth > ANIM_META_MAX_DEPTH) {
		r_err = "Animation meta nesting exceeds limit";
		return false;
	}
	if (p_val.get_type() == Variant::ARRAY) {
		const Array src = p_val;
		r_out = RsrcValue::make_array();
		for (int64_t i = 0; i < src.size(); i++) {
			RsrcValue elem;
			if (!variant_to_rsrc_value(src[i], p_depth + 1, elem, r_err)) {
				return false;
			}
			r_out.push_array(std::move(elem));
		}
		return true;
	}
	if (p_val.get_type() == Variant::DICTIONARY) {
		const Dictionary src = p_val;
		const Array keys = src.keys();
		r_out = RsrcValue::make_dict();
		for (int64_t i = 0; i < keys.size(); i++) {
			RsrcValue k;
			RsrcValue v;
			if (!variant_to_rsrc_value(keys[i], p_depth + 1, k, r_err) || !variant_to_rsrc_value(src[keys[i]], p_depth + 1, v, r_err)) {
				return false;
			}
			r_out.dict_items.emplace_back(std::move(k), std::move(v));
		}
		return true;
	}
	r_out = RsrcValue::from_variant(p_val);
	return true;
}

void push_track_header(RsrcIntResource &r_res, int64_t p_track_idx, const char *p_type, const NodePath &p_path) {
	const String prefix = "tracks/" + itos(p_track_idx) + "/";
	r_res.add_property(prefix + "type", RsrcValue::from_variant(String(p_type)));
	r_res.add_property(prefix + "path", RsrcValue::from_variant(p_path));
	r_res.add_property(prefix + "interp", RsrcValue::from_variant(ANIM_INTERP_LINEAR));
	r_res.add_property(prefix + "loop_wrap", RsrcValue::from_variant(true));
}

Vector<real_t> build_vec3_track_keys(const AnimClipSpec &p_clip, const PackedVector3Array &p_values, int64_t p_track, float p_spacing) {
	Vector<real_t> keys;
	keys.resize(p_clip.key_count * ANIM_POS_TRACK_STRIDE);
	real_t *dst = keys.ptrw();
	const int64_t base = p_track * p_clip.key_count;
	for (int64_t k = 0; k < p_clip.key_count; k++) {
		const Vector3 v = p_values[base + k];
		const int64_t off = k * ANIM_POS_TRACK_STRIDE;
		dst[off + 0] = static_cast<real_t>(static_cast<double>(k) * static_cast<double>(p_spacing));
		dst[off + 1] = static_cast<real_t>(1.0);
		dst[off + 2] = v.x;
		dst[off + 3] = v.y;
		dst[off + 4] = v.z;
	}
	return keys;
}

Vector<real_t> build_rot_track_keys(const AnimClipSpec &p_clip, int64_t p_track, float p_spacing) {
	Vector<real_t> keys;
	keys.resize(p_clip.key_count * ANIM_ROT_TRACK_STRIDE);
	real_t *dst = keys.ptrw();
	const int64_t base = p_track * p_clip.key_count;
	for (int64_t k = 0; k < p_clip.key_count; k++) {
		const Vector4 q = p_clip.rotations[base + k];
		const int64_t off = k * ANIM_ROT_TRACK_STRIDE;
		dst[off + 0] = static_cast<real_t>(static_cast<double>(k) * static_cast<double>(p_spacing));
		dst[off + 1] = static_cast<real_t>(1.0);
		dst[off + 2] = q.x;
		dst[off + 3] = q.y;
		dst[off + 4] = q.z;
		dst[off + 5] = q.w;
	}
	return keys;
}

void append_clip_tracks(const AnimClipSpec &p_clip, float p_spacing, RsrcIntResource &r_res) {
	for (int64_t i = 0; i < p_clip.track_paths.size(); i++) {
		const NodePath np(p_clip.track_paths[i]);
		const int64_t pos_idx = i * 3;
		const int64_t rot_idx = pos_idx + 1;
		const int64_t scl_idx = pos_idx + 2;
		static_assert(ANIM_POS_TRACK_STRIDE == ANIM_SCALE_TRACK_STRIDE, "Position and scale track strides must match");
		push_track_header(r_res, pos_idx, "position_3d", np);
		r_res.add_property("tracks/" + itos(pos_idx) + "/keys", RsrcValue::from_variant(build_vec3_track_keys(p_clip, p_clip.translations, i, p_spacing)));
		push_track_header(r_res, rot_idx, "rotation_3d", np);
		r_res.add_property("tracks/" + itos(rot_idx) + "/keys", RsrcValue::from_variant(build_rot_track_keys(p_clip, i, p_spacing)));
		push_track_header(r_res, scl_idx, "scale_3d", np);
		r_res.add_property("tracks/" + itos(scl_idx) + "/keys", RsrcValue::from_variant(build_vec3_track_keys(p_clip, p_clip.scales, i, p_spacing)));
	}
}

bool append_clip_meta(const Dictionary &p_meta, RsrcIntResource &r_res, String &r_err) {
	const Array keys = p_meta.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		const String key_name = String(keys[i]);
		if (key_name.is_empty()) {
			r_err = "Animation clip meta contains empty key";
			return false;
		}
		RsrcValue val;
		if (!variant_to_rsrc_value(p_meta[keys[i]], 0, val, r_err)) {
			return false;
		}
		r_res.add_property("metadata/" + key_name, std::move(val));
	}
	return true;
}

void compile_clip_item(const AnimBatchItem &p_item, AnimCompiledItem &r_out) {
	RsrcDocument doc;
	doc.main_type = "Animation";
	doc.compress_resource = p_item.compress_resource;
	const int32_t res_idx = doc.add_int_resource(String(), "Animation");
	RsrcIntResource &res = doc.int_resources[static_cast<size_t>(res_idx)];
	const float out_len = (p_item.clip.length > 0.0f) ? p_item.clip.length : 1.0f;
	const float spacing = (p_item.clip.key_count > 1) ? (p_item.clip.length / static_cast<float>(p_item.clip.key_count - 1)) : 0.0f;
	res.add_property("length", RsrcValue::from_variant(out_len));
	if (p_item.clip.loop_mode != 0) {
		res.add_property("loop_mode", RsrcValue::from_variant(p_item.clip.loop_mode));
	}
	if (spacing > 0.0f) {
		res.add_property("step", RsrcValue::from_variant(spacing));
	}
	append_clip_tracks(p_item.clip, spacing, res);
	if (!append_clip_meta(p_item.clip.meta, res, r_out.error)) {
		r_out.status = ERR_INVALID_PARAMETER;
		return;
	}
	std::vector<uint8_t> serialized;
	if (!serialize_rsrc_document(doc, serialized, r_out.error)) {
		r_out.status = FAILED;
		return;
	}
	if (r_out.bytes.resize(static_cast<int64_t>(serialized.size())) != OK) {
		r_out.status = ERR_OUT_OF_MEMORY;
		r_out.error = "Failed to allocate serialized animation buffer";
		return;
	}
	if (!serialized.empty()) {
		std::memcpy(r_out.bytes.ptrw(), serialized.data(), serialized.size());
	}
}

void compile_worker_cb(void *p_userdata, uint32_t p_idx) {
	auto *ctx = static_cast<AnimWorkerContext *>(p_userdata);
	const size_t item_idx = ctx->clip_indices[p_idx];
	compile_clip_item(ctx->items[item_idx], ctx->outputs[item_idx]);
}

bool can_use_anim_pool(size_t p_clip_count, int p_max_threads) {
	if (p_clip_count <= 1 || p_max_threads == 1) {
		return false;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void run_clip_compile_phase(const std::vector<AnimBatchItem> &p_items, int p_max_threads, std::vector<AnimCompiledItem> &r_out, int &r_threads_used) {
	r_out.assign(p_items.size(), AnimCompiledItem{});
	std::vector<size_t> clip_indices;
	for (size_t i = 0; i < p_items.size(); i++) {
		if (p_items[i].is_clip) {
			clip_indices.push_back(i);
		}
	}
	r_threads_used = 1;
	if (clip_indices.empty()) {
		return;
	}
	AnimWorkerContext ctx{ p_items.data(), clip_indices.data(), r_out.data() };
	if (can_use_anim_pool(clip_indices.size(), p_max_threads)) {
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		const int pool_threads = wtp->get_thread_count();
		const int tasks = (p_max_threads > 0 && p_max_threads < pool_threads) ? p_max_threads : -1;
		r_threads_used = (tasks > 0) ? tasks : pool_threads;
		const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(
				&compile_worker_cb, &ctx, static_cast<int>(clip_indices.size()), tasks, true, "GardenAnimGpak");
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (uint32_t i = 0; i < static_cast<uint32_t>(clip_indices.size()); i++) {
		compile_worker_cb(&ctx, i);
	}
}

void stamp_anim_counts(Dictionary &r_dict, const AnimBatchCounts &p_counts, int64_t p_failed, const PackedStringArray &p_errors) {
	r_dict["item_count"] = p_counts.item_count;
	r_dict["clip_count"] = p_counts.clip_count;
	r_dict["raw_count"] = p_counts.raw_count;
	r_dict["failed_count"] = p_failed;
	r_dict["errors"] = p_errors;
}

Dictionary make_anim_error_result(Error p_err, const String &p_msg, const AnimBatchCounts &p_counts, const PackedStringArray &p_errors) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = static_cast<int>(p_err);
	out["error_message"] = p_msg;
	out["entry_count"] = static_cast<int64_t>(0);
	out["blob_count"] = static_cast<int64_t>(0);
	out["dedup_bytes_saved"] = static_cast<int64_t>(0);
	out["uncompressed_bytes"] = static_cast<int64_t>(0);
	out["compressed_bytes"] = static_cast<int64_t>(0);
	out["archive_bytes"] = static_cast<int64_t>(0);
	out["thread_count_used"] = 0;
	stamp_anim_counts(out, p_counts, std::max<int64_t>(1, p_errors.size()), p_errors);
	return out;
}

Error collect_packed_entries(const std::vector<AnimBatchItem> &p_items, const std::vector<AnimCompiledItem> &p_compiled, Array &r_packed, PackedStringArray &r_errors) {
	Error first_err = OK;
	for (size_t i = 0; i < p_items.size(); i++) {
		const AnimBatchItem &item = p_items[i];
		const AnimCompiledItem &comp = p_compiled[i];
		if (item.is_clip && comp.status != OK) {
			r_errors.push_back(item.path + ": " + comp.error);
			if (first_err == OK) {
				first_err = comp.status;
			}
			continue;
		}
		Dictionary entry;
		entry["path"] = item.path;
		entry["bytes"] = item.is_clip ? comp.bytes : item.raw_bytes;
		entry["compress"] = item.compress;
		r_packed.push_back(entry);
	}
	return first_err;
}

} // namespace

Dictionary execute_animation_clips_compile_v1(const Array &p_entries, const Dictionary &p_options) {
	const int64_t max_threads_raw = int64_t(p_options.get("max_threads", 0));
	Dictionary out;
	Array results;
	out["ok"] = false;
	out["results"] = results;
	out["thread_count_used"] = 0;
	if (max_threads_raw < 0 || max_threads_raw > INT32_MAX) {
		out["error_message"] = "max_threads must be in [0, 2147483647]";
		return out;
	}
	const int max_threads = int(max_threads_raw);
	const bool compress_resource = bool(p_options.get("compress_resource", false));
	std::vector<AnimBatchItem> items;
	std::vector<size_t> slot_of_item;
	std::vector<String> slot_errors(static_cast<size_t>(p_entries.size()));
	for (int64_t i = 0; i < p_entries.size(); i++) {
		AnimBatchItem item;
		String err;
		if (parse_single_entry(p_entries[i], item, true, err) != OK) {
			slot_errors[static_cast<size_t>(i)] = err;
		} else if (!item.is_clip) {
			slot_errors[static_cast<size_t>(i)] = "Entry must carry a clip specification";
		} else {
			item.compress_resource = compress_resource;
			items.push_back(std::move(item));
			slot_of_item.push_back(static_cast<size_t>(i));
		}
	}
	std::vector<AnimCompiledItem> compiled;
	int threads = 1;
	run_clip_compile_phase(items, max_threads, compiled, threads);
	std::vector<int64_t> item_of_slot(static_cast<size_t>(p_entries.size()), -1);
	for (size_t i = 0; i < slot_of_item.size(); i++) {
		item_of_slot[slot_of_item[i]] = static_cast<int64_t>(i);
	}
	bool all_ok = true;
	for (int64_t i = 0; i < p_entries.size(); i++) {
		Dictionary res;
		const int64_t idx = item_of_slot[static_cast<size_t>(i)];
		const bool ok = idx >= 0 && compiled[static_cast<size_t>(idx)].status == OK;
		res["ok"] = ok;
		if (idx >= 0) {
			res["path"] = items[static_cast<size_t>(idx)].path;
			res["bytes"] = compiled[static_cast<size_t>(idx)].bytes;
			res["error"] = compiled[static_cast<size_t>(idx)].error;
		} else {
			const Variant entry_path = p_entries[i].get_type() == Variant::DICTIONARY ? Dictionary(p_entries[i]).get("path", Variant()) : Variant();
			res["path"] = entry_path.get_type() == Variant::STRING ? String(entry_path) : String();
			res["bytes"] = PackedByteArray();
			res["error"] = slot_errors[static_cast<size_t>(i)];
		}
		all_ok = all_ok && ok;
		results.push_back(res);
	}
	out["ok"] = all_ok;
	out["thread_count_used"] = threads;
	return out;
}

Dictionary execute_animation_batch_to_gpak_v1(const Array &p_entries, const String &p_output_path, const Dictionary &p_options) {
	AnimBatchCounts counts;
	PackedStringArray errors;
	const int max_threads = int(p_options.get("max_threads", 0));
	if (max_threads < 0) {
		const String msg = "max_threads must be >= 0";
		errors.push_back(msg);
		return make_anim_error_result(ERR_INVALID_PARAMETER, msg, counts, errors);
	}
	std::vector<AnimBatchItem> items;
	String err_msg;
	const Error parse_err = parse_all_entries(p_entries, items, counts, err_msg);
	if (parse_err != OK) {
		errors.push_back(err_msg);
		return make_anim_error_result(parse_err, err_msg, counts, errors);
	}
	std::vector<AnimCompiledItem> compiled;
	int clip_threads = 1;
	run_clip_compile_phase(items, max_threads, compiled, clip_threads);
	Array packed_entries;
	const Error compile_err = collect_packed_entries(items, compiled, packed_entries, errors);
	if (compile_err != OK) {
		return make_anim_error_result(compile_err, errors[0], counts, errors);
	}
	Dictionary result = execute_gpak_batch_v1(packed_entries, p_output_path, p_options);
	const bool ok = bool(result.get("ok", false));
	if (!ok) {
		errors.push_back(String(result.get("error_message", "gpak batch failed")));
	}
	const int gpak_threads = int(result.get("thread_count_used", 1));
	result["thread_count_used"] = ok ? std::max(clip_threads, gpak_threads) : 0;
	stamp_anim_counts(result, counts, ok ? 0 : errors.size(), errors);
	return result;
}

} // namespace GardenBaker
