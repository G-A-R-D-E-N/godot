/**************************************************************************/
/*  pt_denoiser_backends.cpp                                              */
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

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/environment/pt_denoiser.h"
#include "servers/rendering/renderer_rd/environment/pt_denoiser_dlss_rr.h"
#include "servers/rendering/renderer_rd/environment/pt_denoiser_nrd.h"

using namespace RendererRD;

const char *PtDenoiser::get_backend_name(Backend p_backend) {
	switch (p_backend) {
		case BACKEND_EXTERNAL_NRD:
			return "nrd";
		case BACKEND_EXTERNAL_DLSS_RR:
			return "dlss_rr";
		default:
			return "native";
	}
}

void PtDenoiser::register_project_settings() {
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/global_illumination/path_tracing/denoiser_backend", PROPERTY_HINT_ENUM, "Native,NRD,DLSS-RR"), 0);
}

PtDenoiser::Backend PtDenoiser::resolve_configured_backend() {
	register_project_settings();
	OS *os = OS::get_singleton();
	if (os != nullptr) {
		const String env = os->get_environment("GARDEN_PT_DENOISER_BACKEND").strip_edges().to_lower();
		if (env == "nrd") {
			return BACKEND_EXTERNAL_NRD;
		}
		if (env == "dlss_rr" || env == "dlss-rr" || env == "dlssrr") {
			return BACKEND_EXTERNAL_DLSS_RR;
		}
		if (env == "native") {
			return BACKEND_NATIVE_REBLUR;
		}
	}
	const int setting = int(GLOBAL_GET_CACHED(int, "rendering/global_illumination/path_tracing/denoiser_backend"));
	if (setting == int(BACKEND_EXTERNAL_NRD)) {
		return BACKEND_EXTERNAL_NRD;
	}
	if (setting == int(BACKEND_EXTERNAL_DLSS_RR)) {
		return BACKEND_EXTERNAL_DLSS_RR;
	}
	return BACKEND_NATIVE_REBLUR;
}

void PtDenoiser::register_default_external_backends() {
	default_backends_registered = true;
	if (!external_hooks[BACKEND_EXTERNAL_NRD].is_valid()) {
		register_external_backend(BACKEND_EXTERNAL_NRD, PtDenoiserNrd::create_hook(this));
	}
	if (!external_hooks[BACKEND_EXTERNAL_DLSS_RR].is_valid()) {
		register_external_backend(BACKEND_EXTERNAL_DLSS_RR, PtDenoiserDlssRr::create_hook());
	}
}
