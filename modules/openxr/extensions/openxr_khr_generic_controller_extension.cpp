/**************************************************************************/
/*  openxr_khr_generic_controller_extension.cpp                           */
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

#include "openxr_khr_generic_controller_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"
#include "../openxr_api.h"

HashMap<String, bool *> OpenXRKHRGenericController::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	request_extensions[XR_KHR_GENERIC_CONTROLLER_EXTENSION_NAME] = &generic_controller_ext;

	return request_extensions;
}

bool OpenXRKHRGenericController::is_available() const {
	return generic_controller_ext;
}

void OpenXRKHRGenericController::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	{ // KHR Generic controller
		const String profile_path = "/interaction_profiles/khr/generic_controller";
		const String empty_ext;
		const String dpad_ext = XR_EXT_DPAD_BINDING_EXTENSION_NAME;
		const String palm_ext = XR_EXT_PALM_POSE_EXTENSION_NAME "," XR_KHR_MAINTENANCE1_EXTENSION_NAME "," XR_OPENXR_1_1_NAME;
		const String hand_interaction_ext = XR_EXT_HAND_INTERACTION_EXTENSION_NAME;
		const String name_primary_click = "Primary click";
		const String name_secondary_click = "Secondary click";
		const String name_thumbstick = "Thumbstick";
		const String name_thumbstick_click = "Thumbstick click";
		const String name_thumbstick_dpad_up = "Thumbstick Dpad Up";
		const String name_thumbstick_dpad_down = "Thumbstick Dpad Down";
		const String name_thumbstick_dpad_left = "Thumbstick Dpad Left";
		const String name_thumbstick_dpad_right = "Thumbstick Dpad Right";
		const String name_squeeze = "Squeeze";
		const String name_trigger = "Trigger";
		const String name_grip_pose = "Grip pose";
		const String name_grip_surface_pose = "Grip surface pose";
		const String name_aim_pose = "Aim pose";
		const String name_pinch_pose = "Pinch pose";
		const String name_poke_pose = "Poke pose";
		const String name_haptic_output = "Haptic output";
		p_interaction_profile_metadata->register_interaction_profile("Generic controller", profile_path, XR_KHR_GENERIC_CONTROLLER_EXTENSION_NAME);
		for (const char *user_path_cstr : { "/user/hand/left", "/user/hand/right" }) {
			const String user_path = user_path_cstr;
			p_interaction_profile_metadata->register_io_path(profile_path, name_primary_click, user_path, user_path + "/input/primary/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_secondary_click, user_path, user_path + "/input/secondary/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick, user_path, user_path + "/input/thumbstick", empty_ext, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_click, user_path, user_path + "/input/thumbstick/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_up, user_path, user_path + "/input/thumbstick/dpad_up", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_down, user_path, user_path + "/input/thumbstick/dpad_down", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_left, user_path, user_path + "/input/thumbstick/dpad_left", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_right, user_path, user_path + "/input/thumbstick/dpad_right", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_squeeze, user_path, user_path + "/input/squeeze/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trigger, user_path, user_path + "/input/trigger/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, name_grip_pose, user_path, user_path + "/input/grip/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, name_grip_surface_pose, user_path, user_path + "/input/grip_surface/pose", palm_ext, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, name_aim_pose, user_path, user_path + "/input/aim/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, name_pinch_pose, user_path, user_path + "/input/pinch_ext/pose", hand_interaction_ext, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, name_poke_pose, user_path, user_path + "/input/poke_ext/pose", hand_interaction_ext, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, name_haptic_output, user_path, user_path + "/output/haptic", empty_ext, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}
	}
}
