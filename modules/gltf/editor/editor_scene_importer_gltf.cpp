/**************************************************************************/
/*  editor_scene_importer_gltf.cpp                                        */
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

#include "editor_scene_importer_gltf.h"

#include "../gltf_defines.h"
#include "../gltf_document.h"

#include "core/io/resource_importer.h"

void EditorSceneFormatImporterGLTF::get_extensions(List<String> *r_extensions) const {
	r_extensions->push_back("gltf");
	r_extensions->push_back("glb");
}

Node *EditorSceneFormatImporterGLTF::import_scene(const String &p_path, uint32_t p_flags,
		const HashMap<StringName, Variant> &p_options,
		List<String> *r_missing_deps, Error *r_err) {
	Ref<GLTFDocument> gltf_doc;
	gltf_doc.instantiate();
	Ref<GLTFState> gltf_state;
	gltf_state.instantiate();
	if (const Variant *opt = p_options.getptr(SNAME("gltf/naming_version"))) {
		int naming_version = *opt;
		gltf_doc->set_naming_version(naming_version);
	}
	if (const Variant *opt = p_options.getptr(SNAME("gltf/embedded_image_handling"))) {
		int32_t enum_option = *opt;
		gltf_state->set_handle_binary_image_mode((GLTFState::HandleBinaryImageMode)enum_option);
	}
	if (const Variant *opt = p_options.getptr(SNAME("gltf/texture_map_mode"))) {
		int32_t enum_option = *opt;
		gltf_doc->set_texture_map_mode((GLTFDocument::TextureMapMode)enum_option);
	}
	if (const Variant *opt = p_options.getptr(SNAME("nodes/import_as_skeleton_bones")); opt && (bool)*opt) {
		gltf_state->set_import_as_skeleton_bones(true);
	}
	if (const Variant *opt = p_options.getptr(SNAME("extract_path"))) {
		gltf_state->set_extract_path(*opt);
	}
	gltf_state->set_bake_fps(p_options[SNAME("animation/fps")]);
	Error err = gltf_doc->append_from_file(p_path, gltf_state, p_flags);
	if (err != OK) {
		if (r_err) {
			*r_err = err;
		}
		return nullptr;
	}
	if (const Variant *opt = p_options.getptr(SNAME("animation/import"))) {
		gltf_state->set_create_animations(bool(*opt));
	}

#ifndef DISABLE_DEPRECATED
	const Variant *trimming_opt = p_options.getptr(SNAME("animation/trimming"));
	bool trimming = trimming_opt ? (bool)*trimming_opt : false;
	return gltf_doc->generate_scene(gltf_state, gltf_state->get_bake_fps(), trimming, false);
#else
	return gltf_doc->generate_scene(gltf_state, gltf_state->get_bake_fps(), (bool)p_options[SNAME("animation/trimming")], false);
#endif
}

void EditorSceneFormatImporterGLTF::get_import_options(const String &p_path,
		List<ResourceImporter::ImportOption> *r_options) {
	bool is_gltf = p_path.is_empty();
	if (!is_gltf) {
		const String file_extension = p_path.get_extension().to_lower();
		is_gltf = (file_extension == "gltf" || file_extension == "glb");
	}
	// Returns all the options when path is empty because that means it's for the Project Settings.
	if (is_gltf) {
		r_options->push_back(ResourceImporterScene::ImportOption(PropertyInfo(Variant::INT, "gltf/naming_version", PROPERTY_HINT_ENUM, "Godot 4.0 or 4.1,Godot 4.2 to 4.4,Godot 4.5 or later"), 2));
		r_options->push_back(ResourceImporterScene::ImportOption(PropertyInfo(Variant::INT, "gltf/embedded_image_handling", PROPERTY_HINT_ENUM, "Discard All Textures,Extract Textures,Embed as Basis Universal,Embed as Uncompressed", PROPERTY_USAGE_DEFAULT | PROPERTY_USAGE_UPDATE_ALL_IF_MODIFIED), GLTFState::HANDLE_BINARY_IMAGE_MODE_EXTRACT_TEXTURES));
		r_options->push_back(ResourceImporterScene::ImportOption(PropertyInfo(Variant::INT, "gltf/texture_map_mode", PROPERTY_HINT_ENUM, "Do Not Remap,Remap to StandardMaterial3D", PROPERTY_USAGE_DEFAULT | PROPERTY_USAGE_UPDATE_ALL_IF_MODIFIED), GLTFDocument::TEXTURE_MAP_MODE_REMAP_TO_STANDARD_MATERIAL));
	}
}

void EditorSceneFormatImporterGLTF::handle_compatibility_options(HashMap<StringName, Variant> &p_import_params) const {
	const StringName key = SNAME("gltf/texture_map_mode");
	if (!p_import_params.has(key)) {
		// If an existing import file is missing the glTF
		// texture map mode, we need to use "Do Not Remap".
		p_import_params.insert(key, (int64_t)GLTFDocument::TEXTURE_MAP_MODE_DO_NOT_REMAP);
	}
}

Variant EditorSceneFormatImporterGLTF::get_option_visibility(const String &p_path, const String &p_scene_import_type,
		const String &p_option, const HashMap<StringName, Variant> &p_options) {
	return true;
}
