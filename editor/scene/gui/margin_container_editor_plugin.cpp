/**************************************************************************/
/*  margin_container_editor_plugin.cpp                                    */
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

#include "margin_container_editor_plugin.h"

#include "core/math/math_defs.h"
#include "core/math/vector2.h"
#include "core/object/callable_mp.h"
#include "core/string/string_name.h"
#include "editor/scene/canvas_item_editor_plugin.h"
#include "editor/themes/editor_scale.h"

void MarginContainerEditorPlugin::edit(Object *p_object) {
	CanvasItemEditor *cie = CanvasItemEditor::get_singleton();
	if (margin_container) {
		margin_container->disconnect(SNAME("draw"), callable_mp(cie, &CanvasItemEditor::update_viewport));
	}

	margin_container = Object::cast_to<MarginContainer>(p_object);

	if (margin_container) {
		margin_container->connect(SNAME("draw"), callable_mp(cie, &CanvasItemEditor::update_viewport));
	}
	cie->update_viewport();
}

bool MarginContainerEditorPlugin::handles(Object *p_object) const {
	return Object::cast_to<MarginContainer>(p_object) != nullptr;
}

void MarginContainerEditorPlugin::forward_canvas_draw_over_viewport(Control *p_viewport_control) {
	if (!margin_container || !margin_container->is_visible_in_tree()) {
		return;
	}

	Transform2D xform = CanvasItemEditor::get_singleton()->get_canvas_transform() * margin_container->get_screen_transform();

	// NOTE: This color is copied from Camera2DEditor::forward_canvas_draw_over_viewport.
	// We may want to unify them somehow in the future.
	Color border_color = Color(1, 1, 0.25, 0.63);

	int border_width = Math::round(1 * EDSCALE);

	Rect2 rect = margin_container->_edit_get_rect();

	int margin_left = margin_container->get_margin_size(SIDE_LEFT);
	int margin_top = margin_container->get_margin_size(SIDE_TOP);
	int margin_right = margin_container->get_margin_size(SIDE_RIGHT);
	int margin_bottom = margin_container->get_margin_size(SIDE_BOTTOM);

	const real_t left = rect.position.x + margin_left;
	const real_t top = rect.position.y + margin_top;
	const real_t right = rect.position.x + (rect.size.x - margin_right);
	const real_t bottom = rect.position.y + (rect.size.y - margin_bottom);

	const Vector2 tl = xform.xform(Vector2(left, top));
	const Vector2 tr = xform.xform(Vector2(right, top));
	const Vector2 br = xform.xform(Vector2(right, bottom));
	const Vector2 bl = xform.xform(Vector2(left, bottom));

	p_viewport_control->draw_line(tl, bl, border_color, border_width);
	p_viewport_control->draw_line(tl, tr, border_color, border_width);
	p_viewport_control->draw_line(tr, br, border_color, border_width);
	p_viewport_control->draw_line(bl, br, border_color, border_width);
}
