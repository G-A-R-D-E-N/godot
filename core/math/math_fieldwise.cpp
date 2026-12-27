/**************************************************************************/
/*  math_fieldwise.cpp                                                    */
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

#ifdef DEBUG_ENABLED

#include "math_fieldwise.h"

#define SETUP_TYPE(m_type) \
	m_type source = p_source; \
	m_type target = p_target;

Variant fieldwise_assign(const Variant &p_target, const Variant &p_source, const String &p_field) {
	ERR_FAIL_COND_V(p_target.get_type() != p_source.get_type(), p_target);

	const int field_len = p_field.length();
	const char32_t c0 = field_len >= 1 ? p_field[0] : 0;
	const char32_t c1 = field_len >= 2 ? p_field[1] : 0;

	/* clang-format makes a mess of this macro usage */
	/* clang-format off */

	switch (p_source.get_type()) {
		case Variant::VECTOR2: {
			SETUP_TYPE(Vector2)
			if (field_len == 1) {
				if (c0 == 'x') {
					target.x = source.x;
				} else if (c0 == 'y') {
					target.y = source.y;
				}
			}
			return target;
		}

		case Variant::VECTOR2I: {
			SETUP_TYPE(Vector2i)
			if (field_len == 1) {
				if (c0 == 'x') {
					target.x = source.x;
				} else if (c0 == 'y') {
					target.y = source.y;
				}
			}
			return target;
		}

		case Variant::RECT2: {
			SETUP_TYPE(Rect2)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.position.x = source.position.x; break;
					case 'y': target.position.y = source.position.y; break;
					case 'w': target.size.x = source.size.x; break;
					case 'h': target.size.y = source.size.y; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::RECT2I: {
			SETUP_TYPE(Rect2i)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.position.x = source.position.x; break;
					case 'y': target.position.y = source.position.y; break;
					case 'w': target.size.x = source.size.x; break;
					case 'h': target.size.y = source.size.y; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::VECTOR3: {
			SETUP_TYPE(Vector3)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.x = source.x; break;
					case 'y': target.y = source.y; break;
					case 'z': target.z = source.z; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::VECTOR3I: {
			SETUP_TYPE(Vector3i)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.x = source.x; break;
					case 'y': target.y = source.y; break;
					case 'z': target.z = source.z; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::VECTOR4: {
			SETUP_TYPE(Vector4)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.x = source.x; break;
					case 'y': target.y = source.y; break;
					case 'z': target.z = source.z; break;
					case 'w': target.w = source.w; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::VECTOR4I: {
			SETUP_TYPE(Vector4i)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.x = source.x; break;
					case 'y': target.y = source.y; break;
					case 'z': target.z = source.z; break;
					case 'w': target.w = source.w; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::PLANE: {
			SETUP_TYPE(Plane)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.normal.x = source.normal.x; break;
					case 'y': target.normal.y = source.normal.y; break;
					case 'z': target.normal.z = source.normal.z; break;
					case 'd': target.d = source.d; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::QUATERNION: {
			SETUP_TYPE(Quaternion)
			if (field_len == 1) {
				switch (c0) {
					case 'x': target.x = source.x; break;
					case 'y': target.y = source.y; break;
					case 'z': target.z = source.z; break;
					case 'w': target.w = source.w; break;
					default: break;
				}
			}
			return target;
		}

		case Variant::AABB: {
			SETUP_TYPE(AABB)
			if (field_len == 2) {
				if (c0 == 'p') {
					switch (c1) {
						case 'x': target.position.x = source.position.x; break;
						case 'y': target.position.y = source.position.y; break;
						case 'z': target.position.z = source.position.z; break;
						default: break;
					}
				} else if (c0 == 's') {
					switch (c1) {
						case 'x': target.size.x = source.size.x; break;
						case 'y': target.size.y = source.size.y; break;
						case 'z': target.size.z = source.size.z; break;
						default: break;
					}
				}
			}
			return target;
		}

		case Variant::TRANSFORM2D: {
			SETUP_TYPE(Transform2D)
			if (field_len == 2) {
				int col = -1;
				switch (c0) {
					case 'x': col = 0; break;
					case 'y': col = 1; break;
					case 'o': col = 2; break;
					default: break;
				}
				if (col >= 0) {
					if (c1 == 'x') {
						target.columns[col][0] = source.columns[col][0];
					} else if (c1 == 'y') {
						target.columns[col][1] = source.columns[col][1];
					}
				}
			}
			return target;
		}

		case Variant::BASIS: {
			SETUP_TYPE(Basis)
			if (field_len == 2) {
				int row = -1;
				int col = -1;
				switch (c0) {
					case 'x': row = 0; break;
					case 'y': row = 1; break;
					case 'z': row = 2; break;
					default: break;
				}
				switch (c1) {
					case 'x': col = 0; break;
					case 'y': col = 1; break;
					case 'z': col = 2; break;
					default: break;
				}
				if (row >= 0 && col >= 0) {
					target.rows[row][col] = source.rows[row][col];
				}
			}
			return target;
		}

		case Variant::TRANSFORM3D: {
			SETUP_TYPE(Transform3D)
			if (field_len == 2) {
				int row = -1;
				switch (c0) {
					case 'x': row = 0; break;
					case 'y': row = 1; break;
					case 'z': row = 2; break;
					default: break;
				}
				if (row >= 0) {
					switch (c1) {
						case 'x': target.basis.rows[row][0] = source.basis.rows[row][0]; break;
						case 'y': target.basis.rows[row][1] = source.basis.rows[row][1]; break;
						case 'z': target.basis.rows[row][2] = source.basis.rows[row][2]; break;
						case 'o': target.origin[row] = source.origin[row]; break;
						default: break;
					}
				}
			}
			return target;
		}

		case Variant::PROJECTION: {
			SETUP_TYPE(Projection)
			if (field_len == 2) {
				if (c1 == 'o') {
					switch (c0) {
						case 'x': target.columns[3].x = source.columns[3].x; break;
						case 'y': target.columns[3].y = source.columns[3].y; break;
						case 'z': target.columns[3].z = source.columns[3].z; break;
						case 'w': target.columns[3].w = source.columns[3].w; break;
						default: break;
					}
				} else {
					int col = -1;
					switch (c0) {
						case 'x': col = 0; break;
						case 'y': col = 1; break;
						case 'z': col = 2; break;
						default: break;
					}
					if (col >= 0) {
						switch (c1) {
							case 'x': target.columns[col].x = source.columns[col].x; break;
							case 'y': target.columns[col].y = source.columns[col].y; break;
							case 'z': target.columns[col].z = source.columns[col].z; break;
							case 'w': target.columns[col].w = source.columns[col].w; break;
							default: break;
						}
					}
				}
			}
			return target;
		}

		default: {
			ERR_FAIL_V(p_target);
		}
	}
	/* clang-format on */
}

#endif // DEBUG_ENABLED
