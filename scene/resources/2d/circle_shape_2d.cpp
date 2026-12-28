/**************************************************************************/
/*  circle_shape_2d.cpp                                                   */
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

#include "circle_shape_2d.h"

#include "core/object/class_db.h"
#include "servers/physics_2d/physics_server_2d.h"
#include "servers/rendering/rendering_server.h"

bool CircleShape2D::_edit_is_selected_on_click(const Point2 &p_point, double p_tolerance) const {
	return p_point.length() < get_radius() + p_tolerance;
}

void CircleShape2D::_update_shape() {
	PhysicsServer2D::get_singleton()->shape_set_data(get_rid(), radius);
	emit_changed();
}

void CircleShape2D::set_radius(real_t p_radius) {
	ERR_FAIL_COND_MSG(p_radius < 0, "CircleShape2D radius cannot be negative.");
	if (radius == p_radius) {
		return;
	}
	radius = p_radius;
	_update_shape();
}

real_t CircleShape2D::get_radius() const {
	return radius;
}

void CircleShape2D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_radius", "radius"), &CircleShape2D::set_radius);
	ClassDB::bind_method(D_METHOD("get_radius"), &CircleShape2D::get_radius);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radius", PROPERTY_HINT_RANGE, "0.01,1024,0.01,or_greater,suffix:px"), "set_radius", "get_radius");
}

Rect2 CircleShape2D::get_rect() const {
	const real_t r = get_radius();
	return Rect2(-Point2(r, r), Point2(r, r) * 2.0);
}

real_t CircleShape2D::get_enclosing_radius() const {
	return radius;
}

void CircleShape2D::draw(const RID &p_to_rid, const Color &p_color) {
	static const Vector2 unit_circle[24] = {
		Vector2(Math::cos(0 * Math::TAU / 24.0), Math::sin(0 * Math::TAU / 24.0)),
		Vector2(Math::cos(1 * Math::TAU / 24.0), Math::sin(1 * Math::TAU / 24.0)),
		Vector2(Math::cos(2 * Math::TAU / 24.0), Math::sin(2 * Math::TAU / 24.0)),
		Vector2(Math::cos(3 * Math::TAU / 24.0), Math::sin(3 * Math::TAU / 24.0)),
		Vector2(Math::cos(4 * Math::TAU / 24.0), Math::sin(4 * Math::TAU / 24.0)),
		Vector2(Math::cos(5 * Math::TAU / 24.0), Math::sin(5 * Math::TAU / 24.0)),
		Vector2(Math::cos(6 * Math::TAU / 24.0), Math::sin(6 * Math::TAU / 24.0)),
		Vector2(Math::cos(7 * Math::TAU / 24.0), Math::sin(7 * Math::TAU / 24.0)),
		Vector2(Math::cos(8 * Math::TAU / 24.0), Math::sin(8 * Math::TAU / 24.0)),
		Vector2(Math::cos(9 * Math::TAU / 24.0), Math::sin(9 * Math::TAU / 24.0)),
		Vector2(Math::cos(10 * Math::TAU / 24.0), Math::sin(10 * Math::TAU / 24.0)),
		Vector2(Math::cos(11 * Math::TAU / 24.0), Math::sin(11 * Math::TAU / 24.0)),
		Vector2(Math::cos(12 * Math::TAU / 24.0), Math::sin(12 * Math::TAU / 24.0)),
		Vector2(Math::cos(13 * Math::TAU / 24.0), Math::sin(13 * Math::TAU / 24.0)),
		Vector2(Math::cos(14 * Math::TAU / 24.0), Math::sin(14 * Math::TAU / 24.0)),
		Vector2(Math::cos(15 * Math::TAU / 24.0), Math::sin(15 * Math::TAU / 24.0)),
		Vector2(Math::cos(16 * Math::TAU / 24.0), Math::sin(16 * Math::TAU / 24.0)),
		Vector2(Math::cos(17 * Math::TAU / 24.0), Math::sin(17 * Math::TAU / 24.0)),
		Vector2(Math::cos(18 * Math::TAU / 24.0), Math::sin(18 * Math::TAU / 24.0)),
		Vector2(Math::cos(19 * Math::TAU / 24.0), Math::sin(19 * Math::TAU / 24.0)),
		Vector2(Math::cos(20 * Math::TAU / 24.0), Math::sin(20 * Math::TAU / 24.0)),
		Vector2(Math::cos(21 * Math::TAU / 24.0), Math::sin(21 * Math::TAU / 24.0)),
		Vector2(Math::cos(22 * Math::TAU / 24.0), Math::sin(22 * Math::TAU / 24.0)),
		Vector2(Math::cos(23 * Math::TAU / 24.0), Math::sin(23 * Math::TAU / 24.0)),
	};

	Vector<Vector2> points;
	ERR_FAIL_COND(points.resize(24) != OK);
	Vector2 *pts = points.ptrw();
	const real_t r = get_radius();
	for (int i = 0; i < 24; i++) {
		pts[i] = unit_circle[i] * r;
	}

	RenderingServer *rs = RenderingServer::get_singleton();
	Vector<Color> col = { p_color };
	rs->canvas_item_add_polygon(p_to_rid, points, col);

	if (is_collision_outline_enabled()) {
		points.push_back(points[0]);
		col = { Color(p_color, 1.0) };
		rs->canvas_item_add_polyline(p_to_rid, points, col);
	}
}

CircleShape2D::CircleShape2D() :
		Shape2D(PhysicsServer2D::get_singleton()->circle_shape_create()) {
	_update_shape();
}
