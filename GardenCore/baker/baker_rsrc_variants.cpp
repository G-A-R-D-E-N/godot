/**************************************************************************/
/*  baker_rsrc_variants.cpp                                               */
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

#include "baker_rsrc_variants.h"

namespace GardenBaker {

namespace {

enum RsrcVariantTag : uint32_t {
	RSRC_VARIANT_NIL = 1,
	RSRC_VARIANT_BOOL = 2,
	RSRC_VARIANT_INT = 3,
	RSRC_VARIANT_FLOAT = 4,
	RSRC_VARIANT_STRING = 5,
	RSRC_VARIANT_VECTOR2 = 10,
	RSRC_VARIANT_RECT2 = 11,
	RSRC_VARIANT_VECTOR3 = 12,
	RSRC_VARIANT_PLANE = 13,
	RSRC_VARIANT_QUATERNION = 14,
	RSRC_VARIANT_AABB = 15,
	RSRC_VARIANT_BASIS = 16,
	RSRC_VARIANT_TRANSFORM3D = 17,
	RSRC_VARIANT_TRANSFORM2D = 18,
	RSRC_VARIANT_COLOR = 20,
	RSRC_VARIANT_NODE_PATH = 22,
	RSRC_VARIANT_PACKED_BYTE_ARRAY = 31,
	RSRC_VARIANT_PACKED_INT32_ARRAY = 32,
	RSRC_VARIANT_PACKED_FLOAT32_ARRAY = 33,
	RSRC_VARIANT_PACKED_STRING_ARRAY = 34,
	RSRC_VARIANT_PACKED_VECTOR3_ARRAY = 35,
	RSRC_VARIANT_PACKED_COLOR_ARRAY = 36,
	RSRC_VARIANT_PACKED_VECTOR2_ARRAY = 37,
	RSRC_VARIANT_INT64 = 40,
	RSRC_VARIANT_DOUBLE = 41,
	RSRC_VARIANT_STRING_NAME = 44,
	RSRC_VARIANT_VECTOR2I = 45,
	RSRC_VARIANT_RECT2I = 46,
	RSRC_VARIANT_VECTOR3I = 47,
	RSRC_VARIANT_PACKED_INT64_ARRAY = 48,
	RSRC_VARIANT_PACKED_FLOAT64_ARRAY = 49,
	RSRC_VARIANT_VECTOR4 = 50,
	RSRC_VARIANT_VECTOR4I = 51,
	RSRC_VARIANT_PROJECTION = 52,
	RSRC_VARIANT_PACKED_VECTOR4_ARRAY = 53,
};

void write_node_path_ref(RsrcByteSink &r_out, const String &p_s, const RsrcStringTable &p_st) {
	const uint32_t *idx = p_st.map.getptr(p_s);
	if (idx != nullptr) {
		r_out.put_u32(*idx);
	} else {
		r_out.put_unicode_string(p_s, true);
	}
}

bool write_scalar_variant(RsrcByteSink &r_out, const Variant &p_var, const RsrcStringTable &p_st) {
	switch (p_var.get_type()) {
		case Variant::NIL:
			r_out.put_u32(RSRC_VARIANT_NIL);
			return true;
		case Variant::BOOL:
			r_out.put_u32(RSRC_VARIANT_BOOL);
			r_out.put_u32(bool(p_var) ? 1U : 0U);
			return true;
		case Variant::INT: {
			const int64_t val = p_var;
			if (val > 0x7FFFFFFFLL || val < -0x80000000LL) {
				r_out.put_u32(RSRC_VARIANT_INT64);
				r_out.put_u64(static_cast<uint64_t>(val));
			} else {
				r_out.put_u32(RSRC_VARIANT_INT);
				r_out.put_u32(static_cast<uint32_t>(static_cast<int32_t>(val)));
			}
			return true;
		}
		case Variant::FLOAT: {
			const double d = p_var;
			const float fl = static_cast<float>(d);
			if (static_cast<double>(fl) != d) {
				r_out.put_u32(RSRC_VARIANT_DOUBLE);
				r_out.put_f64(d);
			} else {
				r_out.put_u32(RSRC_VARIANT_FLOAT);
				r_out.put_real(static_cast<real_t>(fl));
			}
			return true;
		}
		case Variant::STRING:
			r_out.put_u32(RSRC_VARIANT_STRING);
			r_out.put_unicode_string(String(p_var));
			return true;
		case Variant::STRING_NAME:
			r_out.put_u32(RSRC_VARIANT_STRING_NAME);
			r_out.put_unicode_string(String(p_var));
			return true;
		case Variant::NODE_PATH: {
			const NodePath np = p_var;
			r_out.put_u32(RSRC_VARIANT_NODE_PATH);
			r_out.put_u16(static_cast<uint16_t>(np.get_name_count()));
			const uint16_t snc = static_cast<uint16_t>(np.get_subname_count()) | (np.is_absolute() ? 0x8000U : 0U);
			r_out.put_u16(snc);
			for (int i = 0; i < np.get_name_count(); i++) {
				write_node_path_ref(r_out, String(np.get_name(i)), p_st);
			}
			for (int i = 0; i < np.get_subname_count(); i++) {
				write_node_path_ref(r_out, String(np.get_subname(i)), p_st);
			}
			return true;
		}
		default:
			return false;
	}
}

bool write_vec_variant(RsrcByteSink &r_out, const Variant &p_var) {
	switch (p_var.get_type()) {
		case Variant::VECTOR2: {
			const Vector2 v = p_var;
			r_out.put_u32(RSRC_VARIANT_VECTOR2);
			r_out.put_real(v.x);
			r_out.put_real(v.y);
			return true;
		}
		case Variant::VECTOR2I: {
			const Vector2i v = p_var;
			r_out.put_u32(RSRC_VARIANT_VECTOR2I);
			r_out.put_u32(static_cast<uint32_t>(v.x));
			r_out.put_u32(static_cast<uint32_t>(v.y));
			return true;
		}
		case Variant::RECT2: {
			const Rect2 v = p_var;
			r_out.put_u32(RSRC_VARIANT_RECT2);
			r_out.put_real(v.position.x);
			r_out.put_real(v.position.y);
			r_out.put_real(v.size.x);
			r_out.put_real(v.size.y);
			return true;
		}
		case Variant::RECT2I: {
			const Rect2i v = p_var;
			r_out.put_u32(RSRC_VARIANT_RECT2I);
			r_out.put_u32(static_cast<uint32_t>(v.position.x));
			r_out.put_u32(static_cast<uint32_t>(v.position.y));
			r_out.put_u32(static_cast<uint32_t>(v.size.x));
			r_out.put_u32(static_cast<uint32_t>(v.size.y));
			return true;
		}
		case Variant::VECTOR3: {
			const Vector3 v = p_var;
			r_out.put_u32(RSRC_VARIANT_VECTOR3);
			r_out.put_real(v.x);
			r_out.put_real(v.y);
			r_out.put_real(v.z);
			return true;
		}
		case Variant::VECTOR3I: {
			const Vector3i v = p_var;
			r_out.put_u32(RSRC_VARIANT_VECTOR3I);
			r_out.put_u32(static_cast<uint32_t>(v.x));
			r_out.put_u32(static_cast<uint32_t>(v.y));
			r_out.put_u32(static_cast<uint32_t>(v.z));
			return true;
		}
		case Variant::VECTOR4: {
			const Vector4 v = p_var;
			r_out.put_u32(RSRC_VARIANT_VECTOR4);
			r_out.put_real(v.x);
			r_out.put_real(v.y);
			r_out.put_real(v.z);
			r_out.put_real(v.w);
			return true;
		}
		case Variant::VECTOR4I: {
			const Vector4i v = p_var;
			r_out.put_u32(RSRC_VARIANT_VECTOR4I);
			r_out.put_u32(static_cast<uint32_t>(v.x));
			r_out.put_u32(static_cast<uint32_t>(v.y));
			r_out.put_u32(static_cast<uint32_t>(v.z));
			r_out.put_u32(static_cast<uint32_t>(v.w));
			return true;
		}
		case Variant::COLOR: {
			const Color v = p_var;
			r_out.put_u32(RSRC_VARIANT_COLOR);
			r_out.put_f32(v.r);
			r_out.put_f32(v.g);
			r_out.put_f32(v.b);
			r_out.put_f32(v.a);
			return true;
		}
		default:
			return false;
	}
}

bool write_spatial_variant(RsrcByteSink &r_out, const Variant &p_var) {
	switch (p_var.get_type()) {
		case Variant::PLANE: {
			const Plane v = p_var;
			r_out.put_u32(RSRC_VARIANT_PLANE);
			r_out.put_real(v.normal.x);
			r_out.put_real(v.normal.y);
			r_out.put_real(v.normal.z);
			r_out.put_real(v.d);
			return true;
		}
		case Variant::QUATERNION: {
			const Quaternion v = p_var;
			r_out.put_u32(RSRC_VARIANT_QUATERNION);
			r_out.put_real(v.x);
			r_out.put_real(v.y);
			r_out.put_real(v.z);
			r_out.put_real(v.w);
			return true;
		}
		case Variant::AABB: {
			const AABB v = p_var;
			r_out.put_u32(RSRC_VARIANT_AABB);
			r_out.put_real(v.position.x);
			r_out.put_real(v.position.y);
			r_out.put_real(v.position.z);
			r_out.put_real(v.size.x);
			r_out.put_real(v.size.y);
			r_out.put_real(v.size.z);
			return true;
		}
		case Variant::TRANSFORM2D: {
			const Transform2D v = p_var;
			r_out.put_u32(RSRC_VARIANT_TRANSFORM2D);
			for (int c = 0; c < 3; c++) {
				r_out.put_real(v.columns[c].x);
				r_out.put_real(v.columns[c].y);
			}
			return true;
		}
		case Variant::BASIS: {
			const Basis v = p_var;
			r_out.put_u32(RSRC_VARIANT_BASIS);
			for (int r = 0; r < 3; r++) {
				r_out.put_real(v.rows[r].x);
				r_out.put_real(v.rows[r].y);
				r_out.put_real(v.rows[r].z);
			}
			return true;
		}
		case Variant::TRANSFORM3D: {
			const Transform3D v = p_var;
			r_out.put_u32(RSRC_VARIANT_TRANSFORM3D);
			for (int r = 0; r < 3; r++) {
				r_out.put_real(v.basis.rows[r].x);
				r_out.put_real(v.basis.rows[r].y);
				r_out.put_real(v.basis.rows[r].z);
			}
			r_out.put_real(v.origin.x);
			r_out.put_real(v.origin.y);
			r_out.put_real(v.origin.z);
			return true;
		}
		case Variant::PROJECTION: {
			const Projection v = p_var;
			r_out.put_u32(RSRC_VARIANT_PROJECTION);
			for (int c = 0; c < 4; c++) {
				r_out.put_real(v.columns[c].x);
				r_out.put_real(v.columns[c].y);
				r_out.put_real(v.columns[c].z);
				r_out.put_real(v.columns[c].w);
			}
			return true;
		}
		default:
			return false;
	}
}

template <typename T>
void write_raw_packed(RsrcByteSink &r_out, uint32_t p_tag, const Vector<T> &p_arr) {
	const uint32_t len = static_cast<uint32_t>(p_arr.size());
	r_out.put_u32(p_tag);
	r_out.put_u32(len);
	r_out.put_bytes(p_arr.ptr(), static_cast<size_t>(len) * sizeof(T));
}

bool write_packed_array_variant(RsrcByteSink &r_out, const Variant &p_var) {
	static_assert(sizeof(Vector2) == 2 * sizeof(real_t), "Unexpected Vector2 layout");
	static_assert(sizeof(Vector3) == 3 * sizeof(real_t), "Unexpected Vector3 layout");
	static_assert(sizeof(Color) == 4 * sizeof(float), "Unexpected Color layout");
	static_assert(sizeof(Vector4) == 4 * sizeof(real_t), "Unexpected Vector4 layout");

	switch (p_var.get_type()) {
		case Variant::PACKED_BYTE_ARRAY: {
			const PackedByteArray arr = p_var;
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_BYTE_ARRAY, arr);
			r_out.pad4(static_cast<size_t>(arr.size()));
			return true;
		}
		case Variant::PACKED_INT32_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_INT32_ARRAY, PackedInt32Array(p_var));
			return true;
		case Variant::PACKED_INT64_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_INT64_ARRAY, PackedInt64Array(p_var));
			return true;
		case Variant::PACKED_FLOAT32_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_FLOAT32_ARRAY, PackedFloat32Array(p_var));
			return true;
		case Variant::PACKED_FLOAT64_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_FLOAT64_ARRAY, PackedFloat64Array(p_var));
			return true;
		case Variant::PACKED_STRING_ARRAY: {
			const PackedStringArray arr = p_var;
			r_out.put_u32(RSRC_VARIANT_PACKED_STRING_ARRAY);
			r_out.put_u32(static_cast<uint32_t>(arr.size()));
			for (int64_t i = 0; i < arr.size(); i++) {
				r_out.put_unicode_string(arr[i]);
			}
			return true;
		}
		case Variant::PACKED_VECTOR2_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_VECTOR2_ARRAY, PackedVector2Array(p_var));
			return true;
		case Variant::PACKED_VECTOR3_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_VECTOR3_ARRAY, PackedVector3Array(p_var));
			return true;
		case Variant::PACKED_COLOR_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_COLOR_ARRAY, PackedColorArray(p_var));
			return true;
		case Variant::PACKED_VECTOR4_ARRAY:
			write_raw_packed(r_out, RSRC_VARIANT_PACKED_VECTOR4_ARRAY, PackedVector4Array(p_var));
			return true;
		default:
			return false;
	}
}

} // namespace

bool write_rsrc_variant_value(RsrcByteSink &r_out, const Variant &p_var, const RsrcStringTable &p_st, String &r_error) {
	if (p_var.get_type() == Variant::NODE_PATH) {
		const NodePath np = p_var;
		if (np.get_name_count() > 0xFFFF || np.get_subname_count() > 0x7FFF) {
			r_error = vformat("NodePath has too many components for RSRC (%d names, %d subnames)", np.get_name_count(), np.get_subname_count());
			return false;
		}
	}
	if (write_scalar_variant(r_out, p_var, p_st) ||
			write_vec_variant(r_out, p_var) ||
			write_spatial_variant(r_out, p_var) ||
			write_packed_array_variant(r_out, p_var)) {
		return true;
	}
	r_error = vformat("unsupported RSRC variant type (%d)", static_cast<int>(p_var.get_type()));
	return false;
}

} // namespace GardenBaker
