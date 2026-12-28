/**************************************************************************/
/*  cas.glsl                                                              */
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

#[compute]

#version 450

#VERSION_DEFINES

#define A_GPU
#define A_GLSL

#include "thirdparty/amd-fsr/ffx_a.h"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_image;
layout(rgba16f, set = 1, binding = 0) uniform restrict writeonly image2D dest_image;

layout(push_constant, std430) uniform Params {
	vec2 source_size;
	vec2 dest_size;
	float sharpness;
	float amount;
	float pad2;
	float pad3;
}
params;

AU4 cas_const0;
AU4 cas_const1;
ASU2 source_last;
#ifdef MODE_SCALE
AF2 inv_dest_size;

AF3 CasLoad(ASU2 p) {
	return texelFetch(source_image, clamp(p, ASU2(0), source_last), 0).rgb;
}

void CasInput(inout AF1 r, inout AF1 g, inout AF1 b) {
	r *= r;
	g *= g;
	b *= b;
}
#else
shared AF4 s_tile[18][18];
ASU2 tile_origin;

AF3 CasLoad(ASU2 p) {
	ASU2 lp = p - tile_origin;
	return s_tile[lp.y][lp.x].rgb;
}

void CasInput(inout AF1 r, inout AF1 g, inout AF1 b) {
}
#endif

#include "thirdparty/amd-cas/ffx_cas.h"

void cas_pass(AU2 ip) {
	if (any(greaterThanEqual(AF2(ip), params.dest_size))) {
		return;
	}
	AF3 color = AF3(0.0);
#ifdef MODE_SCALE
	CasFilter(color.r, color.g, color.b, ip, cas_const0, cas_const1, false);
	AF4 plain = textureLod(source_image, (AF2(ip) + AF2(0.5)) * inv_dest_size, 0.0);
	imageStore(dest_image, ASU2(ip), AF4(mix(plain.rgb, sqrt(color), params.amount), plain.a));
#else
	CasFilter(color.r, color.g, color.b, ip, cas_const0, cas_const1, true);
	ASU2 lp = ASU2(ip) - tile_origin;
	AF4 plain = s_tile[lp.y][lp.x];
	if (params.amount == 1.0) {
		imageStore(dest_image, ASU2(ip), AF4(sqrt(color), plain.a));
	} else {
		plain.rgb = sqrt(plain.rgb);
		imageStore(dest_image, ASU2(ip), AF4(mix(plain.rgb, sqrt(color), params.amount), plain.a));
	}
#endif
}

void main() {
	CasSetup(cas_const0, cas_const1, params.sharpness, params.source_size.x, params.source_size.y, params.dest_size.x, params.dest_size.y);
	source_last = ASU2(params.source_size) - ASU2(1);
#ifdef MODE_SCALE
	inv_dest_size = AF2(1.0) / params.dest_size;
#else
	tile_origin = ASU2(gl_WorkGroupID.x << 4u, gl_WorkGroupID.y << 4u) - ASU2(1);
	for (uint i = gl_LocalInvocationID.x; i < 324u; i += 64u) {
		uint ty = i / 18u;
		uint tx = i - ty * 18u;
		AF4 s = texelFetch(source_image, clamp(tile_origin + ASU2(tx, ty), ASU2(0), source_last), 0);
		s.rgb *= s.rgb;
		s_tile[ty][tx] = s;
	}
	memoryBarrierShared();
	barrier();
#endif

	AU2 gxy = ARmp8x8(gl_LocalInvocationID.x) + AU2(gl_WorkGroupID.x << 4u, gl_WorkGroupID.y << 4u);

	cas_pass(gxy);
	gxy.x += 8u;
	cas_pass(gxy);
	gxy.y += 8u;
	cas_pass(gxy);
	gxy.x -= 8u;
	cas_pass(gxy);
}
