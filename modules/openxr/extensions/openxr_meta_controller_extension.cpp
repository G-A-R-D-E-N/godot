/**************************************************************************/
/*  openxr_meta_controller_extension.cpp                                  */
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

#include "openxr_meta_controller_extension.h"

#include "../action_map/openxr_interaction_profile_metadata.h"
#include "../openxr_api.h"

const char *touch_controller = "/interaction_profiles/oculus/touch_controller";
const char *touch_pro_controller = "/interaction_profiles/meta/touch_pro_controller";
const char *touch_plus_controller = "/interaction_profiles/meta/touch_plus_controller";
const char *rift_cv1_controller = "/interaction_profiles/meta/touch_controller_rift_cv1";
const char *quest1_rift_s_controller = "/interaction_profiles/meta/touch_controller_quest_1_rift_s";
const char *quest2_controller = "/interaction_profiles/meta/touch_controller_quest_2";

// Vendor extension paths (promoted)
const char *touch_controller_pro_fb = "/interaction_profiles/facebook/touch_controller_pro";
const char *touch_controller_plus_fb = "/interaction_profiles/facebook/touch_controller_plus";
const char *touch_controller_plus_meta = "/interaction_profiles/meta/touch_controller_plus";

HashMap<String, bool *> OpenXRMetaControllerExtension::get_requested_extensions(XrVersion p_version) {
	HashMap<String, bool *> request_extensions;

	if (p_version < XR_API_VERSION_1_1_0) {
		// Extensions where promoted in OpenXR 1.1, only include it in OpenXR 1.0.
		request_extensions[XR_FB_TOUCH_CONTROLLER_PRO_EXTENSION_NAME] = &available[META_TOUCH_PRO];
		request_extensions[XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME] = &available[META_TOUCH_PLUS];
	}

	request_extensions[XR_FB_TOUCH_CONTROLLER_PROXIMITY_EXTENSION_NAME] = &available[META_TOUCH_PROXIMITY];

	return request_extensions;
}

bool OpenXRMetaControllerExtension::is_available(MetaControllers p_type) {
	return available[p_type];
}

void OpenXRMetaControllerExtension::on_register_metadata(OpenXRInteractionProfileMetadata *p_interaction_profile_metadata) {
	// Note, we register controllers regardless if they are supported on the current hardware,
	// this allows the editor to configure controllers for other platforms.
	// Unsupported entries will be filtered out of the action map if applicable.

	// OpenXR 1.1 uses various new names for profile and input/output paths.
	// We use these new names in our action map and translate back IF OpenXR 1.1 is not supported.
	p_interaction_profile_metadata->register_profile_rename(touch_controller_pro_fb, touch_pro_controller);
	p_interaction_profile_metadata->register_profile_rename(touch_controller_plus_fb, touch_controller_plus_meta); // This was an incorrect profile path that we need to correct.
	p_interaction_profile_metadata->register_profile_rename(touch_controller_plus_meta, touch_plus_controller);

	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/stylus_fb/force", "/user/hand/left/input/stylus/force");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/stylus_fb/force", "/user/hand/right/input/stylus/force");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/trigger/proximity_fb", "/user/hand/left/input/trigger/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/trigger/proximity_fb", "/user/hand/right/input/trigger/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/output/haptic_trigger_fb", "/user/hand/left/output/haptic_trigger");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/output/haptic_trigger_fb", "/user/hand/right/output/haptic_trigger");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/output/haptic_thumb_fb", "/user/hand/left/output/haptic_thumb");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/output/haptic_thumb_fb", "/user/hand/right/output/haptic_thumb");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/thumb_fb/proximity_fb", "/user/hand/left/input/thumb_resting_surfaces/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/thumb_fb/proximity_fb", "/user/hand/right/input/thumb_resting_surfaces/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/trigger/curl_fb", "/user/hand/left/input/trigger_curl/value");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/trigger/curl_fb", "/user/hand/right/input/trigger_curl/value");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/trigger/slide_fb", "/user/hand/left/input/trigger_slide/value");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/trigger/slide_fb", "/user/hand/right/input/trigger_slide/value");

	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/trigger/proximity_meta", "/user/hand/left/input/trigger/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/trigger/proximity_meta", "/user/hand/right/input/trigger/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/thumb_meta/proximity_meta", "/user/hand/left/input/thumb_resting_surfaces/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/thumb_meta/proximity_meta", "/user/hand/right/input/thumb_resting_surfaces/proximity");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/trigger/curl_meta", "/user/hand/left/input/trigger_curl/value");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/trigger/curl_meta", "/user/hand/right/input/trigger_curl/value");
	p_interaction_profile_metadata->register_path_rename("/user/hand/left/input/trigger/slide_meta", "/user/hand/left/input/trigger_slide/value");
	p_interaction_profile_metadata->register_path_rename("/user/hand/right/input/trigger/slide_meta", "/user/hand/right/input/trigger_slide/value");

	const String empty_str;
	const String left_hand("/user/hand/left");
	const String right_hand("/user/hand/right");
	const String user_paths[2] = { left_hand, right_hand };
	const String ext_proximity(XR_FB_TOUCH_CONTROLLER_PROXIMITY_EXTENSION_NAME);
	const String ext_palm(XR_EXT_PALM_POSE_EXTENSION_NAME "," XR_KHR_MAINTENANCE1_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
	const String ext_hand(XR_EXT_HAND_INTERACTION_EXTENSION_NAME);
	const String ext_dpad(XR_EXT_DPAD_BINDING_EXTENSION_NAME);

	{ // Normal touch controller is part of the core spec and still relies on the XR_FB_touch_controller_proximity extension for these two new paths.
		const String profile_path = touch_controller;
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger proximity", user_path, user_path + "/input/trigger/proximity", ext_proximity, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumb proximity", user_path, user_path + "/input/thumb_resting_surfaces/proximity", ext_proximity, OpenXRAction::OPENXR_ACTION_BOOL);
		}
	}

	{ // Touch controller pro (Quest Pro)
		const String profile_path = touch_pro_controller;
		p_interaction_profile_metadata->register_interaction_profile("Touch controller pro", profile_path, XR_FB_TOUCH_CONTROLLER_PRO_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", ext_palm, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Pinch pose", user_path, user_path + "/input/pinch_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Poke pose", user_path, user_path + "/input/poke_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger", user_path, user_path + "/input/trigger/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger touch", user_path, user_path + "/input/trigger/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger proximity", user_path, user_path + "/input/trigger/proximity", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger curl", user_path, user_path + "/input/trigger_curl/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger slide", user_path, user_path + "/input/trigger_slide/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger force", user_path, user_path + "/input/trigger/force", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze", user_path, user_path + "/input/squeeze/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumb proximity", user_path, user_path + "/input/thumb_resting_surfaces/proximity", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick", user_path, user_path + "/input/thumbstick", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick X", user_path, user_path + "/input/thumbstick/x", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Y", user_path, user_path + "/input/thumbstick/y", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick click", user_path, user_path + "/input/thumbstick/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick touch", user_path, user_path + "/input/thumbstick/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Up", user_path, user_path + "/input/thumbstick/dpad_up", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Down", user_path, user_path + "/input/thumbstick/dpad_down", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Left", user_path, user_path + "/input/thumbstick/dpad_left", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Dpad Right", user_path, user_path + "/input/thumbstick/dpad_right", ext_dpad, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbrest touch", user_path, user_path + "/input/thumbrest/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbrest force", user_path, user_path + "/input/thumbrest/force", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Stylus force", user_path, user_path + "/input/stylus/force", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Haptic output", user_path, user_path + "/output/haptic", empty_str, OpenXRAction::OPENXR_ACTION_HAPTIC);
			p_interaction_profile_metadata->register_io_path(profile_path, "Haptic trigger output", user_path, user_path + "/output/haptic_trigger", empty_str, OpenXRAction::OPENXR_ACTION_HAPTIC);
			p_interaction_profile_metadata->register_io_path(profile_path, "Haptic thumb output", user_path, user_path + "/output/haptic_thumb", empty_str, OpenXRAction::OPENXR_ACTION_HAPTIC);
		}

		p_interaction_profile_metadata->register_io_path(profile_path, "Menu click", left_hand, "/user/hand/left/input/menu/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "System click", right_hand, "/user/hand/right/input/system/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

		p_interaction_profile_metadata->register_io_path(profile_path, "X click", left_hand, "/user/hand/left/input/x/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "X touch", left_hand, "/user/hand/left/input/x/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y click", left_hand, "/user/hand/left/input/y/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y touch", left_hand, "/user/hand/left/input/y/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A click", right_hand, "/user/hand/right/input/a/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A touch", right_hand, "/user/hand/right/input/a/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B click", right_hand, "/user/hand/right/input/b/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B touch", right_hand, "/user/hand/right/input/b/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
	}

	{ // Touch controller plus (Quest 3 + 3S)
		const String profile_path = touch_plus_controller;
		p_interaction_profile_metadata->register_interaction_profile("Touch controller plus", profile_path, XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME "," XR_OPENXR_1_1_NAME);
		for (const String &user_path : user_paths) {
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", ext_palm, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Pinch pose", user_path, user_path + "/input/pinch_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);
			p_interaction_profile_metadata->register_io_path(profile_path, "Poke pose", user_path, user_path + "/input/poke_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);

			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger", user_path, user_path + "/input/trigger/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger touch", user_path, user_path + "/input/trigger/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger proximity", user_path, user_path + "/input/trigger/proximity", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger curl", user_path, user_path + "/input/trigger_curl/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger slide", user_path, user_path + "/input/trigger_slide/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Trigger force", user_path, user_path + "/input/trigger/force", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze", user_path, user_path + "/input/squeeze/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumb proximity", user_path, user_path + "/input/thumb_resting_surfaces/proximity", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick", user_path, user_path + "/input/thumbstick", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick X", user_path, user_path + "/input/thumbstick/x", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
			p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Y", user_path, user_path + "/input/thumbstick/y", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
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
		p_interaction_profile_metadata->register_io_path(profile_path, "X touch", left_hand, "/user/hand/left/input/x/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y click", left_hand, "/user/hand/left/input/y/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "Y touch", left_hand, "/user/hand/left/input/y/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A click", right_hand, "/user/hand/right/input/a/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "A touch", right_hand, "/user/hand/right/input/a/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B click", right_hand, "/user/hand/right/input/b/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		p_interaction_profile_metadata->register_io_path(profile_path, "B touch", right_hand, "/user/hand/right/input/b/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
	}

	{
		// In OpenXR 1.1 we have controller profiles for Meta legacy controllers. They are all the same as the normal touch controller profile.
		const String ext_1_1(XR_OPENXR_1_1_NAME);
		const String legacy_profiles[3] = { rift_cv1_controller, quest1_rift_s_controller, quest2_controller };
		p_interaction_profile_metadata->register_interaction_profile("Touch controller Rift CV1", legacy_profiles[0], ext_1_1);
		p_interaction_profile_metadata->register_interaction_profile("Touch controller Quest 1 or Rift S", legacy_profiles[1], ext_1_1);
		p_interaction_profile_metadata->register_interaction_profile("Touch controller Quest 2", legacy_profiles[2], ext_1_1);

		for (const String &profile_path : legacy_profiles) {
			for (const String &user_path : user_paths) {
				p_interaction_profile_metadata->register_io_path(profile_path, "Grip pose", user_path, user_path + "/input/grip/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
				p_interaction_profile_metadata->register_io_path(profile_path, "Aim pose", user_path, user_path + "/input/aim/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);
				p_interaction_profile_metadata->register_io_path(profile_path, "Grip surface pose", user_path, user_path + "/input/grip_surface/pose", empty_str, OpenXRAction::OPENXR_ACTION_POSE);

				p_interaction_profile_metadata->register_io_path(profile_path, "Pinch pose", user_path, user_path + "/input/pinch_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);
				p_interaction_profile_metadata->register_io_path(profile_path, "Poke pose", user_path, user_path + "/input/poke_ext/pose", ext_hand, OpenXRAction::OPENXR_ACTION_POSE);

				p_interaction_profile_metadata->register_io_path(profile_path, "Trigger", user_path, user_path + "/input/trigger/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
				p_interaction_profile_metadata->register_io_path(profile_path, "Trigger touch", user_path, user_path + "/input/trigger/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

				p_interaction_profile_metadata->register_io_path(profile_path, "Squeeze", user_path, user_path + "/input/squeeze/value", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);

				// Note, unlike the default touch controller interaction profile, these are not dependent on the XR_FB_touch_controller_proximity extension!
				p_interaction_profile_metadata->register_io_path(profile_path, "Trigger proximity", user_path, user_path + "/input/trigger/proximity", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
				p_interaction_profile_metadata->register_io_path(profile_path, "Thumb proximity", user_path, user_path + "/input/thumb_resting_surfaces/proximity", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);

				p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick", user_path, user_path + "/input/thumbstick", empty_str, OpenXRAction::OPENXR_ACTION_VECTOR2);
				p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick X", user_path, user_path + "/input/thumbstick/x", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
				p_interaction_profile_metadata->register_io_path(profile_path, "Thumbstick Y", user_path, user_path + "/input/thumbstick/y", empty_str, OpenXRAction::OPENXR_ACTION_FLOAT);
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
			p_interaction_profile_metadata->register_io_path(profile_path, "X touch", left_hand, "/user/hand/left/input/x/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Y click", left_hand, "/user/hand/left/input/y/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "Y touch", left_hand, "/user/hand/left/input/y/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "A click", right_hand, "/user/hand/right/input/a/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "A touch", right_hand, "/user/hand/right/input/a/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "B click", right_hand, "/user/hand/right/input/b/click", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
			p_interaction_profile_metadata->register_io_path(profile_path, "B touch", right_hand, "/user/hand/right/input/b/touch", empty_str, OpenXRAction::OPENXR_ACTION_BOOL);
		}
	}
}
