/**************************************************************************/
/*  openxr_htc_vive_tracker_extension.cpp                                 */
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

#include "openxr_htc_vive_tracker_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"

#include "core/string/print_string.h"

HashMap<String, bool *> OpenXRHTCViveTrackerExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	request_extensions[XR_HTCX_VIVE_TRACKER_INTERACTION_EXTENSION_NAME] = &available;

	return request_extensions;
}

PackedStringArray OpenXRHTCViveTrackerExtension::get_suggested_tracker_names() {
	PackedStringArray arr = {
		"/user/vive_tracker_htcx/role/handheld_object",
		"/user/vive_tracker_htcx/role/left_foot",
		"/user/vive_tracker_htcx/role/right_foot",
		"/user/vive_tracker_htcx/role/left_shoulder",
		"/user/vive_tracker_htcx/role/right_shoulder",
		"/user/vive_tracker_htcx/role/left_elbow",
		"/user/vive_tracker_htcx/role/right_elbow",
		"/user/vive_tracker_htcx/role/left_knee",
		"/user/vive_tracker_htcx/role/right_knee",
		"/user/vive_tracker_htcx/role/waist",
		"/user/vive_tracker_htcx/role/chest",
		"/user/vive_tracker_htcx/role/camera",
		"/user/vive_tracker_htcx/role/keyboard",
		"/user/vive_tracker_htcx/role/left_wrist",
		"/user/vive_tracker_htcx/role/right_wrist",
		"/user/vive_tracker_htcx/role/left_ankle",
		"/user/vive_tracker_htcx/role/right_ankle",
	};
	return arr;
}

bool OpenXRHTCViveTrackerExtension::is_available() {
	return available;
}

void OpenXRHTCViveTrackerExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	const String vive_tracker_ext = XR_HTCX_VIVE_TRACKER_INTERACTION_EXTENSION_NAME;
	// register_top_level_path("Handheld object tracker", "/user/vive_tracker_htcx/role/handheld_object", XR_HTCX_VIVE_TRACKER_INTERACTION_EXTENSION_NAME);
	p_interaction_profile_metadata->register_top_level_path("Left foot tracker", "/user/vive_tracker_htcx/role/left_foot", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Right foot tracker", "/user/vive_tracker_htcx/role/right_foot", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Left shoulder tracker", "/user/vive_tracker_htcx/role/left_shoulder", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Right shoulder tracker", "/user/vive_tracker_htcx/role/right_shoulder", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Left elbow tracker", "/user/vive_tracker_htcx/role/left_elbow", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Right elbow tracker", "/user/vive_tracker_htcx/role/right_elbow", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Left knee tracker", "/user/vive_tracker_htcx/role/left_knee", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Right knee tracker", "/user/vive_tracker_htcx/role/right_knee", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Waist tracker", "/user/vive_tracker_htcx/role/waist", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Chest tracker", "/user/vive_tracker_htcx/role/chest", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Camera tracker", "/user/vive_tracker_htcx/role/camera", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Keyboard tracker", "/user/vive_tracker_htcx/role/keyboard", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Left wrist tracker", "/user/vive_tracker_htcx/role/left_wrist", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Right wrist tracker", "/user/vive_tracker_htcx/role/right_wrist", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Left ankle tracker", "/user/vive_tracker_htcx/role/left_ankle", vive_tracker_ext);
	p_interaction_profile_metadata->register_top_level_path("Right ankle tracker", "/user/vive_tracker_htcx/role/right_ankle", vive_tracker_ext);

	{ // HTC Vive tracker
		// Interestingly enough trackers don't have buttons or inputs, yet these are defined in the spec.
		// I think this can be supported through attachments on the trackers.
		const String profile_path = "/interaction_profiles/htc/vive_tracker_htcx";
		const String dpad_ext = XR_EXT_DPAD_BINDING_EXTENSION_NAME;
		const String empty_ext;
		const String name_grip_pose = "Grip pose";
		const String name_menu_click = "Menu click";
		const String name_trigger = "Trigger";
		const String name_trigger_click = "Trigger click";
		const String name_squeeze_click = "Squeeze click";
		const String name_trackpad = "Trackpad";
		const String name_trackpad_click = "Trackpad click";
		const String name_trackpad_touch = "Trackpad touch";
		const String name_trackpad_dpad_up = "Trackpad Dpad Up";
		const String name_trackpad_dpad_down = "Trackpad Dpad Down";
		const String name_trackpad_dpad_left = "Trackpad Dpad Left";
		const String name_trackpad_dpad_right = "Trackpad Dpad Right";
		const String name_trackpad_dpad_center = "Trackpad Dpad Center";
		const String name_haptic_output = "Haptic output";
		p_interaction_profile_metadata->register_interaction_profile("HTC Vive tracker", profile_path, vive_tracker_ext);
		for (const char *user_path_cstr : {
					 /* "/user/vive_tracker_htcx/role/handheld_object", */
					 "/user/vive_tracker_htcx/role/left_foot",
					 "/user/vive_tracker_htcx/role/right_foot",
					 "/user/vive_tracker_htcx/role/left_shoulder",
					 "/user/vive_tracker_htcx/role/right_shoulder",
					 "/user/vive_tracker_htcx/role/left_elbow",
					 "/user/vive_tracker_htcx/role/right_elbow",
					 "/user/vive_tracker_htcx/role/left_knee",
					 "/user/vive_tracker_htcx/role/right_knee",
					 "/user/vive_tracker_htcx/role/waist",
					 "/user/vive_tracker_htcx/role/chest",
					 "/user/vive_tracker_htcx/role/camera",
					 "/user/vive_tracker_htcx/role/keyboard",
					 "/user/vive_tracker_htcx/role/left_wrist",
					 "/user/vive_tracker_htcx/role/right_wrist",
					 "/user/vive_tracker_htcx/role/left_ankle",
					 "/user/vive_tracker_htcx/role/right_ankle",
			 }) {
			const String user_path = user_path_cstr;
			p_interaction_profile_metadata->register_io_path(profile_path, name_grip_pose, user_path, user_path + "/input/grip/pose", empty_ext, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, name_menu_click, user_path, user_path + "/input/menu/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trigger, user_path, user_path + "/input/trigger/value", empty_ext, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trigger_click, user_path, user_path + "/input/trigger/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_squeeze_click, user_path, user_path + "/input/squeeze/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad, user_path, user_path + "/input/trackpad", empty_ext, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_click, user_path, user_path + "/input/trackpad/click", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_touch, user_path, user_path + "/input/trackpad/touch", empty_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_up, user_path, user_path + "/input/trackpad/dpad_up", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_down, user_path, user_path + "/input/trackpad/dpad_down", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_left, user_path, user_path + "/input/trackpad/dpad_left", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_right, user_path, user_path + "/input/trackpad/dpad_right", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, name_trackpad_dpad_center, user_path, user_path + "/input/trackpad/dpad_center", dpad_ext, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, name_haptic_output, user_path, user_path + "/output/haptic", empty_ext, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}
	}
}

bool OpenXRHTCViveTrackerExtension::on_event_polled(const XrEventDataBuffer &event) {
	switch (event.type) {
		case XR_TYPE_EVENT_DATA_VIVE_TRACKER_CONNECTED_HTCX: {
			// Investigate if we need to do more here
			print_verbose("OpenXR EVENT: VIVE tracker connected");

			return true;
		} break;
		default: {
			return false;
		} break;
	}
}
