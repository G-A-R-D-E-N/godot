/**************************************************************************/
/*  post_import_plugin_skeleton_renamer.cpp                               */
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

#include "post_import_plugin_skeleton_renamer.h"

#include "core/io/resource_importer.h"
#include "core/templates/hash_set.h"
#include "scene/3d/bone_attachment_3d.h"
#include "scene/3d/importer_mesh_instance_3d.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/animation/animation_player.h"
#include "scene/resources/bone_map.h"

void PostImportPluginSkeletonRenamer::get_internal_import_options(InternalImportCategory p_category, List<ResourceImporter::ImportOption> *r_options) {
	if (p_category == INTERNAL_IMPORT_CATEGORY_SKELETON_3D_NODE) {
		r_options->push_back(ResourceImporter::ImportOption(PropertyInfo(Variant::BOOL, "retarget/bone_renamer/rename_bones", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_DEFAULT | PROPERTY_USAGE_UPDATE_ALL_IF_MODIFIED), true));
		r_options->push_back(ResourceImporter::ImportOption(PropertyInfo(Variant::BOOL, "retarget/bone_renamer/unique_node/make_unique"), true));
		r_options->push_back(ResourceImporter::ImportOption(PropertyInfo(Variant::STRING, "retarget/bone_renamer/unique_node/skeleton_name"), "GeneralSkeleton"));
	}
}

void PostImportPluginSkeletonRenamer::_internal_process(InternalImportCategory p_category, Node *p_base_scene, Node *p_node, Ref<Resource> p_resource, const Dictionary &p_options, const HashMap<String, String> &p_rename_map) {
	// Prepare objects.
	Object *map = p_options["retarget/bone_map"].get_validated_object();
	if (!map || !bool(p_options["retarget/bone_renamer/rename_bones"])) {
		return;
	}
	Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(p_node);
	if (skeleton) {
		// Rename bones in Skeleton3D.
		int len = skeleton->get_bone_count();
		for (int i = 0; i < len; i++) {
			String current_bone_name = skeleton->get_bone_name(i);
			const HashMap<String, String>::ConstIterator new_bone_name = p_rename_map.find(current_bone_name);
			if (new_bone_name) {
				skeleton->set_bone_name(i, new_bone_name->value);
			}
		}
	}

	// Rename bones in Skin.
	{
		TypedArray<Node> nodes = p_base_scene->find_children("*", "ImporterMeshInstance3D");
		while (nodes.size()) {
			ImporterMeshInstance3D *mi = Object::cast_to<ImporterMeshInstance3D>(nodes.pop_back());
			Ref<Skin> skin = mi->get_skin();
			if (skin.is_valid()) {
				Node *node = mi->get_node(mi->get_skeleton_path());
				if (skeleton && node == skeleton) {
					int len = skin->get_bind_count();

					for (int i = 0; i < len; i++) {
						String current_bone_name = skin->get_bind_name(i);
						const HashMap<String, String>::ConstIterator new_bone_name = p_rename_map.find(current_bone_name);

						if (new_bone_name) {
							skin->set_bind_name(i, new_bone_name->value);
						}
					}
				}
			}
		}
	}

	// Rename bones in AnimationPlayer.
	{
		TypedArray<Node> nodes = p_base_scene->find_children("*", "AnimationPlayer");
		while (nodes.size()) {
			AnimationPlayer *ap = Object::cast_to<AnimationPlayer>(nodes.pop_back());
			Node *root_node = nullptr;
			bool root_node_resolved = false;
			for (const StringName &name : ap->get_sorted_animation_list()) {
				Ref<Animation> anim = ap->get_animation(name);
				int len = anim->get_track_count();
				for (int i = 0; i < len; i++) {
					const Animation::TrackType track_type = anim->track_get_type(i);
					if (track_type != Animation::TYPE_POSITION_3D && track_type != Animation::TYPE_ROTATION_3D && track_type != Animation::TYPE_SCALE_3D) {
						continue;
					}
					const NodePath track_np = anim->track_get_path(i);
					if (track_np.get_subname_count() != 1) {
						continue;
					}
					String track_path = String(track_np.get_concatenated_names());
					if (!root_node_resolved) {
						root_node = ap->get_node(ap->get_root_node());
						root_node_resolved = true;
					}
					if (!root_node) {
						break;
					}
					Node *node = root_node->get_node(NodePath(track_path));
					if (skeleton && node == skeleton) {
						String current_bone_name = track_np.get_subname(0);
						const HashMap<String, String>::ConstIterator new_bone_name = p_rename_map.find(current_bone_name);
						if (new_bone_name) {
							String new_track_path = track_path + ":" + new_bone_name->value;
							anim->track_set_path(i, new_track_path);
						}
					}
				}
				if (root_node_resolved && !root_node) {
					break;
				}
			}
		}
	}

	// Rename bones in all Nodes by calling method.
	{
		TypedArray<Node> nodes = p_base_scene->find_children("*", "BoneAttachment3D");
		if (!nodes.is_empty()) {
			Dictionary rename_map_dict;
			for (HashMap<String, String>::ConstIterator E = p_rename_map.begin(); E; ++E) {
				rename_map_dict[E->key] = E->value;
			}

			while (nodes.size()) {
				BoneAttachment3D *attachment = Object::cast_to<BoneAttachment3D>(nodes.pop_back());
				if (attachment) {
					attachment->notify_skeleton_bones_renamed(p_base_scene, skeleton, rename_map_dict);
				}
			}
		}
	}
}

void PostImportPluginSkeletonRenamer::internal_process(InternalImportCategory p_category, Node *p_base_scene, Node *p_node, Ref<Resource> p_resource, const Dictionary &p_options) {
	if (p_category == INTERNAL_IMPORT_CATEGORY_SKELETON_3D_NODE) {
		// Prepare objects.
		Object *map = p_options["retarget/bone_map"].get_validated_object();
		if (!map || !bool(p_options["retarget/bone_renamer/rename_bones"])) {
			return;
		}
		Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(p_node);
		BoneMap *bone_map = Object::cast_to<BoneMap>(map);
		int len = skeleton->get_bone_count();

		// First, prepare main rename map.
		HashMap<String, String> main_rename_map;
		main_rename_map.reserve(len * 2);
		for (int i = 0; i < len; i++) {
			String bone_name = skeleton->get_bone_name(i);
			String target_name = bone_map->find_profile_bone_name(bone_name);
			if (target_name.is_empty()) {
				continue;
			}
			main_rename_map.insert(bone_name, target_name);
		}

		// Preprocess of renaming bones to avoid to conflict with original bone name.
		HashMap<String, String> pre_rename_map; // HashMap<skeleton bone name, target(profile) bone name>
		{
			HashSet<String> solved_name_set;
			Ref<SkeletonProfile> profile = bone_map->get_profile();
			for (int i = 0; i < len; i++) {
				String bone_name = skeleton->get_bone_name(i);
				const String *target_ptr = main_rename_map.getptr(bone_name);
				if (!target_ptr || bone_name == *target_ptr || skeleton->find_bone(*target_ptr) == -1) {
					continue;
				}

				// Solve conflicting.
				const String &target_name = *target_ptr;
				String solved_name = target_name;
				for (int j = 2; skeleton->find_bone(solved_name) >= 0 || profile->find_bone(solved_name) >= 0 || solved_name_set.has(solved_name); j++) {
					solved_name = target_name + itos(j);
				}
				solved_name_set.insert(solved_name);
				pre_rename_map.insert(target_name, solved_name);
			}
			_internal_process(p_category, p_base_scene, p_node, p_resource, p_options, pre_rename_map);
		}

		// Main process of renaming bones.
		{
			// Apply pre-renaming result to prepared main rename map.
			if (!pre_rename_map.is_empty()) {
				LocalVector<String> remove_queue;
				for (const KeyValue<String, String> &kv : main_rename_map) {
					if (pre_rename_map.has(kv.key)) {
						remove_queue.push_back(kv.key);
					}
				}
				for (const String &key : remove_queue) {
					main_rename_map.insert(pre_rename_map[key], main_rename_map[key]);
					main_rename_map.erase(key);
				}
			}
			_internal_process(p_category, p_base_scene, p_node, p_resource, p_options, main_rename_map);
		}

		// Make unique skeleton.
		if (bool(p_options["retarget/bone_renamer/unique_node/make_unique"])) {
			String unique_name = String(p_options["retarget/bone_renamer/unique_node/skeleton_name"]);
			ERR_FAIL_COND_MSG(unique_name.is_empty(), "Skeleton unique name cannot be empty.");

			const String unique_prefix = UNIQUE_NODE_PREFIX + unique_name;
			TypedArray<Node> nodes = p_base_scene->find_children("*", "AnimationPlayer");
			while (nodes.size()) {
				AnimationPlayer *ap = Object::cast_to<AnimationPlayer>(nodes.pop_back());
				Node *root_node = nullptr;
				bool root_node_resolved = false;
				for (const StringName &name : ap->get_sorted_animation_list()) {
					Ref<Animation> anim = ap->get_animation(name);
					int track_len = anim->get_track_count();
					for (int i = 0; i < track_len; i++) {
						const NodePath track_np = anim->track_get_path(i);
						String track_path = String(track_np.get_concatenated_names());
						if (!root_node_resolved) {
							root_node = ap->get_node(ap->get_root_node());
							root_node_resolved = true;
						}
						if (!root_node) {
							break;
						}
						Node *orig_node = root_node->get_node(NodePath(track_path));
						Node *node = orig_node;
						while (node) {
							if (node == skeleton) {
								if (node == orig_node) {
									if (track_np.get_subname_count() > 0) {
										anim->track_set_path(i, unique_prefix + String(":") + track_np.get_concatenated_subnames());
									} else {
										anim->track_set_path(i, unique_prefix);
									}
								} else {
									if (track_np.get_subname_count() > 0) {
										anim->track_set_path(i, unique_prefix + "/" + String(node->get_path_to(orig_node)) + String(":") + track_np.get_concatenated_subnames());
									} else {
										anim->track_set_path(i, unique_prefix + "/" + String(node->get_path_to(orig_node)));
									}
								}
								break;
							}
							node = node->get_parent();
						}
					}
					if (root_node_resolved && !root_node) {
						break;
					}
				}
			}
			skeleton->set_name(unique_name);
			skeleton->set_unique_name_in_owner(true);
		}
	}
}
