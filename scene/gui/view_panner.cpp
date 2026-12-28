/**************************************************************************/
/*  view_panner.cpp                                                       */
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

#include "view_panner.h"

#include "core/input/input.h"
#include "core/input/shortcut.h"
#include "core/os/keyboard.h"
#include "scene/main/viewport.h"

bool ViewPanner::gui_input(const Ref<InputEvent> &p_event, Rect2 p_canvas_rect) {
	if (const InputEventMouseButton *mb = Object::cast_to<const InputEventMouseButton>(p_event.ptr())) {
		const MouseButton button_index = mb->get_button_index();
		const bool pressed = mb->is_pressed();
		const bool ctrl_pressed = mb->is_ctrl_pressed();
		Vector2 scroll_vec = Vector2((button_index == MouseButton::WHEEL_RIGHT) - (button_index == MouseButton::WHEEL_LEFT), (button_index == MouseButton::WHEEL_DOWN) - (button_index == MouseButton::WHEEL_UP));
		// Moving the scroll wheel sends two events: one with pressed as true,
		// and one with pressed as false. Make sure we only process one of them.
		if (scroll_vec != Vector2() && pressed) {
			if (control_scheme == SCROLL_PANS) {
				if (ctrl_pressed) {
					if (scroll_vec.y != 0) {
						// Compute the zoom factor.
						const float factor = mb->get_factor();
						float zoom_factor = factor <= 0 ? 1.0 : factor;
						zoom_factor = ((scroll_zoom_factor - 1.0) * zoom_factor) + 1.0;
						float zoom = scroll_vec.y > 0 ? 1.0 / scroll_zoom_factor : scroll_zoom_factor;
						zoom_callback.call(zoom, mb->get_position(), p_event);
						return true;
					}
				} else {
					Vector2 panning = scroll_vec * mb->get_factor();
					if (pan_axis == PAN_AXIS_HORIZONTAL) {
						panning = Vector2(panning.x + panning.y, 0);
					} else if (pan_axis == PAN_AXIS_VERTICAL) {
						panning = Vector2(0, panning.x + panning.y);
					} else if (mb->is_shift_pressed()) {
						panning = Vector2(panning.y, panning.x);
					}
					pan_callback.call(-panning * scroll_speed, p_event);
					return true;
				}
			} else {
				if (ctrl_pressed) {
					Vector2 panning = scroll_vec * mb->get_factor();
					if (pan_axis == PAN_AXIS_HORIZONTAL) {
						panning = Vector2(panning.x + panning.y, 0);
					} else if (pan_axis == PAN_AXIS_VERTICAL) {
						panning = Vector2(0, panning.x + panning.y);
					} else if (mb->is_shift_pressed()) {
						panning = Vector2(panning.y, panning.x);
					}
					pan_callback.call(-panning * scroll_speed, p_event);
					return true;
				} else if (!mb->is_shift_pressed() && scroll_vec.y != 0) {
					// Compute the zoom factor.
					const float factor = mb->get_factor();
					float zoom_factor = factor <= 0 ? 1.0 : factor;
					zoom_factor = ((scroll_zoom_factor - 1.0) * zoom_factor) + 1.0;
					float zoom = scroll_vec.y > 0 ? 1.0 / scroll_zoom_factor : scroll_zoom_factor;
					zoom_callback.call(zoom, mb->get_position(), p_event);
					return true;
				}
			}
		}

		// Alt is not used for button presses, so ignore it.
		if (mb->is_alt_pressed()) {
			return false;
		}

		drag_type = DragType::DRAG_TYPE_NONE;

		bool is_drag_zoom_event = button_index == MouseButton::MIDDLE && ctrl_pressed;

		if (is_drag_zoom_event) {
			if (pressed) {
				drag_type = DragType::DRAG_TYPE_ZOOM;
				drag_zoom_position = mb->get_position();
			}
			return true;
		}

		bool is_drag_pan_event = button_index == MouseButton::MIDDLE ||
				(enable_rmb && button_index == MouseButton::RIGHT) ||
				(!simple_panning_enabled && button_index == MouseButton::LEFT && is_panning()) ||
				(force_drag && button_index == MouseButton::LEFT);

		if (is_drag_pan_event) {
			if (pressed) {
				drag_type = DragType::DRAG_TYPE_PAN;
			}
			return button_index != MouseButton::LEFT || pressed;
		}
		return false;
	}

	if (const InputEventMouseMotion *mm = Object::cast_to<const InputEventMouseMotion>(p_event.ptr())) {
		if (drag_type == DragType::DRAG_TYPE_PAN) {
			Viewport *warped_panning_viewport = (warped_panning_owner ? warped_panning_owner->get_viewport() : nullptr);
			if (warped_panning_viewport && p_canvas_rect.has_area()) {
				pan_callback.call(warped_panning_viewport->wrap_mouse_in_rect(mm->get_relative(), p_canvas_rect), p_event);
			} else {
				pan_callback.call(mm->get_relative(), p_event);
			}
			return true;
		} else if (drag_type == DragType::DRAG_TYPE_ZOOM) {
			float drag_zoom_distance = 0.0;
			if (zoom_style == ZoomStyle::ZOOM_VERTICAL) {
				drag_zoom_distance = mm->get_relative().y;
			} else if (zoom_style == ZoomStyle::ZOOM_HORIZONTAL) {
				drag_zoom_distance = mm->get_relative().x * -1.0; // Needs to be flipped to match the 3D horizontal zoom style.
			}
			float drag_zoom_factor = 1.0 + (drag_zoom_distance * scroll_zoom_factor * drag_zoom_sensitivity_factor);
			zoom_callback.call(drag_zoom_factor, drag_zoom_position, p_event);
			return true;
		}
		return false;
	}

	if (const InputEventMagnifyGesture *magnify_gesture = Object::cast_to<const InputEventMagnifyGesture>(p_event.ptr())) {
		// Zoom gesture
		zoom_callback.call(magnify_gesture->get_factor(), magnify_gesture->get_position(), p_event);
		return true;
	}

	if (const InputEventPanGesture *pan_gesture = Object::cast_to<const InputEventPanGesture>(p_event.ptr())) {
		const Vector2 delta = pan_gesture->get_delta();
		if (pan_gesture->is_ctrl_pressed()) {
			// Zoom gesture.
			float pan_zoom_factor = 1.02f;
			float zoom_direction = delta.x - delta.y;
			if (zoom_direction == 0.f) {
				return true;
			}
			float zoom = zoom_direction < 0 ? 1.0 / pan_zoom_factor : pan_zoom_factor;
			zoom_callback.call(zoom, pan_gesture->get_position(), p_event);
			return true;
		}
		pan_callback.call(-delta, p_event);
		return false;
	}

	if (const InputEventScreenDrag *screen_drag = Object::cast_to<const InputEventScreenDrag>(p_event.ptr())) {
		Input *input = Input::get_singleton();
		if (input->is_emulating_mouse_from_touch() || input->is_emulating_touch_from_mouse()) {
			// This set of events also generates/is generated by
			// InputEventMouseButton/InputEventMouseMotion events which will be processed instead.
		} else {
			pan_callback.call(screen_drag->get_relative(), p_event);
		}
		return false;
	}

	if (const InputEventKey *k = Object::cast_to<const InputEventKey>(p_event.ptr())) {
		if (pan_view_shortcut.is_valid() && pan_view_shortcut->matches_event(p_event)) {
			pan_key_pressed = k->is_pressed();
			if (simple_panning_enabled || Input::get_singleton()->get_mouse_button_mask().has_flag(MouseButtonMask::LEFT)) {
				if (pan_key_pressed) {
					drag_type = DragType::DRAG_TYPE_PAN;
				} else if (drag_type == DragType::DRAG_TYPE_PAN) {
					drag_type = DragType::DRAG_TYPE_NONE;
				}
			}
			return true;
		}
	}

	return false;
}

void ViewPanner::release_pan_key() {
	pan_key_pressed = false;
	if (drag_type == DragType::DRAG_TYPE_PAN) {
		drag_type = DragType::DRAG_TYPE_NONE;
	}
}

void ViewPanner::set_callbacks(Callable p_pan_callback, Callable p_zoom_callback) {
	pan_callback = p_pan_callback;
	zoom_callback = p_zoom_callback;
}

void ViewPanner::set_control_scheme(ControlScheme p_scheme) {
	control_scheme = p_scheme;
}

void ViewPanner::set_enable_rmb(bool p_enable) {
	enable_rmb = p_enable;
}

void ViewPanner::set_pan_shortcut(Ref<Shortcut> p_shortcut) {
	pan_view_shortcut = p_shortcut;
	pan_key_pressed = false;
}

void ViewPanner::set_simple_panning_enabled(bool p_enabled) {
	simple_panning_enabled = p_enabled;
}

void ViewPanner::set_scroll_speed(int p_scroll_speed) {
	ERR_FAIL_COND(p_scroll_speed <= 0);
	scroll_speed = p_scroll_speed;
}

void ViewPanner::set_scroll_zoom_factor(float p_scroll_zoom_factor) {
	ERR_FAIL_COND(p_scroll_zoom_factor <= 1.0);
	scroll_zoom_factor = p_scroll_zoom_factor;
}

void ViewPanner::set_pan_axis(PanAxis p_pan_axis) {
	pan_axis = p_pan_axis;
}

void ViewPanner::set_zoom_style(ZoomStyle p_zoom_style) {
	zoom_style = p_zoom_style;
}

void ViewPanner::setup(ControlScheme p_scheme, Ref<Shortcut> p_shortcut, bool p_simple_panning) {
	set_control_scheme(p_scheme);
	set_pan_shortcut(p_shortcut);
	set_simple_panning_enabled(p_simple_panning);
}

void ViewPanner::setup_warped_panning(Node *p_owner, bool p_allowed) {
	warped_panning_owner = p_allowed ? p_owner : nullptr;
}

bool ViewPanner::is_panning() const {
	return (drag_type == DragType::DRAG_TYPE_PAN) || pan_key_pressed;
}

void ViewPanner::set_force_drag(bool p_force) {
	force_drag = p_force;
}

ViewPanner::ViewPanner() {
	Array inputs = { InputEventKey::create_reference(Key::SPACE) };
	pan_view_shortcut.instantiate();
	pan_view_shortcut->set_events(inputs);
}
