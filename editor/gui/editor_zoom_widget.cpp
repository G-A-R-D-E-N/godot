/**************************************************************************/
/*  editor_zoom_widget.cpp                                                */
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

#include "editor_zoom_widget.h"

#include "core/input/input.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/keyboard.h"
#include "core/string/string_name.h"
#include "core/string/translation_server.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_scale.h"

void EditorZoomWidget::_update_zoom_label() {
	const String &lang = _get_locale();
	TranslationServer *ts = TranslationServer::get_singleton();
	const float scale = MAX(1.0f, EDSCALE);

	String zoom_text;
	if (zoom >= 10) {
		zoom_text = ts->format_number(rtos(Math::round((zoom / scale) * 100)), lang);
	} else {
		zoom_text = ts->format_number(rtos(Math::snapped((zoom / scale) * 100, (zoom >= 0.1) ? 0.1 : 0.01)), lang);
	}
	zoom_text += " " + ts->get_percent_sign(lang);
	zoom_reset->set_text(zoom_text);
}

void EditorZoomWidget::_button_zoom_by(int p_direction) {
	bool by_integer = Input::get_singleton()->is_key_pressed(Key::ALT);
	// Integer mode steps one scaling factor at a time.
	set_zoom_by_increments(p_direction * (by_integer ? 1 : 6), by_integer);
	emit_signal(SNAME("zoom_changed"), zoom);
}

void EditorZoomWidget::_button_zoom_minus() {
	_button_zoom_by(-1);
}

void EditorZoomWidget::_button_zoom_reset() {
	set_zoom(1.0 * MAX(1, EDSCALE));
	emit_signal(SNAME("zoom_changed"), zoom);
}

void EditorZoomWidget::_button_zoom_plus() {
	_button_zoom_by(1);
}

float EditorZoomWidget::get_zoom() {
	return zoom;
}

void EditorZoomWidget::set_zoom(float p_zoom) {
	float new_zoom = CLAMP(p_zoom, min_zoom, max_zoom);
	if (zoom != new_zoom) {
		zoom = new_zoom;
		_update_zoom_label();
	}
}

float EditorZoomWidget::get_min_zoom() {
	return min_zoom;
}

float EditorZoomWidget::get_max_zoom() {
	return max_zoom;
}

void EditorZoomWidget::setup_zoom_limits(float p_min, float p_max) {
	ERR_FAIL_COND(p_min < 0 || p_min > p_max);

	min_zoom = p_min;
	max_zoom = p_max;

	if (zoom > max_zoom) {
		set_zoom(max_zoom);
		emit_signal(SNAME("zoom_changed"), zoom);
	} else if (zoom < min_zoom) {
		set_zoom(min_zoom);
		emit_signal(SNAME("zoom_changed"), zoom);
	}
}

void EditorZoomWidget::set_zoom_by_increments(int p_increment_count, bool p_integer_only) {
	if (!p_integer_only && (zoom < CMP_EPSILON || p_increment_count == 0)) {
		return;
	}

	const float scale = MAX(1.0f, EDSCALE);
	float zoom_noscale = zoom / scale;

	if (p_integer_only) {
		const float rounded = Math::round(zoom_noscale);
		if (Math::is_equal_approx(zoom_noscale, rounded)) {
			zoom_noscale = rounded;
		}

		if (zoom_noscale + p_increment_count * 0.001 >= 1.0 - CMP_EPSILON) {
			if (p_increment_count >= 1) {
				set_zoom(Math::floor(zoom_noscale + p_increment_count) * scale);
			} else {
				set_zoom(Math::ceil(zoom_noscale + p_increment_count) * scale);
			}
		} else {
			const double base_denom = 1.0 / zoom_noscale - p_increment_count;
			if (p_increment_count >= 1) {
				float new_zoom = 1.0 / Math::ceil(base_denom);
				if (Math::is_equal_approx(zoom_noscale, new_zoom)) {
					new_zoom = 1.0 / Math::ceil(base_denom - 1);
				}
				set_zoom(new_zoom * scale);
			} else {
				float new_zoom = 1.0 / Math::floor(base_denom);
				if (Math::is_equal_approx(zoom_noscale, new_zoom)) {
					new_zoom = 1.0 / Math::floor(base_denom + 1);
				}
				set_zoom(new_zoom * scale);
			}
		}
	} else {
		float zoom_factor = EDITOR_GET("editors/2d/zoom_speed_factor");
		float current_zoom_step = Math::round(Math::log(zoom_noscale) / Math::log(zoom_factor));
		float new_zoom = Math::pow(zoom_factor, current_zoom_step + p_increment_count);

		new_zoom *= scale;

		set_zoom(new_zoom);
	}
}

void EditorZoomWidget::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_THEME_CHANGED: {
			zoom_minus->set_button_icon(get_editor_theme_icon(SNAME("ZoomLess")));
			zoom_plus->set_button_icon(get_editor_theme_icon(SNAME("ZoomMore")));
		} break;
	}
}

void EditorZoomWidget::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_zoom", "zoom"), &EditorZoomWidget::set_zoom);
	ClassDB::bind_method(D_METHOD("get_zoom"), &EditorZoomWidget::get_zoom);
	ClassDB::bind_method(D_METHOD("set_zoom_by_increments", "increment", "integer_only"), &EditorZoomWidget::set_zoom_by_increments);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "zoom"), "set_zoom", "get_zoom");

	ADD_SIGNAL(MethodInfo("zoom_changed", PropertyInfo(Variant::FLOAT, "zoom")));
}

void EditorZoomWidget::set_shortcut_context(Node *p_node) const {
	zoom_minus->set_shortcut_context(p_node);
	zoom_plus->set_shortcut_context(p_node);
	zoom_reset->set_shortcut_context(p_node);
}

EditorZoomWidget::EditorZoomWidget() {
	// Zoom buttons
	zoom_minus = memnew(Button);
	zoom_minus->set_accessibility_name(TTRC("Zoom Out"));
	zoom_minus->set_flat(true);
	zoom_minus->set_shortcut(ED_SHORTCUT_ARRAY("canvas_item_editor/zoom_minus", TTRC("Zoom Out"), { int32_t(KeyModifierMask::CMD_OR_CTRL | Key::MINUS), int32_t(KeyModifierMask::CMD_OR_CTRL | Key::KP_SUBTRACT) }));
	zoom_minus->set_shortcut_context(this);
	add_child(zoom_minus);
	zoom_minus->connect(SceneStringName(pressed), callable_mp(this, &EditorZoomWidget::_button_zoom_minus));

	zoom_reset = memnew(Button);
	zoom_reset->set_flat(true);
	zoom_reset->set_accessibility_name(TTRC("Reset Zoom"));

	Ref<StyleBoxEmpty> empty_stylebox = memnew(StyleBoxEmpty);
	zoom_reset->add_theme_style_override(CoreStringName(normal), empty_stylebox);
	zoom_reset->add_theme_style_override(SceneStringName(hover), empty_stylebox);
	zoom_reset->add_theme_style_override(SNAME("focus"), empty_stylebox);
	zoom_reset->add_theme_style_override(SceneStringName(pressed), empty_stylebox);
	zoom_reset->add_theme_constant_override(SNAME("outline_size"), int(Math::ceil(2 * EDSCALE)));
	zoom_reset->add_theme_color_override(SNAME("font_outline_color"), Color(0, 0, 0));
	zoom_reset->add_theme_color_override(SceneStringName(font_color), Color(1, 1, 1));

	zoom_reset->set_shortcut(ED_GET_SHORTCUT("canvas_item_editor/zoom_100_percent"));
	zoom_reset->set_shortcut_context(this);
	zoom_reset->set_text_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	// Prevent the button's size from changing when the text size changes
	zoom_reset->set_custom_minimum_size(Size2(56 * EDSCALE, 0));
	add_child(zoom_reset);
	zoom_reset->connect(SceneStringName(pressed), callable_mp(this, &EditorZoomWidget::_button_zoom_reset));

	zoom_plus = memnew(Button);
	zoom_plus->set_accessibility_name(TTRC("Zoom In"));
	zoom_plus->set_flat(true);
	zoom_plus->set_shortcut(ED_SHORTCUT_ARRAY("canvas_item_editor/zoom_plus", TTRC("Zoom In"), { int32_t(KeyModifierMask::CMD_OR_CTRL | Key::EQUAL), int32_t(KeyModifierMask::CMD_OR_CTRL | Key::KP_ADD) }));
	zoom_plus->set_shortcut_context(this);
	add_child(zoom_plus);
	zoom_plus->connect(SceneStringName(pressed), callable_mp(this, &EditorZoomWidget::_button_zoom_plus));

	_update_zoom_label();

	add_theme_constant_override(SNAME("separation"), 0);
}
