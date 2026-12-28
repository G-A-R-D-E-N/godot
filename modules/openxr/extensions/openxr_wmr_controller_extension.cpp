/**************************************************************************/
/*  openxr_wmr_controller_extension.cpp                                   */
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

#include "openxr_wmr_controller_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"
#include "../openxr_api.h"

HashMap<String, bool *> OpenXRWMRControllerExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	// Note HP G2 is available on WMR and SteamVR, but Odessey is only available on WMR
	if (p_version < XR_API_VERSION_1_1_0) {
		// Extensions where promoted in OpenXR 1.1, only include it in OpenXR 1.0.
		request_extensions[XR_EXT_HP_MIXED_REALITY_CONTROLLER_EXTENSION_NAME] = &available[WMR_HPMR];
		request_extensions[XR_EXT_SAMSUNG_ODYSSEY_CONTROLLER_EXTENSION_NAME] = &available[WMR_SAMSUNG_ODESSY];
	}
	request_extensions[XR_MSFT_HAND_INTERACTION_EXTENSION_NAME] = &available[WMR_HAND_INTERACTION];

	return request_extensions;
}

bool OpenXRWMRControllerExtension::is_available(WMRControllers p_type) {
	return available[p_type];
}

void OpenXRWMRControllerExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	const String empty_str;
	const String left_hand("/user/hand/left");
	const String right_hand("/user/hand/right");
	const String user_paths[2] = { left_hand, right_hand };
	const String ext_palm(XR_EXT_PALM_POSE_EXTENSION_NAME "," XR_KHR_MAINTENANCE1_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
	const String ext_dpad(XR_EXT_DPAD_BINDING_EXTENSION_NAME);
	const String ext_hand(XR_EXT_HAND_INTERACTION_EXTENSION_NAME);

	{ // HP MR controller (newer G2 controllers)
		const String profile_path = "/interaction_profiles/hp/mixed_reality_controller";
		p_interaction_profile_metadata->register_interaction_profile("HPMR controller", profile_path, XR_EXT_HP_MIXED_REALITY_CONTROLLER_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", ext_palm, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Menu click", user_path, user_path + "/input/menu/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger", user_path, user_path + "/input/trigger/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger click", user_path, user_path + "/input/trigger/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze", user_path, user_path + "/input/squeeze/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick", user_path, user_path + "/input/thumbstick", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick click", user_path, user_path + "/input/thumbstick/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Up", user_path, user_path + "/input/thumbstick/dpad_up", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Down", user_path, user_path + "/input/thumbstick/dpad_down", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Left", user_path, user_path + "/input/thumbstick/dpad_left", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Right", user_path, user_path + "/input/thumbstick/dpad_right", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Haptic output", user_path, user_path + "/output/haptic", empty_str, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}

		p_interaction_profile_metadata->register_io_path(profile_path, "X click", left_hand, "/user/hand/left/input/x/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y click", left_hand, "/user/hand/left/input/y/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A click", right_hand, "/user/hand/right/input/a/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B click", right_hand, "/user/hand/right/input/b/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
	}

	{ // Samsung Odyssey controller
		const String profile_path = "/interaction_profiles/samsung/odyssey_controller";
		p_interaction_profile_metadata->register_interaction_profile("Samsung Odyssey controller", profile_path, XR_EXT_SAMSUNG_ODYSSEY_CONTROLLER_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", ext_palm, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Menu click", user_path, user_path + "/input/menu/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger", user_path, user_path + "/input/trigger/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger click", user_path, user_path + "/input/trigger/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze click", user_path, user_path + "/input/squeeze/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick", user_path, user_path + "/input/thumbstick", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick click", user_path, user_path + "/input/thumbstick/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Up", user_path, user_path + "/input/thumbstick/dpad_up", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Down", user_path, user_path + "/input/thumbstick/dpad_down", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Left", user_path, user_path + "/input/thumbstick/dpad_left", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Right", user_path, user_path + "/input/thumbstick/dpad_right", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad", user_path, user_path + "/input/trackpad", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad click", user_path, user_path + "/input/trackpad/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad touch", user_path, user_path + "/input/trackpad/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad Dpad Up", user_path, user_path + "/input/trackpad/dpad_up", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad Dpad Down", user_path, user_path + "/input/trackpad/dpad_down", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad Dpad Left", user_path, user_path + "/input/trackpad/dpad_left", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad Dpad Right", user_path, user_path + "/input/trackpad/dpad_right", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trackpad Dpad Center", user_path, user_path + "/input/trackpad/dpad_center", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Haptic output", user_path, user_path + "/output/haptic", empty_str, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}
	}

	{ // MSFT Hand interaction profile, also supported by other headsets
		const String profile_path = "/interaction_profiles/microsoft/hand_interaction";
		p_interaction_profile_metadata->register_interaction_profile("MSFT Hand interaction", profile_path, XR_MSFT_HAND_INTERACTION_EXTENSION_NAME);
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Pinch pose", user_path, user_path + "/input/pinch_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Poke pose", user_path, user_path + "/input/poke_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", ext_palm, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Select (pinch)", user_path, user_path + "/input/select/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze (grab)", user_path, user_path + "/input/squeeze/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
		}
	}
}
