/**************************************************************************/
/*  openxr_ml2_controller_extension.cpp                                   */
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

#include "openxr_ml2_controller_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"
#include "../openxr_api.h"

HashMap<String, bool *> OpenXRML2ControllerExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	if (p_version < XR_API_VERSION_1_1_0) {
		// Extension was promoted in OpenXR 1.1, only include it in OpenXR 1.0.
		request_extensions[XR_ML_ML2_CONTROLLER_INTERACTION_EXTENSION_NAME] = &available;
	}

	return request_extensions;
}

bool OpenXRML2ControllerExtension::is_available() {
	return available;
}

void OpenXRML2ControllerExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	// Magic Leap 2 Controller
	const String profile_path = "/interaction_profiles/ml/ml2_controller";
	const String empty_ext;
	const String dpad_ext = XR_EXT_DPAD_BINDING_EXTENSION_NAME;
	const String name_grip_pose = "Grip pose";
	const String name_aim_pose = "Aim pose";
	const String name_menu_click = "Menu click";
	const String name_trigger = "Trigger";
	const String name_trigger_click = "Trigger click";
	const String name_shoulder_click = "Shoulder click";
	const String name_trackpad_click = "Trackpad click";
	const String name_trackpad_force = "Trackpad force";
	const String name_trackpad_x = "Trackpad X";
	const String name_trackpad_y = "Trackpad Y";
	const String name_trackpad_touch = "Trackpad touch";
	const String name_trackpad_dpad_up = "Trackpad Dpad Up";
	const String name_trackpad_dpad_down = "Trackpad Dpad Down";
	const String name_trackpad_dpad_left = "Trackpad Dpad Left";
	const String name_trackpad_dpad_right = "Trackpad Dpad Right";
	const String name_trackpad_dpad_center = "Trackpad Dpad Center";
	const String name_haptic_output = "Haptic output";
	p_interaction_profile_metadata->register_interaction_profile("Magic Leap 2 controller", profile_path, XR_ML_ML2_CONTROLLER_INTERACTION_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
	for (const char *user_path_cstr : { "/user/hand/left", "/user/hand/right" }) {
		const String user_path = user_path_cstr;
		p_interaction_profile_metadata->register_io_path(profile_path, name_grip_pose, user_path, user_path + "/input/grip/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
		p_interaction_profile_metadata->register_io_path(profile_path, name_aim_pose, user_path, user_path + "/input/aim/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);

		p_interaction_profile_metadata->register_io_path(profile_path, name_menu_click, user_path, user_path + "/input/menu/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trigger, user_path, user_path + "/input/trigger/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trigger_click, user_path, user_path + "/input/trigger/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, name_shoulder_click, user_path, user_path + "/input/shoulder/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_click, user_path, user_path + "/input/trackpad/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_force, user_path, user_path + "/input/trackpad/force", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_x, user_path, user_path + "/input/trackpad/x", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_y, user_path, user_path + "/input/trackpad/y", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_touch, user_path, user_path + "/input/trackpad/touch", empty_ext, OpenXRAction::OPENXR_ACTION_VECTOR2);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_up, user_path, user_path + "/input/trackpad/dpad_up", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_down, user_path, user_path + "/input/trackpad/dpad_down", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_left, user_path, user_path + "/input/trackpad/dpad_left", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_right, user_path, user_path + "/input/trackpad/dpad_right", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_center, user_path, user_path + "/input/trackpad/dpad_center", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, name_haptic_output, user_path, user_path + "/output/haptic", empty_ext, OpenXRAction::OPENXR_ACTION_HAPTIC);
	}
}
