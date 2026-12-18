/**************************************************************************/
/*  shader_rd_mesh.cpp                                                    */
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

#include "servers/rendering/renderer_rd/shader_rd.h"
#include "servers/rendering/renderer_rd/shader_rd_mesh.h"

#include "core/config/engine.h"
#include "core/string/string_builder.h"
#include "core/version.h"

void ShaderRD::setup_mesh(const char *p_task_code, const char *p_mesh_code, const char *p_fragment_code, const char *p_name) {
	name = p_name;

	pipeline_type = RD::PIPELINE_TYPE_RASTERIZATION;
	is_mesh_pipeline = true;
	if (p_task_code) {
		_add_stage(p_task_code, STAGE_TYPE_TASK);
	}
	if (p_mesh_code) {
		_add_stage(p_mesh_code, STAGE_TYPE_MESH);
	}
	if (p_fragment_code) {
		_add_stage(p_fragment_code, STAGE_TYPE_FRAGMENT);
	}

	StringBuilder tohash;
	tohash.append("[GodotVersionNumber]");
	tohash.append(GODOT_VERSION_NUMBER);
	tohash.append("[GodotVersionHash]");
	tohash.append(GODOT_VERSION_HASH);
	tohash.append("[Task]");
	tohash.append(p_task_code ? p_task_code : "");
	tohash.append("[Mesh]");
	tohash.append(p_mesh_code ? p_mesh_code : "");
	tohash.append("[Fragment]");
	tohash.append(p_fragment_code ? p_fragment_code : "");
	tohash.append("[DebugInfo]");
	tohash.append(Engine::get_singleton()->is_generate_spirv_debug_info_enabled() ? "1" : "0");

	base_sha256 = tohash.as_string().sha256_text();
}

void ShaderRD::_build_mesh_variant_stage_sources(uint32_t p_variant, CompileData p_data, Vector<String> &r_stage_sources) {
	if (!stage_templates[STAGE_TYPE_TASK].chunks.is_empty()) {
		StringBuilder builder;
		_build_variant_code(builder, p_variant, p_data.version, stage_templates[STAGE_TYPE_TASK]);
		r_stage_sources.write[RD::SHADER_STAGE_TASK] = builder.as_string();
	}
	if (!stage_templates[STAGE_TYPE_MESH].chunks.is_empty()) {
		StringBuilder builder;
		_build_variant_code(builder, p_variant, p_data.version, stage_templates[STAGE_TYPE_MESH]);
		r_stage_sources.write[RD::SHADER_STAGE_MESH] = builder.as_string();
	}
	if (!stage_templates[STAGE_TYPE_FRAGMENT].chunks.is_empty()) {
		StringBuilder builder;
		_build_variant_code(builder, p_variant, p_data.version, stage_templates[STAGE_TYPE_FRAGMENT]);
		r_stage_sources.write[RD::SHADER_STAGE_FRAGMENT] = builder.as_string();
	}
}

void ShaderRD::_append_mesh_native_source_stages(int p_variant, Version *p_version, Vector<RenderingServerTypes::ShaderNativeSourceCode::Version::Stage> &r_stages) {
	if (!stage_templates[STAGE_TYPE_TASK].chunks.is_empty()) {
		StringBuilder builder;
		_build_variant_code(builder, p_variant, p_version, stage_templates[STAGE_TYPE_TASK]);
		RenderingServerTypes::ShaderNativeSourceCode::Version::Stage stage;
		stage.name = "task";
		stage.code = builder.as_string();
		r_stages.push_back(stage);
	}
	if (!stage_templates[STAGE_TYPE_MESH].chunks.is_empty()) {
		StringBuilder builder;
		_build_variant_code(builder, p_variant, p_version, stage_templates[STAGE_TYPE_MESH]);
		RenderingServerTypes::ShaderNativeSourceCode::Version::Stage stage;
		stage.name = "mesh";
		stage.code = builder.as_string();
		r_stages.push_back(stage);
	}
}
