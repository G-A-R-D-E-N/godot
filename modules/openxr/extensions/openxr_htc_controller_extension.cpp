/**************************************************************************/
/*  openxr_htc_controller_extension.cpp                                   */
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

#include "openxr_htc_controller_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"
#include "../openxr_api.h"

HashMap<String, bool *> OpenXRHTCControllerExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	if (p_version < XR_API_VERSION_1_1_0) {
		// Extensions where promoted in OpenXR 1.1, only include it in OpenXR 1.0.
		request_extensions[XR_HTC_VIVE_COSMOS_CONTROLLER_INTERACTION_EXTENSION_NAME] = &available[HTC_VIVE_COSMOS];
		request_extensions[XR_HTC_VIVE_FOCUS3_CONTROLLER_INTERACTION_EXTENSION_NAME] = &available[HTC_VIVE_FOCUS3];
	}

	request_extensions[XR_HTC_HAND_INTERACTION_EXTENSION_NAME] = &available[HTC_HAND_INTERACTION];

	return request_extensions;
}

PackedStringArray OpenXRHTCControllerExtension::get_suggested_tracker_names() {
	PackedStringArray arr = {
		"/user/hand_htc/left",
		"/user/hand_htc/right",
	};
	return arr;
}

bool OpenXRHTCControllerExtension::is_available(HTCControllers p_type) {
	return available[p_type];
}

void OpenXRHTCControllerExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	const String empty_str;
	const String left_hand("/user/hand/left");
	const String right_hand("/user/hand/right");
	const String user_paths[2] = { left_hand, right_hand };
	const String htc_hand_paths[2] = { "/user/hand_htc/left", "/user/hand_htc/right" };
	const String ext_palm(XR_EXT_PALM_POSE_EXTENSION_NAME "," XR_KHR_MAINTENANCE1_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
	const String ext_dpad(XR_EXT_DPAD_BINDING_EXTENSION_NAME);
	const String ext_htc_hand(XR_HTC_HAND_INTERACTION_EXTENSION_NAME);

	p_interaction_profile_metadata->register_top_level_path("HTC left hand tracker", htc_hand_paths[0], ext_htc_hand);
	p_interaction_profile_metadata->register_top_level_path("HTC right hand tracker", htc_hand_paths[1], ext_htc_hand);

	{ // HTC Vive Cosmos controller
		const String profile_path = "/interaction_profiles/htc/vive_cosmos_controller";
		p_interaction_profile_metadata->register_interaction_profile("Vive Cosmos controller", profile_path, XR_HTC_VIVE_COSMOS_CONTROLLER_INTERACTION_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", ext_palm, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Shoulder click", user_path, user_path + "/input/shoulder/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger", user_path, user_path + "/input/trigger/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger click", user_path, user_path + "/input/trigger/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze click", user_path, user_path + "/input/squeeze/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick", user_path, user_path + "/input/thumbstick", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick click", user_path, user_path + "/input/thumbstick/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick touch", user_path, user_path + "/input/thumbstick/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Up", user_path, user_path + "/input/thumbstick/dpad_up", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Down", user_path, user_path + "/input/thumbstick/dpad_down", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Left", user_path, user_path + "/input/thumbstick/dpad_left", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Right", user_path, user_path + "/input/thumbstick/dpad_right", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Haptic output", user_path, user_path + "/output/haptic", empty_str, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}

		p_interaction_profile_metadata->register_io_path(profile_path, "Menu click", left_hand, "/user/hand/left/input/menu/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "System click", right_hand, "/user/hand/right/input/system/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, "X click", left_hand, "/user/hand/left/input/x/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y click", left_hand, "/user/hand/left/input/y/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A click", right_hand, "/user/hand/right/input/a/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B click", right_hand, "/user/hand/right/input/b/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
	}

	{ // HTC Vive Focus 3 controller
		const String profile_path = "/interaction_profiles/htc/vive_focus3_controller";
		p_interaction_profile_metadata->register_interaction_profile("Vive Focus 3 controller", profile_path, XR_HTC_VIVE_FOCUS3_CONTROLLER_INTERACTION_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", ext_palm, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger", user_path, user_path + "/input/trigger/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger click", user_path, user_path + "/input/trigger/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger touch", user_path, user_path + "/input/trigger/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze", user_path, user_path + "/input/squeeze/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze click", user_path, user_path + "/input/squeeze/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze touch", user_path, user_path + "/input/squeeze/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick", user_path, user_path + "/input/thumbstick", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick click", user_path, user_path + "/input/thumbstick/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick touch", user_path, user_path + "/input/thumbstick/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Up", user_path, user_path + "/input/thumbstick/dpad_up", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Down", user_path, user_path + "/input/thumbstick/dpad_down", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Left", user_path, user_path + "/input/thumbstick/dpad_left", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Right", user_path, user_path + "/input/thumbstick/dpad_right", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbrest touch", user_path, user_path + "/input/thumbrest/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Haptic output", user_path, user_path + "/output/haptic", empty_str, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}

		p_interaction_profile_metadata->register_io_path(profile_path, "Menu click", left_hand, "/user/hand/left/input/menu/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "System click", right_hand, "/user/hand/right/input/system/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, "X click", left_hand, "/user/hand/left/input/x/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y click", left_hand, "/user/hand/left/input/y/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A click", right_hand, "/user/hand/right/input/a/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B click", right_hand, "/user/hand/right/input/b/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
	}

	{ // HTC Hand interaction profile
		const String profile_path = "/interaction_profiles/htc/hand_interaction";
		p_interaction_profile_metadata->register_interaction_profile("HTC Hand interaction", profile_path, ext_htc_hand);
		for (const String &user_path : htc_hand_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Select (pinch)", user_path, user_path + "/input/select/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze (grab)", user_path, user_path + "/input/squeeze/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
		}
	}
}
