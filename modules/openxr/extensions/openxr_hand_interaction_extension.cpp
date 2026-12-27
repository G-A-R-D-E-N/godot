/**************************************************************************/
/*  openxr_hand_interaction_extension.cpp                                 */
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

#include "openxr_hand_interaction_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"
#include "../openxr_api.h"

#include "core/config/project_settings.h"

#include <openxr/openxr.h>

OpenXRHandInteractionExtension *OpenXRHandInteractionExtension::singleton = nullptr;

OpenXRHandInteractionExtension *OpenXRHandInteractionExtension::get_singleton() {
	return singleton;
}

OpenXRHandInteractionExtension::OpenXRHandInteractionExtension() {
	singleton = this;
}

OpenXRHandInteractionExtension::~OpenXRHandInteractionExtension() {
	singleton = nullptr;
}

HashMap<String, bool *> OpenXRHandInteractionExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	// Only enable this extension when requested.
	// We still register our meta data or the action map editor will fail.
	if (GLOBAL_GET("xr/openxr/extensions/hand_interaction_profile")) {
		request_extensions[XR_EXT_HAND_INTERACTION_EXTENSION_NAME] = &available;
		request_extensions[XR_META_HAND_TRACKING_MICROGESTURES_EXTENSION_NAME] = &available;
	}

	return request_extensions;
}

bool OpenXRHandInteractionExtension::is_available() {
	return available;
}

void OpenXRHandInteractionExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	// Hand interaction profile.
	const String profile_path = "/interaction_profiles/ext/hand_interaction_ext";
	const String empty_ext;
	const String palm_ext = XR_EXT_PALM_POSE_EXTENSION_NAME "," XR_KHR_MAINTENANCE1_EXTENSION_NAME "," XR_OPENXR_1_1_NAME;
	const String microgestures_ext = "XR_META_hand_tracking_microgestures";
	const String name_grip_pose = "Grip pose";
	const String name_aim_pose = "Aim pose";
	const String name_pinch_pose = "Pinch pose";
	const String name_poke_pose = "Poke pose";
	const String name_grip_surface_pose = "Grip surface pose";
	const String name_pinch = "Pinch";
	const String name_pinch_ready = "Pinch ready";
	const String name_aim_activate = "Aim activate";
	const String name_aim_activate_ready = "Aim activate ready";
	const String name_grasp = "Grasp";
	const String name_grasp_ready = "Grasp ready";
	const String name_swipe_left = "Swipe left";
	const String name_swipe_right = "Swipe right";
	const String name_swipe_forward = "Swipe forward";
	const String name_swipe_backward = "Swipe backward";
	const String name_tap_thumb = "Tap thumb";
	p_interaction_profile_metadata->register_interaction_profile("Hand interaction", profile_path, XR_EXT_HAND_INTERACTION_EXTENSION_NAME);
	for (const char *user_path_cstr : { "/user/hand/left", "/user/hand/right" }) {
		const String user_path = user_path_cstr;
		p_interaction_profile_metadata->register_io_path(profile_path, name_grip_pose, user_path, user_path + "/input/grip/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
		p_interaction_profile_metadata->register_io_path(profile_path, name_aim_pose, user_path, user_path + "/input/aim/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
		p_interaction_profile_metadata->register_io_path(profile_path, name_pinch_pose, user_path, user_path + "/input/pinch_ext/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
		p_interaction_profile_metadata->register_io_path(profile_path, name_poke_pose, user_path, user_path + "/input/poke_ext/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
		p_interaction_profile_metadata->register_io_path(profile_path, name_grip_surface_pose, user_path, user_path + "/input/grip_surface/pose", palm_ext, OpenXRAction::OPENXR_ACTION_POSE);

		p_interaction_profile_metadata->register_io_path(profile_path, name_pinch, user_path, user_path + "/input/pinch_ext/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
		p_interaction_profile_metadata->register_io_path(profile_path, name_pinch_ready, user_path, user_path + "/input/pinch_ext/ready_ext", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, name_aim_activate, user_path, user_path + "/input/aim_activate_ext/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
		p_interaction_profile_metadata->register_io_path(profile_path, name_aim_activate_ready, user_path, user_path + "/input/aim_activate_ext/ready_ext", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, name_grasp, user_path, user_path + "/input/grasp_ext/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
		p_interaction_profile_metadata->register_io_path(profile_path, name_grasp_ready, user_path, user_path + "/input/grasp_ext/ready_ext", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		// Hand tracking microgestures.
		p_interaction_profile_metadata->register_io_path(profile_path, name_swipe_left, user_path, user_path + "/input/swipe_left_meta/click", microgestures_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_swipe_right, user_path, user_path + "/input/swipe_right_meta/click", microgestures_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_swipe_forward, user_path, user_path + "/input/swipe_forward_meta/click", microgestures_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_swipe_backward, user_path, user_path + "/input/swipe_backward_meta/click", microgestures_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_tap_thumb, user_path, user_path + "/input/tap_thumb_meta/click", microgestures_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	}
}
