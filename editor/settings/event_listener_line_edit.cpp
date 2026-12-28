/**************************************************************************/
/*  event_listener_line_edit.cpp                                          */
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

#include "event_listener_line_edit.h"

#include "core/input/input_map.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "scene/gui/dialogs.h"
#include "servers/display/accessibility_server.h"

// Maps to 2*axis if value is neg, or 2*axis+1 if value is pos.
static const char *_joy_axis_descriptions[(size_t)JoyAxis::MAX * 2] = {
	TTRC("Left Stick Left, Joystick 0 Left"),
	TTRC("Left Stick Right, Joystick 0 Right"),
	TTRC("Left Stick Up, Joystick 0 Up"),
	TTRC("Left Stick Down, Joystick 0 Down"),
	TTRC("Right Stick Left, Joystick 1 Left"),
	TTRC("Right Stick Right, Joystick 1 Right"),
	TTRC("Right Stick Up, Joystick 1 Up"),
	TTRC("Right Stick Down, Joystick 1 Down"),
	TTRC("Joystick 2 Left"),
	TTRC("Left Trigger, Sony L2, Xbox LT, Joystick 2 Right"),
	TTRC("Joystick 2 Up"),
	TTRC("Right Trigger, Sony R2, Xbox RT, Joystick 2 Down"),
	TTRC("Joystick 3 Left"),
	TTRC("Joystick 3 Right"),
	TTRC("Joystick 3 Up"),
	TTRC("Joystick 3 Down"),
	TTRC("Joystick 4 Left"),
	TTRC("Joystick 4 Right"),
	TTRC("Joystick 4 Up"),
	TTRC("Joystick 4 Down"),
};

String EventListenerLineEdit::get_event_text(const Ref<InputEvent> &p_event, bool p_include_device) {
	ERR_FAIL_COND_V_MSG(p_event.is_null(), String(), "Provided event is not a valid instance of InputEvent");

	String text;
	const InputEvent *ev = p_event.ptr();
	const InputEventKey *key = Object::cast_to<InputEventKey>(ev);
	const InputEventJoypadMotion *jp_motion = key ? nullptr : Object::cast_to<InputEventJoypadMotion>(ev);
	if (key) {
		String mods_text = key->InputEventWithModifiers::as_text();
		if (!mods_text.is_empty()) {
			mods_text += "+";
		}
		if (key->is_command_or_control_autoremap()) {
			if (OS::prefer_meta_over_ctrl()) {
				mods_text = mods_text.replace("Command", "Command/Ctrl");
			} else {
				mods_text = mods_text.replace("Ctrl", "Command/Ctrl");
			}
		}

		const Key keycode = key->get_keycode();
		if (keycode != Key::NONE) {
			text += mods_text + keycode_get_string(keycode);
		}
		const Key phys_keycode = key->get_physical_keycode();
		if (phys_keycode != Key::NONE) {
			if (!text.is_empty()) {
				text += " " + TTR("or") + " ";
			}
			text += mods_text + keycode_get_string(phys_keycode) + " (" + TTR("Physical");
			if (key->get_location() != KeyLocation::UNSPECIFIED) {
				text += " " + key->as_text_location();
			}
			text += ")";
		}
		const Key key_label = key->get_key_label();
		if (key_label != Key::NONE) {
			if (!text.is_empty()) {
				text += " " + TTR("or") + " ";
			}
			text += mods_text + keycode_get_string(key_label) + " (" + TTR("Unicode") + ")";
		}

		if (text.is_empty()) {
			text = "(" + TTR("unset") + ")";
		}
	} else if (!jp_motion) {
		text = p_event->as_text();
	}

	if (jp_motion) {
		// Joypad motion events will display slightly differently than what the event->as_text() provides. See #43660.
		const JoyAxis axis = jp_motion->get_axis();
		const float axis_value = jp_motion->get_axis_value();
		String desc;
		if (axis < JoyAxis::MAX) {
			desc = TTR(_joy_axis_descriptions[2 * (size_t)axis + (axis_value < 0 ? 0 : 1)]);
		} else {
			desc = TTR("Unknown Joypad Axis");
		}

		// TRANSLATORS: %d is the axis number, the first %s is either "-" or "+", and the second %s is the description of the axis.
		text = vformat(TTR("Joypad Axis %d %s (%s)"), (int64_t)axis, axis_value < 0 ? "-" : "+", desc);
	}
	if (p_include_device && !key && (jp_motion || Object::cast_to<InputEventMouse>(ev) || Object::cast_to<InputEventJoypadButton>(ev))) {
		String device_string = get_device_string(p_event->get_device());
		text += vformat(" - %s", device_string);
	}

	return text;
}

String EventListenerLineEdit::get_device_string(int p_device) {
	if (p_device == InputMap::ALL_DEVICES) {
		return TTR("All Devices");
	}
	return TTR("Device") + " " + itos(p_device);
}

bool EventListenerLineEdit::_is_event_allowed(const Ref<InputEvent> &p_event) const {
	const InputEvent *ev = p_event.ptr();
	return ((allowed_input_types & INPUT_MOUSE_BUTTON) && Object::cast_to<InputEventMouseButton>(ev)) ||
			((allowed_input_types & INPUT_KEY) && Object::cast_to<InputEventKey>(ev)) ||
			((allowed_input_types & INPUT_JOY_BUTTON) && Object::cast_to<InputEventJoypadButton>(ev)) ||
			((allowed_input_types & INPUT_JOY_MOTION) && Object::cast_to<InputEventJoypadMotion>(ev));
}

void EventListenerLineEdit::gui_input(const Ref<InputEvent> &p_event) {
	const InputEvent *ev = p_event.ptr();
	if (Object::cast_to<InputEventMouseMotion>(ev)) {
		LineEdit::gui_input(p_event);
		return;
	}

	// Allow mouse button click on the clear button without being treated as an event.
	const InputEventMouseButton *b = Object::cast_to<InputEventMouseButton>(ev);
	if (b && _is_over_clear_button(b->get_position())) {
		LineEdit::gui_input(p_event);
		return;
	}

	// First event will be an event which is used to focus this control - i.e. a mouse click, or a tab press.
	// Ignore the first one so that clicking into the LineEdit does not override the current event.
	// Ignore is reset to true when the control is unfocused.
	// This class also specially handles grab_focus() calls.
	if (ignore_next_event) {
		ignore_next_event = false;
		return;
	}

	Ref<InputEvent> event_to_check = p_event;

	// Allow releasing focus by holding "ui_cancel" action.
	const uint64_t hold_to_unfocus_timeout = 3000;
	if (p_event->is_action_pressed(SNAME("ui_cancel"), true, true)) {
		const uint64_t now = OS::get_singleton()->get_ticks_msec();
		if ((now - hold_next) < hold_to_unfocus_timeout) {
			hold_next = 0;
			Control *next = find_next_valid_focus();
			next->grab_focus();
		} else {
			hold_next = now;
			hold_event = p_event;
		}
		accept_event();
		return;
	}
	if (p_event->is_action_released(SNAME("ui_cancel"), true)) {
		event_to_check = hold_event;
		hold_next = 0;
		hold_event = Ref<InputEvent>();
	}

	accept_event();
	if (event_to_check.is_null() || !event_to_check->is_pressed() || event_to_check->is_echo() || event_to_check->is_match(event) || !_is_event_allowed(event_to_check)) {
		return;
	}

	event = event_to_check;
	set_text(get_event_text(event, false));
	emit_signal(SNAME("event_changed"), event);
}

void EventListenerLineEdit::_on_text_changed(const String &p_text) {
	if (p_text.is_empty()) {
		clear_event();
	}
}

Ref<InputEvent> EventListenerLineEdit::get_event() const {
	return event;
}

void EventListenerLineEdit::clear_event() {
	if (event.is_valid()) {
		event = Ref<InputEvent>();
		set_text("");
		emit_signal(SNAME("event_changed"), event);
	}
}

void EventListenerLineEdit::set_allowed_input_types(int p_type_masks) {
	allowed_input_types = p_type_masks;
}

int EventListenerLineEdit::get_allowed_input_types() const {
	return allowed_input_types;
}

void EventListenerLineEdit::grab_focus() {
	// If we grab focus through code, we don't need to ignore the first event!
	ignore_next_event = false;
	Control::grab_focus();
}

void EventListenerLineEdit::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ACCESSIBILITY_UPDATE: {
			RID ae = get_accessibility_element();
			ERR_FAIL_COND(ae.is_null());

			AccessibilityServer::get_singleton()->update_set_extra_info(ae, vformat(TTR("Listening for Input. Hold %s to release focus."), InputMap::get_singleton()->get_action_description("ui_cancel")));
		} break;

		case NOTIFICATION_THEME_CHANGED: {
			set_right_icon(get_editor_theme_icon(SNAME("Keyboard")));
		} break;

		case NOTIFICATION_ENTER_TREE: {
			connect(SceneStringName(text_changed), callable_mp(this, &EventListenerLineEdit::_on_text_changed));
			set_clear_button_enabled(true);
		} break;

		case NOTIFICATION_FOCUS_ENTER: {
			AcceptDialog *dialog = Object::cast_to<AcceptDialog>(get_window());
			if (dialog) {
				dialog->set_close_on_escape(false);
			}

			set_placeholder(TTRC("Listening for Input"));
		} break;

		case NOTIFICATION_FOCUS_EXIT: {
			AcceptDialog *dialog = Object::cast_to<AcceptDialog>(get_window());
			if (dialog) {
				dialog->set_close_on_escape(true);
			}

			ignore_next_event = true;
			set_placeholder(TTRC("Filter by Event"));
		} break;
	}
}

void EventListenerLineEdit::_bind_methods() {
	// `event` is either null or a valid InputEvent that is pressed and non-echo.
	ADD_SIGNAL(MethodInfo("event_changed", PropertyInfo(Variant::OBJECT, "event", PROPERTY_HINT_RESOURCE_TYPE, InputEvent::get_class_static())));
}

EventListenerLineEdit::EventListenerLineEdit() {
	set_caret_blink_enabled(false);
	set_placeholder(TTRC("Filter by Event"));
}
