/**************************************************************************/
/*  test_camera_motion_blur.cpp                                           */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_camera_motion_blur)

#include "servers/rendering/renderer_rd/effects/camera_motion_blur.h"

namespace TestCameraMotionBlur {

using PoseHistory = RendererRD::CameraMotionBlur::PoseHistory;

static Transform3D at(double p_x) {
	return Transform3D(Basis(), Vector3(p_x, 0, 0));
}

static Projection view() {
	Projection projection;
	projection.set_perspective(70.0, 16.0 / 9.0, 0.05, 4000.0);
	return projection;
}

TEST_CASE("[CameraMotionBlur] The length of the blur does not depend on the frame rate") {
	const double shutter = 0.008;
	const double speed = 5.0;
	for (double rate : { 24.0, 60.0, 144.0, 600.0, 1000.0 }) {
		PoseHistory history;
		double moved = 0.0;
		for (int i = 0; i <= int(rate); i++) {
			const double time = 1.0 + i / rate;
			moved = speed * time - history.advance(time, at(speed * time), shutter).origin.x;
		}
		CHECK(moved == doctest::Approx(speed * shutter).epsilon(0.0001));
	}
}

TEST_CASE("[CameraMotionBlur] The first frame, a cleared history and a clock that goes back give no motion") {
	PoseHistory history;
	CHECK(history.advance(1.0, at(3.0), 0.008).origin.x == doctest::Approx(3.0));
	CHECK(history.advance(1.1, at(4.0), 0.008).origin.x < 4.0);
	history.clear();
	CHECK(history.advance(1.2, at(9.0), 0.008).origin.x == doctest::Approx(9.0));
	CHECK(history.advance(0.1, at(20.0), 0.008).origin.x == doctest::Approx(20.0));
}

TEST_CASE("[CameraMotionBlur] A still camera moves no pixel and a step or a turn does") {
	const Size2i size(2560, 1440);
	const Transform3D pose(Basis(Vector3(0, 1, 0), 0.7), Vector3(60000, 200, -70000));
	CHECK(RendererRD::CameraMotionBlur::max_motion_pixels(view(), pose, pose, 1.0, size) < 0.01f);
	const Transform3D stepped(pose.basis, pose.origin + Vector3(0.05, 0, 0));
	CHECK(RendererRD::CameraMotionBlur::max_motion_pixels(view(), pose, stepped, 1.0, size) > 0.5f);
	const Transform3D turned(Basis(Vector3(0, 1, 0), 0.72), pose.origin);
	CHECK(RendererRD::CameraMotionBlur::max_motion_pixels(view(), pose, turned, 1.0, size) > 10.0f);
	const Transform3D behind(Basis(Vector3(0, 1, 0), 0.7 + Math::PI), pose.origin);
	CHECK(RendererRD::CameraMotionBlur::max_motion_pixels(view(), pose, behind, 1.0, size) > 1000.0f);
}

} // namespace TestCameraMotionBlur
