/**************************************************************************/
/*  openxr_valve_controller_extension.cpp                                 */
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

#include "openxr_valve_controller_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"
#include "../openxr_api.h"

// Not yet part of the published OpenXR spec
#ifndef XR_VALVE_FRAME_CONTROLLER_INTERACTION_EXTENSION_NAME
#define XR_VALVE_FRAME_CONTROLLER_INTERACTION_EXTENSION_NAME "XR_VALVE_frame_controller_interaction"
#endif

HashMap<String, bool *> OpenXRValveControllerExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	request_extensions[XR_VALVE_FRAME_CONTROLLER_INTERACTION_EXTENSION_NAME] = &available;

	return request_extensions;
}

bool OpenXRValveControllerExtension::is_available() {
	return available;
}

void OpenXRValveControllerExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/bumper/touch", "/user/hand/left/input/shoulder/touch");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/bumper/touch", "/user/hand/right/input/shoulder/touch");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/bumper/click", "/user/hand/left/input/shoulder/click");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/bumper/click", "/user/hand/right/input/shoulder/click");

	{ // Valve Steam Frame controller
		const String profile_path = "/interaction_profiles/valve/frame_controller_valve";
		const String left_hand = "/user/hand/left";
		const String right_hand = "/user/hand/right";
		const String empty_ext;
		const String dpad_ext = XR_EXT_DPAD_BINDING_EXTENSION_NAME;
		const String palm_ext = XR_EXT_PALM_POSE_EXTENSION_NAME "," XR_KHR_MAINTENANCE1_EXTENSION_NAME "," XR_OPENXR_1_1_NAME;
		const String name_grip_pose = "Grip pose";
		const String name_aim_pose = "Aim pose";
		const String name_grip_surface_pose = "Grip surface pose";
		const String name_system_touch = "System touch";
		const String name_system_click = "System click";
		const String name_shoulder_touch = "Shoulder touch";
		const String name_shoulder_click = "Shoulder click";
		const String name_trigger = "Trigger";
		const String name_trigger_touch = "Trigger touch";
		const String name_trigger_click = "Trigger click";
		const String name_squeeze = "Squeeze";
		const String name_squeeze_touch = "Squeeze touch";
		const String name_squeeze_click = "Squeeze click";
		const String name_thumbstick = "Thumbstick";
		const String name_thumbstick_click = "Thumbstick click";
		const String name_thumbstick_touch = "Thumbstick touch";
		const String name_thumbstick_dpad_up = "Thumbstick Dpad Up";
		const String name_thumbstick_dpad_down = "Thumbstick Dpad Down";
		const String name_thumbstick_dpad_left = "Thumbstick Dpad Left";
		const String name_thumbstick_dpad_right = "Thumbstick Dpad Right";
		const String name_haptic_output = "Haptic output";
		p_interaction_profile_metadata->register_interaction_profile("Valve Steam Frame controller", profile_path, XR_VALVE_FRAME_CONTROLLER_INTERACTION_EXTENSION_NAME);
		const String hand_paths[2] = { left_hand, right_hand };
		for (const String &user_path : hand_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, name_grip_pose, user_path, user_path + "/input/grip/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, name_aim_pose, user_path, user_path + "/input/aim/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, name_grip_surface_pose, user_path, user_path + "/input/grip_surface/pose", palm_ext, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, name_system_touch, user_path, user_path + "/input/system/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_system_click, user_path, user_path + "/input/system/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_shoulder_touch, user_path, user_path + "/input/shoulder/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_shoulder_click, user_path, user_path + "/input/shoulder/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_trigger, user_path, user_path + "/input/trigger/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trigger_touch, user_path, user_path + "/input/trigger/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trigger_click, user_path, user_path + "/input/trigger/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_squeeze, user_path, user_path + "/input/squeeze/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, name_squeeze_touch, user_path, user_path + "/input/squeeze/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_squeeze_click, user_path, user_path + "/input/squeeze/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick, user_path, user_path + "/input/thumbstick", empty_ext, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_click, user_path, user_path + "/input/thumbstick/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_touch, user_path, user_path + "/input/thumbstick/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_up, user_path, user_path + "/input/thumbstick/dpad_up", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_down, user_path, user_path + "/input/thumbstick/dpad_down", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_left, user_path, user_path + "/input/thumbstick/dpad_left", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_thumbstick_dpad_right, user_path, user_path + "/input/thumbstick/dpad_right", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_haptic_output, user_path, user_path + "/output/haptic", empty_ext, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}

		p_interaction_profile_metadata->register_io_path(profile_path, "Menu touch", right_hand, "/user/hand/right/input/menu/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Menu click", right_hand, "/user/hand/right/input/menu/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, "View touch", left_hand, "/user/hand/left/input/view/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "View click", left_hand, "/user/hand/left/input/view/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, "A touch", right_hand, "/user/hand/right/input/a/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A click", right_hand, "/user/hand/right/input/a/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B touch", right_hand, "/user/hand/right/input/b/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B click", right_hand, "/user/hand/right/input/b/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "X touch", right_hand, "/user/hand/right/input/x/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "X click", right_hand, "/user/hand/right/input/x/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y touch", right_hand, "/user/hand/right/input/y/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y click", right_hand, "/user/hand/right/input/y/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Up touch", left_hand, "/user/hand/left/input/dpad_up/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Up click", left_hand, "/user/hand/left/input/dpad_up/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Left touch", left_hand, "/user/hand/left/input/dpad_left/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Left click", left_hand, "/user/hand/left/input/dpad_left/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Down touch", left_hand, "/user/hand/left/input/dpad_down/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Down click", left_hand, "/user/hand/left/input/dpad_down/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Right touch", left_hand, "/user/hand/left/input/dpad_right/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Dpad Right click", left_hand, "/user/hand/left/input/dpad_right/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	}
}
