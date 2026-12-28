/**************************************************************************/
/*  openxr_mxink_extension.cpp                                            */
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

#include "openxr_mxink_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"

// Not in base XR libs needs def
#define XR_LOGITECH_MX_INK_STYLUS_INTERACTION_EXTENSION_NAME "XR_LOGITECH_mx_ink_stylus_interaction"

HashMap<String, bool *> OpenXRMxInkExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	request_extensions[XR_LOGITECH_MX_INK_STYLUS_INTERACTION_EXTENSION_NAME] = &available;

	return request_extensions;
}

bool OpenXRMxInkExtension::is_available() {
	return available;
}

void OpenXRMxInkExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	// Logitech MX Ink Stylus
	const String profile_path = "/interaction_profiles/logitech/mx_ink_stylus_logitech";
	const String left_hand = "/user/hand/left";
	const String right_hand = "/user/hand/right";
	const String empty_ext;
	const String name_tip_force = "Tip Force";
	const String name_middle_force = "Middle force";
	const String name_front_click = "Front click";
	const String name_front_double = "Front double";
	const String name_back_click = "Back click";
	const String name_back_double = "Back double";
	const String name_system_click = "System click";
	const String name_docked = "Docked";
	const String name_grip_pose = "Grip pose";
	const String name_aim_pose = "Aim pose";
	const String name_tip_pose = "Tip pose";
	const String name_haptic_output = "Haptic output";
	p_interaction_profile_metadata->register_interaction_profile("Logitech MX Ink Stylus", profile_path, XR_LOGITECH_MX_INK_STYLUS_INTERACTION_EXTENSION_NAME);

	p_interaction_profile_metadata->register_io_path(profile_path, name_tip_force, left_hand, "/user/hand/left/input/tip_logitech/force", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
	p_interaction_profile_metadata->register_io_path(profile_path, name_middle_force, left_hand, "/user/hand/left/input/cluster_middle_logitech/force", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
	p_interaction_profile_metadata->register_io_path(profile_path, name_front_click, left_hand, "/user/hand/left/input/cluster_front_logitech/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_front_double, left_hand, "/user/hand/left/input/cluster_front_logitech/double_tap_logitech", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_back_click, left_hand, "/user/hand/left/input/cluster_back_logitech/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_back_double, left_hand, "/user/hand/left/input/cluster_back_logitech/double_tap_logitech", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_system_click, left_hand, "/user/hand/left/input/system/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_docked, left_hand, "/user/hand/left/input/dock_logitech/docked_logitech", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_grip_pose, left_hand, "/user/hand/left/input/grip/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
	p_interaction_profile_metadata->register_io_path(profile_path, name_aim_pose, left_hand, "/user/hand/left/input/aim/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
	p_interaction_profile_metadata->register_io_path(profile_path, name_tip_pose, left_hand, "/user/hand/left/input/tip_logitech/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);

	p_interaction_profile_metadata->register_io_path(profile_path, name_tip_force, right_hand, "/user/hand/right/input/tip_logitech/force", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
	p_interaction_profile_metadata->register_io_path(profile_path, name_middle_force, right_hand, "/user/hand/right/input/cluster_middle_logitech/force", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
	p_interaction_profile_metadata->register_io_path(profile_path, name_front_click, right_hand, "/user/hand/right/input/cluster_front_logitech/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_front_double, right_hand, "/user/hand/right/input/cluster_front_logitech/double_tap_logitech", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_back_click, right_hand, "/user/hand/right/input/cluster_back_logitech/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_back_double, right_hand, "/user/hand/right/input/cluster_back_logitech/double_tap_logitech", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_system_click, right_hand, "/user/hand/right/input/system/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_docked, right_hand, "/user/hand/right/input/dock_logitech/docked_logitech", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
	p_interaction_profile_metadata->register_io_path(profile_path, name_grip_pose, right_hand, "/user/hand/right/input/grip/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
	p_interaction_profile_metadata->register_io_path(profile_path, name_aim_pose, right_hand, "/user/hand/right/input/aim/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);
	p_interaction_profile_metadata->register_io_path(profile_path, name_tip_pose, right_hand, "/user/hand/right/input/tip_logitech/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);

	p_interaction_profile_metadata->register_io_path(profile_path, name_haptic_output, left_hand, "/user/hand/left/output/haptic", empty_ext, OpenXRAction::OPENXR_ACTION_HAPTIC);
	p_interaction_profile_metadata->register_io_path(profile_path, name_haptic_output, right_hand, "/user/hand/right/output/haptic", empty_ext, OpenXRAction::OPENXR_ACTION_HAPTIC);
}
