/**************************************************************************/
/*  baker_animation_batch.cpp                                             */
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

#include "baker_animation_batch.h"

#include "baker_audio_batch.h"

#include "core/object/worker_thread_pool.h"

#include <vector>

namespace GardenBaker {

namespace {

struct AnimationBuildItem {
	Ref<Resource> resource;
	String error;
};

struct AnimationBuildContext {
	const Array *sources = nullptr;
	AnimationBuildItem *items = nullptr;
};

void build_animation_batch_item(void *p_ud, uint32_t p_idx) {
	const AnimationBuildContext &ctx = *static_cast<const AnimationBuildContext *>(p_ud);
	const Variant &source = (*ctx.sources)[p_idx];
	AnimationBuildItem &item = ctx.items[p_idx];
	if (source.get_type() == Variant::DICTIONARY) {
		item.resource = build_animation_clip(source, item.error);
	} else {
		item.resource = source;
	}
}

} // namespace

Ref<Animation> build_animation_clip(const Dictionary &p_spec, String &r_error) {
	const float length = p_spec.get("length", -1.0);
	const int64_t key_count = p_spec.get("key_count", 0);
	const PackedStringArray paths = p_spec.get("track_paths", PackedStringArray());
	const PackedVector3Array translations = p_spec.get("translations", PackedVector3Array());
	const PackedVector4Array rotations = p_spec.get("rotations", PackedVector4Array());
	const PackedVector3Array scales = p_spec.get("scales", PackedVector3Array());
	const Dictionary meta = p_spec.get("meta", Dictionary());

	if (key_count < 1 || key_count > INT32_MAX || !Math::is_finite(length) || length < 0.0f) {
		r_error = "animation clip has no keys or an invalid length";
		return Ref<Animation>();
	}
	const int64_t total = paths.size() * key_count;
	if (translations.size() != total || rotations.size() != total || scales.size() != total) {
		r_error = vformat("animation clip key arrays do not match %d tracks of %d keys", static_cast<int64_t>(paths.size()), key_count);
		return Ref<Animation>();
	}

	Ref<Animation> animation;
	animation.instantiate();
	animation->set_length(length > 0.0f ? length : 1.0f);
	// Constraint: the division stays in float so key times and step match PlainRigBuilder.Clip bit for bit.
	const float spacing = key_count > 1 ? length / static_cast<float>(key_count - 1) : 0.0f;
	if (spacing > 0.0f) {
		animation->set_step(spacing);
	}

	const Vector3 *t = translations.ptr();
	const Vector4 *r = rotations.ptr();
	const Vector3 *s = scales.ptr();
	for (int i = 0; i < paths.size(); i++) {
		const NodePath path(paths[i]);
		const int position = animation->add_track(Animation::TYPE_POSITION_3D);
		const int rotation = animation->add_track(Animation::TYPE_ROTATION_3D);
		const int scale = animation->add_track(Animation::TYPE_SCALE_3D);
		animation->track_set_path(position, path);
		animation->track_set_path(rotation, path);
		animation->track_set_path(scale, path);
		for (int64_t key = 0; key < key_count; key++) {
			const int64_t at = i * key_count + key;
			const double time = static_cast<double>(key) * static_cast<double>(spacing);
			animation->position_track_insert_key(position, time, t[at]);
			animation->rotation_track_insert_key(rotation, time, Quaternion(r[at].x, r[at].y, r[at].z, r[at].w));
			animation->scale_track_insert_key(scale, time, s[at]);
		}
	}

	const Array meta_names = meta.keys();
	for (int i = 0; i < meta_names.size(); i++) {
		const StringName meta_name = meta_names[i];
		animation->set_meta(meta_name, meta[meta_names[i]]);
	}
	return animation;
}

Dictionary execute_animation_batch(
		const PackedStringArray &p_virtual_paths,
		const Array &p_items,
		const Ref<GpakWriter> &p_writer,
		int p_compression_mode) {
	const int total = p_items.size();
	if (p_virtual_paths.size() != total || total == 0) {
		return execute_resources_batch(p_virtual_paths, p_items, p_writer, p_compression_mode);
	}

	std::vector<AnimationBuildItem> built(static_cast<size_t>(total));
	AnimationBuildContext ctx{ &p_items, built.data() };
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (total > 1 && pool != nullptr && pool->get_thread_count() > 1 &&
			pool->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			pool->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID) {
		const WorkerThreadPool::GroupID group = pool->add_native_group_task(&build_animation_batch_item, &ctx, total, -1, true, "GardenAnimationBuild");
		pool->wait_for_group_task_completion(group);
	} else {
		for (int i = 0; i < total; i++) {
			build_animation_batch_item(&ctx, static_cast<uint32_t>(i));
		}
	}

	PackedStringArray paths;
	Array resources;
	PackedStringArray errors;
	for (int i = 0; i < total; i++) {
		const AnimationBuildItem &item = built[static_cast<size_t>(i)];
		if (!item.error.is_empty()) {
			errors.push_back(p_virtual_paths[i] + ": " + item.error);
			continue;
		}
		paths.push_back(p_virtual_paths[i]);
		resources.push_back(item.resource);
	}

	Dictionary result = execute_resources_batch(paths, resources, p_writer, p_compression_mode);
	result["total"] = total;
	if (!errors.is_empty()) {
		result["ok"] = false;
		result["failed"] = static_cast<int64_t>(result["failed"]) + errors.size();
		const String batch_error = result["first_error"];
		result["first_error"] = errors[0];
		const PackedStringArray pack_errors = result["errors"];
		if (pack_errors.is_empty() && !batch_error.is_empty()) {
			// A batch-level packing error (closed writer, bad compression) has no per-item entry; keep it.
			errors.push_back(batch_error);
		}
		errors.append_array(pack_errors);
		result["errors"] = errors;
	}
	return result;
}

} // namespace GardenBaker
