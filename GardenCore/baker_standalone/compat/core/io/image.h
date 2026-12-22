/**************************************************************************/
/*  image.h                                                               */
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

#pragma once

#include "core/error/error_list.h"
#include "core/math/math_types.h"
#include "core/object/ref_counted.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"

#include <cstdint>

class Image : public RefCounted {
public:
	static constexpr int MAX_WIDTH = 16384;
	static constexpr int MAX_HEIGHT = 16384;

	// Exact enum order matching core/io/image.h.
	enum Format : int32_t {
		FORMAT_L8,
		FORMAT_LA8,
		FORMAT_R8,
		FORMAT_RG8,
		FORMAT_RGB8,
		FORMAT_RGBA8,
		FORMAT_RGBA4444,
		FORMAT_RGB565,
		FORMAT_RF,
		FORMAT_RGF,
		FORMAT_RGBF,
		FORMAT_RGBAF,
		FORMAT_RH,
		FORMAT_RGH,
		FORMAT_RGBH,
		FORMAT_RGBAH,
		FORMAT_RGBE9995,
		FORMAT_DXT1,
		FORMAT_DXT3,
		FORMAT_DXT5,
		FORMAT_RGTC_R,
		FORMAT_RGTC_RG,
		FORMAT_BPTC_RGBA,
		FORMAT_BPTC_RGBF,
		FORMAT_BPTC_RGBFU,
		FORMAT_ETC,
		FORMAT_ETC2_R11,
		FORMAT_ETC2_R11S,
		FORMAT_ETC2_RG11,
		FORMAT_ETC2_RG11S,
		FORMAT_ETC2_RGB8,
		FORMAT_ETC2_RGBA8,
		FORMAT_ETC2_RGB8A1,
		FORMAT_ETC2_RA_AS_RG,
		FORMAT_DXT5_RA_AS_RG,
		FORMAT_ASTC_4x4,
		FORMAT_ASTC_4x4_HDR,
		FORMAT_ASTC_8x8,
		FORMAT_ASTC_8x8_HDR,
		FORMAT_R16,
		FORMAT_RG16,
		FORMAT_RGB16,
		FORMAT_RGBA16,
		FORMAT_R16I,
		FORMAT_RG16I,
		FORMAT_RGB16I,
		FORMAT_RGBA16I,
		FORMAT_ASTC_6x6,
		FORMAT_ASTC_6x6_HDR,
		FORMAT_MAX
	};

	enum Interpolation {
		INTERPOLATE_NEAREST,
		INTERPOLATE_BILINEAR,
		INTERPOLATE_CUBIC,
		INTERPOLATE_TRILINEAR,
		INTERPOLATE_LANCZOS,
	};

private:
	int width = 0;
	int height = 0;
	bool mipmaps = false;
	Format format = FORMAT_L8;
	Vector<uint8_t> data;

public:
	Image() = default;

	static Ref<Image> create_empty(int p_width, int p_height, bool p_use_mipmaps, Format p_format);
	static Ref<Image> create_from_data(int p_width, int p_height, bool p_use_mipmaps, Format p_format, const Vector<uint8_t> &p_data);

	static int get_format_pixel_size(Format p_format);
	static bool is_format_compressed(Format p_format);
	static bool can_decompress(const String &p_format_tag);

	int get_width() const { return width; }
	int get_height() const { return height; }
	Format get_format() const { return format; }
	bool has_mipmaps() const { return mipmaps; }
	bool is_empty() const { return data.is_empty() || width <= 0 || height <= 0; }
	bool is_compressed() const { return is_format_compressed(format); }
	Vector<uint8_t> get_data() const { return data; }
	int64_t get_mipmap_offset(int p_mipmap) const;

	Error load_dds_from_buffer(const Vector<uint8_t> &p_buffer);
	Error decompress();
	void convert(Format p_new_format);
	void clear_mipmaps();
	Error generate_mipmaps(bool p_renormalize = false);
	void shrink_x2();
	void resize(int p_width, int p_height, Interpolation p_interpolation = INTERPOLATE_BILINEAR);

	Color get_pixel(int p_x, int p_y) const;
	void set_pixel(int p_x, int p_y, const Color &p_color);
};
