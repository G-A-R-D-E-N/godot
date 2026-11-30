/**************************************************************************/
/*  resource_importer_shader_file.cpp                                     */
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

#include "resource_importer_shader_file.h"

#include "core/io/file_access.h"
#include "core/io/resource_saver.h"
#include "core/object/callable_mp.h"
#include "editor/editor_node.h"
#include "editor/shader/shader_file_editor_plugin.h"
#include "servers/rendering/rendering_device_binds.h"

String ResourceImporterShaderFile::get_importer_name() const {
	return "glsl";
}

String ResourceImporterShaderFile::get_visible_name() const {
	return "GLSL Shader File";
}

void ResourceImporterShaderFile::get_recognized_extensions(List<String> *p_extensions) const {
	p_extensions->push_back("glsl");
}

String ResourceImporterShaderFile::get_save_extension() const {
	return "res";
}

String ResourceImporterShaderFile::get_resource_type() const {
	return "RDShaderFile";
}

int ResourceImporterShaderFile::get_preset_count() const {
	return 0;
}

String ResourceImporterShaderFile::get_preset_name(int p_idx) const {
	return String();
}

void ResourceImporterShaderFile::get_import_options(const String &p_path, List<ImportOption> *r_options, int p_preset) const {
}

bool ResourceImporterShaderFile::get_option_visibility(const String &p_path, const String &p_option, const HashMap<StringName, Variant> &p_options) const {
	return true;
}

#ifdef RD_ENABLED
struct _ShaderIncludeContext {
	String base_path;
	HashMap<String, String> include_md5s;
};

static String _include_function(const String &p_path, void *userpointer) {
	Error err;

	_ShaderIncludeContext *ctx = (_ShaderIncludeContext *)userpointer;

	String include = p_path;
	if (include.is_relative_path()) {
		include = ctx->base_path.path_join(include);
	}
	include = include.simplify_path();

	Ref<FileAccess> file_inc = FileAccess::open(include, FileAccess::READ, &err);
	if (err != OK) {
		return String();
	}
	ctx->include_md5s.insert(include, FileAccess::get_md5(include));
	return file_inc->get_as_utf8_string();
}
#endif // RD_ENABLED

bool ResourceImporterShaderFile::are_import_settings_valid(const String &p_path, const Dictionary &p_meta) const {
#ifdef RD_ENABLED
	String base_path = ResourceFormatImporter::get_singleton()->get_import_base_path(p_path);
	Ref<FileAccess> inc_md5 = FileAccess::open(base_path + ".includes.md5", FileAccess::READ);
	if (inc_md5.is_null()) {
		return false;
	}
	while (!inc_md5->eof_reached()) {
		String line = inc_md5->get_line();
		if (line.is_empty()) {
			continue;
		}
		int sep = line.find_char(' ');
		if (sep <= 0 || sep + 1 >= line.length()) {
			return false;
		}
		String expected = line.substr(0, sep);
		String inc_path = line.substr(sep + 1);
		if (!FileAccess::exists(inc_path) || FileAccess::get_md5(inc_path) != expected) {
			return false;
		}
	}
#endif
	return true;
}

Error ResourceImporterShaderFile::import(ResourceUID::ID p_source_id, const String &p_source_file, const String &p_save_path, const HashMap<StringName, Variant> &p_options, List<String> *r_platform_variants, List<String> *r_gen_files, Variant *r_metadata) {
#ifdef RD_ENABLED
	Error err;
	Ref<FileAccess> file = FileAccess::open(p_source_file, FileAccess::READ, &err);
	ERR_FAIL_COND_V(err != OK, ERR_CANT_OPEN);
	ERR_FAIL_COND_V(file.is_null(), ERR_CANT_OPEN);

	String file_txt = file->get_as_utf8_string();
	Ref<RDShaderFile> shader_file;
	shader_file.instantiate();
	_ShaderIncludeContext ctx;
	ctx.base_path = p_source_file.get_base_dir();
	err = shader_file->parse_versions_from_text(file_txt, "", _include_function, &ctx);

	if (err != OK) {
		if (!ShaderFileEditor::singleton->is_visible_in_tree()) {
			callable_mp_static(&EditorNode::add_io_error).call_deferred(vformat(TTR("Error importing GLSL shader file: '%s'. Open the file in the filesystem dock in order to see the reason."), p_source_file));
		}
	}

	Error save_err = ResourceSaver::save(shader_file, p_save_path + ".res");
	if (err == OK && save_err == OK) {
		Vector<String> keys;
		for (const KeyValue<String, String> &E : ctx.include_md5s) {
			keys.push_back(E.key);
		}
		keys.sort();
		Ref<FileAccess> inc_md5 = FileAccess::open(p_save_path + ".includes.md5", FileAccess::WRITE);
		if (inc_md5.is_valid()) {
			for (const String &k : keys) {
				inc_md5->store_line(ctx.include_md5s[k] + " " + k);
			}
		}
	}

	return OK;
#else
	ERR_FAIL_V_MSG(ERR_CANT_OPEN, "RenderingDevice not available.");
#endif // RD_ENABLED
}
