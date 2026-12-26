/**************************************************************************/
/*  test_skeleton_3d.cpp                                                  */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_skeleton_3d)

#ifndef _3D_DISABLED

#include "core/object/class_db.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/3d/skeleton_modifier_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "tests/signal_watcher.h"

namespace TestSkeleton3D {

TEST_CASE("[Skeleton3D] Test per-bone meta") {
	Skeleton3D *skeleton = memnew(Skeleton3D);
	skeleton->add_bone("root");
	skeleton->set_bone_rest(0, Transform3D());

	// Adding meta to bone.
	skeleton->set_bone_meta(0, "key1", "value1");
	skeleton->set_bone_meta(0, "key2", 12345);
	CHECK_MESSAGE(skeleton->get_bone_meta(0, "key1") == "value1", "Bone meta missing.");
	CHECK_MESSAGE(skeleton->get_bone_meta(0, "key2") == Variant(12345), "Bone meta missing.");

	// Rename bone and check if meta persists.
	skeleton->set_bone_name(0, "renamed_root");
	CHECK_MESSAGE(skeleton->get_bone_meta(0, "key1") == "value1", "Bone meta missing.");
	CHECK_MESSAGE(skeleton->get_bone_meta(0, "key2") == Variant(12345), "Bone meta missing.");

	// Retrieve list of keys.
	List<StringName> keys;
	skeleton->get_bone_meta_list(0, &keys);
	CHECK_MESSAGE(keys.size() == 2, "Wrong number of bone meta keys.");
	CHECK_MESSAGE(keys.find("key1"), "key1 not found in bone meta list");
	CHECK_MESSAGE(keys.find("key2"), "key2 not found in bone meta list");

	// Removing meta.
	skeleton->set_bone_meta(0, "key1", Variant());
	skeleton->set_bone_meta(0, "key2", Variant());
	CHECK_MESSAGE(!skeleton->has_bone_meta(0, "key1"), "Bone meta key1 should be deleted.");
	CHECK_MESSAGE(!skeleton->has_bone_meta(0, "key2"), "Bone meta key2 should be deleted.");
	List<StringName> should_be_empty_keys;
	skeleton->get_bone_meta_list(0, &should_be_empty_keys);
	CHECK_MESSAGE(should_be_empty_keys.size() == 0, "Wrong number of bone meta keys.");

	// Deleting non-existing key should succeed.
	skeleton->set_bone_meta(0, "non-existing-key", Variant());
	memdelete(skeleton);
}

TEST_CASE("[Skeleton3D] set_bone_pose_components") {
	Skeleton3D *skeleton = memnew(Skeleton3D);
	skeleton->add_bone("root");
	skeleton->set_bone_rest(0, Transform3D());

	const Vector3 pos(1.0, 2.0, 3.0);
	const Quaternion rot(Vector3(0.0, 1.0, 0.0), Math::PI * 0.5);
	const Vector3 scale(2.0, 3.0, 4.0);

	skeleton->set_bone_pose_components(0, true, pos, false, Quaternion(), false, Vector3(1, 1, 1));
	CHECK(skeleton->get_bone_pose_position(0).is_equal_approx(pos));
	CHECK(skeleton->get_bone_pose_rotation(0).is_equal_approx(Quaternion()));
	CHECK(skeleton->get_bone_pose_scale(0).is_equal_approx(Vector3(1, 1, 1)));

	skeleton->set_bone_pose_components(0, false, Vector3(), true, rot, true, scale);
	CHECK(skeleton->get_bone_pose_position(0).is_equal_approx(pos));
	CHECK(skeleton->get_bone_pose_rotation(0).is_equal_approx(rot));
	CHECK(skeleton->get_bone_pose_scale(0).is_equal_approx(scale));

	const Vector3 pos2(4.0, 5.0, 6.0);
	skeleton->set_bone_pose_components(0, true, pos2, true, rot, true, scale);
	CHECK(skeleton->get_bone_pose_position(0).is_equal_approx(pos2));
	CHECK(skeleton->get_bone_pose_rotation(0).is_equal_approx(rot));
	CHECK(skeleton->get_bone_pose_scale(0).is_equal_approx(scale));

	memdelete(skeleton);
}

TEST_CASE("[SceneTree][Skeleton3D] set_bone_pose_components dirty and unchanged skip") {
	Skeleton3D *skeleton = memnew(Skeleton3D);
	skeleton->add_bone("root");
	skeleton->set_bone_rest(0, Transform3D());
	SceneTree::get_singleton()->get_root()->add_child(skeleton);
	skeleton->force_update_all_dirty_bones();

	SIGNAL_WATCH(skeleton, "pose_updated");
	const Vector3 pos(1.0, 2.0, 3.0);
	const Quaternion rot(Vector3(0.0, 1.0, 0.0), Math::PI * 0.5);
	const Vector3 scale(2.0, 2.0, 2.0);

	skeleton->set_bone_pose_components(0, true, pos, true, rot, true, scale);
	skeleton->force_update_all_dirty_bones();
	SIGNAL_CHECK("pose_updated", { {} });
	CHECK(skeleton->get_bone_global_pose(0).origin.is_equal_approx(pos));

	SIGNAL_DISCARD("pose_updated");
	skeleton->set_bone_pose_components(0, true, pos, true, rot, true, scale);
	skeleton->force_update_all_dirty_bones();
	SIGNAL_CHECK_FALSE("pose_updated");

	SIGNAL_UNWATCH(skeleton, "pose_updated");
	SceneTree::get_singleton()->get_root()->remove_child(skeleton);
	memdelete(skeleton);
}

class LiftBonesModifier3D : public SkeletonModifier3D {
	GDCLASS(LiftBonesModifier3D, SkeletonModifier3D);

public:
	Skeleton3D *updated_in_between = nullptr;
	Vector3 lift;
	int runs = 0;

protected:
	virtual void _process_modification(double p_delta) override {
		runs++;
		Skeleton3D *skeleton = get_skeleton();
		for (int i = 0; i < skeleton->get_bone_count(); i++) {
			skeleton->set_bone_pose_position(i, skeleton->get_bone_pose_position(i) + lift);
		}
		if (updated_in_between) {
			updated_in_between->set_bone_pose_position(0, Vector3(0, 7, 0));
			updated_in_between->notification(Skeleton3D::NOTIFICATION_UPDATE_SKELETON);
		}
	}
};

static Skeleton3D *make_lifted_skeleton(int p_bones, const Vector3 &p_lift, LiftBonesModifier3D *&r_modifier) {
	Skeleton3D *skeleton = memnew(Skeleton3D);
	for (int i = 0; i < p_bones; i++) {
		skeleton->add_bone("bone" + itos(i));
		skeleton->set_bone_pose_position(i, Vector3(i, 0, p_bones));
	}
	r_modifier = memnew(LiftBonesModifier3D);
	r_modifier->lift = p_lift;
	skeleton->add_child(r_modifier);
	SceneTree::get_singleton()->get_root()->add_child(skeleton);
	return skeleton;
}

TEST_CASE("[SceneTree][Skeleton3D] Modifiers leave the poses as they were, also when another skeleton is updated in between") {
	GDREGISTER_CLASS(LiftBonesModifier3D);
	LiftBonesModifier3D *small_modifier = nullptr;
	LiftBonesModifier3D *large_modifier = nullptr;
	Skeleton3D *small_skeleton = make_lifted_skeleton(3, Vector3(0, 1, 0), small_modifier);
	Skeleton3D *large_skeleton = make_lifted_skeleton(40, Vector3(0, 2, 0), large_modifier);
	SceneTree::get_singleton()->process(0);

	for (int round = 0; round < 3; round++) {
		small_modifier->updated_in_between = round == 1 ? large_skeleton : nullptr;
		small_skeleton->set_bone_pose_position(0, Vector3(round, 0, 3));
		const int small_runs = small_modifier->runs;
		const int large_runs = large_modifier->runs;
		small_skeleton->advance(0.0);
		small_skeleton->notification(Skeleton3D::NOTIFICATION_UPDATE_SKELETON);
		large_skeleton->set_bone_pose_position(1, Vector3(1, round, 40));
		large_skeleton->advance(0.0);
		large_skeleton->notification(Skeleton3D::NOTIFICATION_UPDATE_SKELETON);

		CHECK(small_modifier->runs > small_runs);
		CHECK(large_modifier->runs > large_runs);
		CHECK(small_skeleton->get_bone_pose_position(0).is_equal_approx(Vector3(round, 0, 3)));
		CHECK(small_skeleton->get_bone_pose_position(1).is_equal_approx(Vector3(1, 0, 3)));
		CHECK(small_skeleton->get_bone_pose_position(2).is_equal_approx(Vector3(2, 0, 3)));
		CHECK(large_skeleton->get_bone_pose_position(0).is_equal_approx(round == 0 ? Vector3(0, 0, 40) : Vector3(0, 7, 0)));
		CHECK(large_skeleton->get_bone_pose_position(1).is_equal_approx(Vector3(1, round, 40)));
		CHECK(large_skeleton->get_bone_pose_position(39).is_equal_approx(Vector3(39, 0, 40)));
	}

	SceneTree::get_singleton()->get_root()->remove_child(small_skeleton);
	SceneTree::get_singleton()->get_root()->remove_child(large_skeleton);
	memdelete(small_skeleton);
	memdelete(large_skeleton);
}

} // namespace TestSkeleton3D

#endif // _3D_DISABLED
