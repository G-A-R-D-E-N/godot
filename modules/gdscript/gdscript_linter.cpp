/**************************************************************************/
/*  gdscript_linter.cpp                                                   */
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

#include "gdscript_linter.h"

#ifdef DEBUG_ENABLED

#include "core/typedefs.h"
#include "servers/text/text_server.h"

#include "modules/gdscript/gdscript_parser.h"

// Checks ===========================================================================

struct ConfusableIdentifier final {
private:
	static void check_identifier_with_ts(const GDScriptParser::IdentifierNode *p_identifier, GDScriptParser &p_sink, TextServer *p_ts) {
		if (p_identifier && p_identifier->start_line != -1 && p_ts->spoof_check(p_identifier->name)) {
			p_sink.push_warning(p_identifier, GDScriptWarning::CONFUSABLE_IDENTIFIER, p_identifier->name.string());
		}
	}

public:
	static void check_node(const GDScriptParser::Node *p_node, GDScriptParser &p_sink, TextServer *p_ts) {
		switch (p_node->type) {
			case GDScriptParser::Node::VARIABLE:
			case GDScriptParser::Node::CONSTANT:
			case GDScriptParser::Node::PARAMETER: {
				check_identifier_with_ts(static_cast<const GDScriptParser::AssignableNode *>(p_node)->identifier, p_sink, p_ts);
			} break;
			case GDScriptParser::Node::CLASS: {
				check_identifier_with_ts(static_cast<const GDScriptParser::ClassNode *>(p_node)->identifier, p_sink, p_ts);
			} break;
			case GDScriptParser::Node::ENUM: {
				const GDScriptParser::EnumNode *en = static_cast<const GDScriptParser::EnumNode *>(p_node);
				check_identifier_with_ts(en->identifier, p_sink, p_ts);
				for (const GDScriptParser::EnumNode::Value &value : en->values) {
					check_identifier_with_ts(value.identifier, p_sink, p_ts);
				}
			} break;
			case GDScriptParser::Node::FOR: {
				check_identifier_with_ts(static_cast<const GDScriptParser::ForNode *>(p_node)->variable, p_sink, p_ts);
			} break;
			case GDScriptParser::Node::FUNCTION: {
				check_identifier_with_ts(static_cast<const GDScriptParser::FunctionNode *>(p_node)->identifier, p_sink, p_ts);
			} break;
			case GDScriptParser::Node::PATTERN: {
				const GDScriptParser::PatternNode *pat = static_cast<const GDScriptParser::PatternNode *>(p_node);
				if (pat->pattern_type == GDScriptParser::PatternNode::PT_BIND) {
					check_identifier_with_ts(pat->bind, p_sink, p_ts);
				}
			} break;
			case GDScriptParser::Node::SIGNAL: {
				check_identifier_with_ts(static_cast<const GDScriptParser::SignalNode *>(p_node)->identifier, p_sink, p_ts);
			} break;
			default:
				break;
		}
	}
};

struct OnreadyWithCast final {
	static void check_variable(const GDScriptParser::VariableNode *p_variable, GDScriptParser &p_sink) {
		if (!p_variable->onready || !p_variable->initializer || p_variable->initializer->type != GDScriptParser::Node::CAST) {
			return;
		}

		const GDScriptParser::CastNode *cast = static_cast<const GDScriptParser::CastNode *>(p_variable->initializer);
		if (!cast->operand || cast->operand->type != GDScriptParser::Node::GET_NODE) {
			return;
		}

		const GDScriptParser::GetNodeNode *get_node = static_cast<const GDScriptParser::GetNodeNode *>(cast->operand);
		p_sink.push_warning(cast, GDScriptWarning::ONREADY_WITH_CAST, (get_node->use_dollar ? "$" : "%") + get_node->full_path);
	}
};

// Infrastructure ===================================================================

Error GDScriptLinter::lint() {
	// We use the fact that all nodes form a linked list for memory management purposes to iterate all nodes without actually walking the tree.
	// The iteration order is undefined, this should not matter since the tree is immutable for the linter.
	const Ref<TextServer> &ts_ref = TextServerManager::get_singleton()->get_primary_interface();
	TextServer *ts = (ts_ref.is_valid() && ts_ref->has_feature(TextServer::FEATURE_UNICODE_SECURITY)) ? ts_ref.ptr() : nullptr;
	GDScriptParser::Node *curr = tree->list;
	for (; curr != nullptr; curr = curr->next) {
		if (curr->start_line == -1) {
			// Sometimes we allocate synthetic nodes with no correspondence in code e.g. identifiers containing the synthetic names of getter functions.
			// We shouldn't analyze those nodes directly, since suppressing them with `@warning_ignore` would be impossible.
			continue;
		}
		if (ts) {
			ConfusableIdentifier::check_node(curr, *tree, ts);
		}
		if (curr->type == GDScriptParser::Node::VARIABLE) {
			OnreadyWithCast::check_variable(static_cast<const GDScriptParser::VariableNode *>(curr), *tree);
		}
	}

	tree->apply_pending_warnings();
	return tree->get_errors().is_empty() ? OK : ERR_PARSE_ERROR;
}

#endif // DEBUG_ENABLED
