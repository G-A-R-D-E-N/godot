/**************************************************************************/
/*  multi_node_edit.cpp                                                   */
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

#include "multi_node_edit.h"

#include "core/math/math_fieldwise.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/templates/local_vector.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "scene/property_utils.h"

bool MultiNodeEdit::_set(const StringName &p_name, const Variant &p_value) {
	return _set_impl(p_name, p_value, "");
}

bool MultiNodeEdit::_set_impl(const StringName &p_name, const Variant &p_value, const String &p_field, bool p_undo_redo) {
	EditorNode *editor_node = EditorNode::get_singleton();
	Node *es = editor_node->get_edited_scene();
	if (!es) {
		return false;
	}

	String name = p_name;

	if (name == "scripts") { // Script set is intercepted at object level (check Variant Object::get()), so use a different name.
		name = "script";
	} else if (name.begins_with("Metadata/")) {
		name = "metadata/" + name.substr(9);
	}
	const StringName name_sn = name;

	const bool is_node_path = (p_value.get_type() == Variant::NODE_PATH);
	const bool has_field = !p_field.is_empty();
	Node *node_path_target = nullptr;
	if (is_node_path && p_value != NodePath()) {
		node_path_target = es->get_node(p_value);
	}

	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();

	if (p_undo_redo) {
		ur->create_action(vformat(TTR("Set %s on %d nodes"), name, get_node_count()), UndoRedo::MERGE_ENDS);
	}

	for (const NodePath &E : nodes) {
		Node *n = es->get_node_or_null(E);
		if (!n) {
			continue;
		}

		Variant new_value;
		if (is_node_path) {
			NodePath path;
			if (node_path_target) {
				path = n->get_path_to(node_path_target);
			}

			if (p_undo_redo) {
				ur->add_do_property(n, name_sn, path);
			} else {
				n->set(name_sn, path);
			}
		} else {
			if (!has_field) {
				// whole value
				new_value = p_value;
			} else {
				// only one field
				new_value = fieldwise_assign(n->get(name_sn), p_value, p_field);
			}

			if (p_undo_redo) {
				ur->add_do_property(n, name_sn, new_value);
			} else {
				n->set(name_sn, new_value);
			}
		}

		if (p_undo_redo) {
			const Variant current_value = n->get(name_sn);
			ur->add_undo_property(n, name_sn, current_value);
			const Variant old_value = (name_sn == p_name) ? current_value : n->get(p_name);
			Variant::Type type = old_value.get_type();
			if ((type == Variant::OBJECT || type == Variant::ARRAY || type == Variant::DICTIONARY) && old_value != new_value) {
				ur->add_do_method(editor_node, "update_node_reference", old_value, n, true);
				ur->add_do_method(editor_node, "update_node_reference", new_value, n, false);
				// Perhaps an inefficient way of updating the resource count.
				// We could go in depth and check which Resource values changed/got removed and which ones stayed the same, but this is more readable at the moment.
				ur->add_undo_method(editor_node, "update_node_reference", new_value, n, true);
				ur->add_undo_method(editor_node, "update_node_reference", old_value, n, false);
			}
		}
	}

	if (p_undo_redo) {
		ur->commit_action();
	}
	return true;
}

bool MultiNodeEdit::_get(const StringName &p_name, Variant &r_ret) const {
	Node *es = EditorNode::get_singleton()->get_edited_scene();
	if (!es) {
		return false;
	}

	String name = p_name;
	if (name == "scripts") { // Script set is intercepted at object level (check Variant Object::get()), so use a different name.
		name = "script";
	} else if (name.begins_with("Metadata/")) {
		name = "metadata/" + name.substr(9);
	}
	const StringName name_sn = name;

	for (const NodePath &E : nodes) {
		const Node *n = es->get_node_or_null(E);
		if (!n) {
			continue;
		}

		bool found;
		r_ret = n->get(name_sn, &found);
		if (found) {
			return true;
		}
	}

	return false;
}

void MultiNodeEdit::_get_property_list(List<PropertyInfo> *p_list) const {
	HashMap<String, PLData> usage;

	Node *es = EditorNode::get_singleton()->get_edited_scene();
	if (!es) {
		return;
	}

	int nc = 0;

	LocalVector<PLData *> data_list;

	for (const NodePath &E : nodes) {
		Node *n = es->get_node_or_null(E);
		if (!n) {
			continue;
		}

		List<PropertyInfo> plist;
		n->get_property_list(&plist, true);

		for (PropertyInfo &F : plist) {
			if (F.name == "script") {
				continue; // Added later manually, since this is intercepted before being set (check Variant Object::get()).
			} else if (F.name.begins_with("metadata/")) {
				F.name = "Metadata/" + F.name.substr(9);
			}

			PLData *usage_data = usage.getptr(F.name);
			if (!usage_data) {
				PLData pld;
				pld.uses = 1;
				pld.info = F;
				HashMap<String, MultiNodeEdit::PLData>::Iterator I = usage.insert(F.name, pld);
				data_list.push_back(&I->value);
				continue;
			}

			// Make sure only properties with matching PropertyInfo data will appear.
			if (usage_data->info.name == F.name &&
					usage_data->info.type == F.type &&
					usage_data->info.class_name == F.class_name &&
					usage_data->info.hint == F.hint &&
					usage_data->info.hint_string == F.hint_string) {
				if (usage_data->info.usage != F.usage) {
					// Checkable properties (mostly theme items) need special treatment.
					if (usage_data->info.usage & PROPERTY_USAGE_CHECKABLE && F.usage & PROPERTY_USAGE_CHECKABLE) {
						if (usage_data->info.usage & PROPERTY_USAGE_CHECKED) {
							F.usage |= PROPERTY_USAGE_STORAGE | PROPERTY_USAGE_CHECKED;
						} else {
							F.usage &= ~(PROPERTY_USAGE_STORAGE | PROPERTY_USAGE_CHECKED);
						}

						if (usage_data->info.usage != F.usage) {
							continue;
						}
					}
				}

				usage_data->uses++;
			}
		}

		nc++;
	}

	for (const PLData *E : data_list) {
		if (nc == E->uses) {
			p_list->push_back(E->info);
		}
	}

	p_list->push_back(PropertyInfo(Variant::OBJECT, "scripts", PROPERTY_HINT_RESOURCE_TYPE, Script::get_class_static()));
}

String MultiNodeEdit::_get_editor_name() const {
	return vformat(TTR("%s (%d Selected)"), get_edited_class_name(), get_node_count());
}

bool MultiNodeEdit::_property_can_revert(const StringName &p_name) const {
	Node *es = EditorNode::get_singleton()->get_edited_scene();
	if (!es) {
		return false;
	}

	if (ClassDB::has_property(get_edited_class_name(), p_name)) {
		for (const NodePath &E : nodes) {
			Node *node = es->get_node_or_null(E);
			if (node) {
				return true;
			}
		}

		return false;
	}

	// Don't show the revert button if the edited class doesn't have the property.
	return false;
}

bool MultiNodeEdit::_property_get_revert(const StringName &p_name, Variant &r_property) const {
	Node *es = EditorNode::get_singleton()->get_edited_scene();
	if (!es) {
		return false;
	}

	for (const NodePath &E : nodes) {
		Node *node = es->get_node_or_null(E);
		if (!node) {
			continue;
		}

		// Check if property can revert before using class default.
		if (node->property_can_revert(p_name)) {
			r_property = node->property_get_revert(p_name);
		} else {
			bool is_valid = false;
			r_property = PropertyUtils::get_property_default_value(node, p_name, &is_valid);
			if (!is_valid) {
				r_property = ClassDB::class_get_default_property_value(node->get_class_name(), p_name);
			}
		}
		return true;
	}

	return false;
}

void MultiNodeEdit::_queue_notify_property_list_changed() {
	if (notify_property_list_changed_pending) {
		return;
	}
	notify_property_list_changed_pending = true;
	callable_mp(this, &MultiNodeEdit::_notify_property_list_changed).call_deferred();
}

void MultiNodeEdit::_notify_property_list_changed() {
	notify_property_list_changed_pending = false;
	notify_property_list_changed();
}

void MultiNodeEdit::add_node(const NodePath &p_node) {
	nodes.push_back(p_node);

	Node *es = EditorNode::get_singleton()->get_edited_scene();
	if (es) {
		Node *node = es->get_node_or_null(p_node);
		if (node) {
			node->connect(CoreStringName(property_list_changed), callable_mp(this, &MultiNodeEdit::_queue_notify_property_list_changed));
		}
	}
}

int MultiNodeEdit::get_node_count() const {
	return nodes.size();
}

NodePath MultiNodeEdit::get_node(int p_index) const {
	ERR_FAIL_INDEX_V(p_index, get_node_count(), NodePath());
	return nodes[p_index];
}

StringName MultiNodeEdit::get_edited_class_name() const {
	Node *es = EditorNode::get_singleton()->get_edited_scene();
	if (!es) {
		return SNAME("Node");
	}

	StringName class_name;
	for (const NodePath &E : nodes) {
		Node *node = es->get_node_or_null(E);
		if (!node) {
			continue;
		}

		const StringName node_class_name = node->get_class_name();
		if (class_name == StringName()) {
			class_name = node_class_name;
			if (class_name == SNAME("Node")) {
				return SNAME("Node");
			}
			continue;
		}

		while (class_name != node_class_name && !ClassDB::is_parent_class(node_class_name, class_name)) {
			class_name = ClassDB::get_parent_class(class_name);
			if (class_name == SNAME("Node") || class_name == StringName()) {
				return SNAME("Node");
			}
		}
	}

	if (class_name == StringName()) {
		return SNAME("Node");
	}

	return class_name;
}

void MultiNodeEdit::set_property_field(const StringName &p_property, const Variant &p_value, const String &p_field) {
	_set_impl(p_property, p_value, p_field);
}

void MultiNodeEdit::_bind_methods() {
	ClassDB::bind_method("_hide_script_from_inspector", &MultiNodeEdit::_hide_script_from_inspector);
	ClassDB::bind_method("_hide_metadata_from_inspector", &MultiNodeEdit::_hide_metadata_from_inspector);
	ClassDB::bind_method("_get_editor_name", &MultiNodeEdit::_get_editor_name);
}
