/**************************************************************************/
/*  portable_compressed_texture.cpp                                       */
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

#include "portable_compressed_texture.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/io/marshalls.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "scene/resources/bit_map.h"
#include "servers/rendering/rendering_server.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
#include "modules/texture_streaming/texture_streaming.h"
#endif

static const char *compression_mode_names[7] = {
	"Lossless", "Lossy", "Basis Universal", "S3TC", "ETC2", "BPTC", "ASTC"
};

static PortableCompressedTexture2D::CompressionMode get_expected_compression_mode(Image::Format format) {
	if ((format >= Image::FORMAT_DXT1 && format <= Image::FORMAT_RGTC_RG) || format == Image::FORMAT_DXT5_RA_AS_RG) {
		return PortableCompressedTexture2D::COMPRESSION_MODE_S3TC;
	} else if (format >= Image::FORMAT_ETC && format <= Image::FORMAT_ETC2_RA_AS_RG) {
		return PortableCompressedTexture2D::COMPRESSION_MODE_ETC2;
	} else if (format >= Image::FORMAT_BPTC_RGBA && format <= Image::FORMAT_BPTC_RGBFU) {
		return PortableCompressedTexture2D::COMPRESSION_MODE_BPTC;
	} else if ((format >= Image::FORMAT_ASTC_4x4 && format <= Image::FORMAT_ASTC_8x8_HDR) || (format >= Image::FORMAT_ASTC_6x6 && format <= Image::FORMAT_ASTC_6x6_HDR)) {
		return PortableCompressedTexture2D::COMPRESSION_MODE_ASTC;
	}
	ERR_FAIL_V(PortableCompressedTexture2D::COMPRESSION_MODE_LOSSLESS);
}

static bool pack_raw_image(const Ref<Image> &p_image, const String &p_path) {
	const uint64_t from_usec = OS::get_singleton()->get_ticks_usec();
	const int64_t size = p_image->get_data_size();
	const uint8_t *data = p_image->ptr();
	Image::UsedChannels channels = Image::USED_CHANNELS_RGB;
	if (p_image->get_format() == Image::FORMAT_RGBA8) {
		uint8_t alpha = 255;
		for (int64_t i = 3; i < size; i += 4) {
			alpha &= data[i];
		}
		channels = alpha == 255 ? Image::USED_CHANNELS_RGB : Image::USED_CHANNELS_RGBA;
	}
	Image::_image_compress_bc_func(p_image.ptr(), channels);
	print_verbose(vformat("[GARDEN_PACKED] %dx%d in %.1f ms on_main=%d path=%s", p_image->get_width(), p_image->get_height(), (OS::get_singleton()->get_ticks_usec() - from_usec) * 0.001, int(Thread::is_main_thread()), p_path));
	return p_image->is_compressed();
}

void PortableCompressedTexture2D::_set_data(const Vector<uint8_t> &p_data) {
	_apply_data(p_data, texture.is_null());
}

void PortableCompressedTexture2D::_apply_data(const Vector<uint8_t> &p_data, bool p_can_stream) {
	if (p_data.is_empty()) {
		return; //nothing to do
	}

	const uint8_t *data = p_data.ptr();
	uint32_t data_size = p_data.size();
	ERR_FAIL_COND(data_size < HEADER_SIZE);
	_stop_streaming();
	compression_mode = CompressionMode(decode_uint16(data));
	DataFormat data_format = DataFormat(decode_uint16(data + 2));
	format = Image::Format(decode_uint32(data + 4));
	uint32_t mipmap_count = decode_uint32(data + 8);
	size.width = decode_uint32(data + 12);
	size.height = decode_uint32(data + 16);
	mipmaps = mipmap_count > 1;

	data += HEADER_SIZE;
	data_size -= HEADER_SIZE;

	Ref<Image> image;
	uint32_t first_mip = 0;
	uint32_t last_mip = 0;
	bool streams = false;

	switch (compression_mode) {
		case COMPRESSION_MODE_LOSSLESS:
		case COMPRESSION_MODE_LOSSY: {
			ImageMemLoadFunc loader_func;
			if (data_format == DATA_FORMAT_UNDEFINED) {
				loader_func = nullptr;
			} else if (data_format == DATA_FORMAT_PNG) {
				loader_func = Image::_png_mem_unpacker_func;
			} else if (data_format == DATA_FORMAT_WEBP) {
				loader_func = Image::_webp_mem_loader_func;
			} else {
				ERR_FAIL();
			}
			Vector<uint8_t> image_data;

			ERR_FAIL_COND(data_size < 4);
			for (uint32_t i = 0; i < mipmap_count; i++) {
				uint32_t mipsize = decode_uint32(data);
				data += 4;
				data_size -= 4;
				ERR_FAIL_COND(mipsize > data_size);
				Ref<Image> img = loader_func == nullptr
						? memnew(Image(data, data_size))
						: Ref<Image>(loader_func(data, data_size));
				ERR_FAIL_COND(img->is_empty());
				if (img->get_format() != format) { // May happen due to webp/png in the tiny mipmaps.
					img->convert(format);
				}
				image_data.append_array(img->get_data());

				data += mipsize;
				data_size -= mipsize;
			}

			image.instantiate(size.width, size.height, mipmaps, format, image_data);

		} break;
		case COMPRESSION_MODE_BASIS_UNIVERSAL: {
			ERR_FAIL_NULL(Image::basis_universal_unpacker_ptr);
			image = Image::basis_universal_unpacker_ptr(data, data_size);
			format = image->get_format();
		} break;
		case COMPRESSION_MODE_S3TC:
		case COMPRESSION_MODE_ETC2:
		case COMPRESSION_MODE_BPTC:
		case COMPRESSION_MODE_ASTC: {
			const int width = int(size.width);
			const int height = int(size.height);
			while (last_mip + 1 < mipmap_count && (MIN(width, height) >> (last_mip + 1)) >= 4 && ((width >> (last_mip + 1)) & 3) == 0 && ((height >> (last_mip + 1)) & 3) == 0) {
				last_mip++;
			}
			const int max_size = GLOBAL_GET_CACHED(int, "rendering/textures/portable_compressed/max_size");
			if (max_size > 0) {
				while (first_mip < last_mip && (MAX(width, height) >> first_mip) > max_size) {
					first_mip++;
				}
			}
			uint32_t skipped_mipmaps = first_mip;
			const bool packs_raw = compression_mode == COMPRESSION_MODE_S3TC && (format == Image::FORMAT_RGB8 || format == Image::FORMAT_RGBA8) && (width & 3) == 0 && (height & 3) == 0 && Image::_image_compress_bc_func != nullptr && GLOBAL_GET_CACHED(bool, "rendering/textures/portable_compressed/pack_raw_data");
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
			if (!packs_raw && p_can_stream && first_mip < last_mip && _find_in_file(p_data)) {
				streams = true;
				skipped_mipmaps = CLAMP(TextureStreaming::get_singleton()->get_initial_mip(), first_mip, last_mip);
				streamed_file.mip = skipped_mipmaps;
				streamed_file.first_mip = first_mip;
			}
#endif
			const int64_t skipped_bytes = skipped_mipmaps > 0 ? Image::get_image_mipmap_offset(size.width, size.height, format, skipped_mipmaps) : 0;
			image.instantiate(int(size.width) >> skipped_mipmaps, int(size.height) >> skipped_mipmaps, mipmaps, format, p_data.slice(HEADER_SIZE + skipped_bytes));
			if (packs_raw && image->get_format() == format && pack_raw_image(image, get_path())) {
				format = image->get_format();
			}
		} break;
	}
	ERR_FAIL_COND(image.is_null());

	if (texture.is_null()) {
		texture = RenderingServer::get_singleton()->texture_2d_create(image);
	} else {
		RID new_texture = RenderingServer::get_singleton()->texture_2d_create(image);
		RenderingServer::get_singleton()->texture_replace(texture, new_texture);
	}

	image_stored = true;
	size_override = size;
	RenderingServer::get_singleton()->texture_set_size_override(texture, size_override.width, size_override.height);
	alpha_cache.unref();

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	if (streams) {
		streaming_state = TextureStreaming::get_singleton()->texture_configure_streaming(texture, format, size.width, size.height, first_mip + 1, last_mip + 1, callable_mp(this, &PortableCompressedTexture2D::_stream_to_mip), streamed_file.mip);
	}
#endif

	if (keep_all_compressed_buffers || keep_compressed_buffer) {
		compressed_buffer = p_data;
	} else {
		compressed_buffer.clear();
	}
}

bool PortableCompressedTexture2D::_find_in_file(const Vector<uint8_t> &p_data) {
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	static constexpr uint32_t SEARCHED_BYTES = 65536;
	static constexpr uint32_t COMPARED_BYTES = HEADER_SIZE + 44;
	const TextureStreaming *streaming = TextureStreaming::get_singleton();
	const String resource_path = get_path();
	if (streaming == nullptr || !streaming->streams_portable_compressed() || resource_path.is_empty() || resource_path.contains("::") || p_data.size() < COMPARED_BYTES) {
		return false;
	}

	if (!GLOBAL_GET_CACHED(bool, "rendering/textures/streaming/stream_uncached_files") && !ResourceCache::has(resource_path)) {
		return false;
	}

	const String path = ResourceLoader::path_remap(resource_path);
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
	if (file.is_null()) {
		return false;
	}
	Vector<uint8_t> start;
	start.resize(MIN(file->get_length(), uint64_t(SEARCHED_BYTES)));
	start.resize(file->get_buffer(start.ptrw(), start.size()));
	if (start.size() < 4 || memcmp(start.ptr(), "RSRC", 4) != 0) {
		return false;
	}

	uint8_t wanted[4 + COMPARED_BYTES];
	encode_uint32(uint32_t(p_data.size()), wanted);
	memcpy(wanted + 4, p_data.ptr(), COMPARED_BYTES);
	for (int64_t i = 4; i + int64_t(sizeof(wanted)) <= start.size(); i++) {
		if (memcmp(start.ptr() + i, wanted, sizeof(wanted)) != 0) {
			continue;
		}
		const uint64_t payload_offset = uint64_t(i) + 4 + HEADER_SIZE;
		const uint32_t payload_size = uint32_t(p_data.size()) - HEADER_SIZE;
		if (payload_offset + payload_size > file->get_length()) {
			return false;
		}
		streamed_file.path = path;
		streamed_file.payload_offset = payload_offset;
		streamed_file.payload_size = payload_size;
		memcpy(streamed_file.header, p_data.ptr(), HEADER_SIZE);
		return true;
	}
#endif
	return false;
}

Ref<Image> PortableCompressedTexture2D::_load_from_mip(uint32_t p_mip) const {
	const int width = int(decode_uint32(streamed_file.header + 12));
	const int height = int(decode_uint32(streamed_file.header + 16));
	const Image::Format file_format = Image::Format(decode_uint32(streamed_file.header + 4));
	const int64_t skipped_bytes = p_mip > 0 ? Image::get_image_mipmap_offset(width, height, file_format, p_mip) : 0;
	ERR_FAIL_COND_V(skipped_bytes >= int64_t(streamed_file.payload_size), Ref<Image>());

	Ref<FileAccess> file = FileAccess::open(streamed_file.path, FileAccess::READ);
	ERR_FAIL_COND_V_MSG(file.is_null(), Ref<Image>(), vformat("Cannot open '%s' to load mipmap %d.", streamed_file.path, p_mip));
	uint8_t header[HEADER_SIZE];
	file->seek(streamed_file.payload_offset - HEADER_SIZE);
	ERR_FAIL_COND_V_MSG(file->get_buffer(header, HEADER_SIZE) != HEADER_SIZE || memcmp(header, streamed_file.header, HEADER_SIZE) != 0, Ref<Image>(), vformat("'%s' changed since it was loaded.", streamed_file.path));

	Vector<uint8_t> bytes;
	bytes.resize(int64_t(streamed_file.payload_size) - skipped_bytes);
	file->seek(streamed_file.payload_offset + uint64_t(skipped_bytes));
	ERR_FAIL_COND_V_MSG(int64_t(file->get_buffer(bytes.ptrw(), bytes.size())) != bytes.size(), Ref<Image>(), vformat("Cannot read mipmap %d of '%s'.", p_mip, streamed_file.path));
	return memnew(Image(width >> p_mip, height >> p_mip, true, file_format, bytes));
}

bool PortableCompressedTexture2D::_stream_to_mip(uint8_t p_mip) {
	const Ref<Image> image = _load_from_mip(p_mip);
	if (image.is_null() || image->is_empty()) {
		return false;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	const RID new_texture = rs->texture_2d_create(image);
	ERR_FAIL_COND_V(new_texture.is_null(), false);
	rs->texture_replace_compatible(texture, new_texture);
	return true;
}

void PortableCompressedTexture2D::_stop_streaming() {
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	if (streaming_state.is_valid() && TextureStreaming::get_singleton() != nullptr) {
		TextureStreaming::get_singleton()->texture_remove(streaming_state);
	}
#endif
	streaming_state = RID();
}

PortableCompressedTexture2D::CompressionMode PortableCompressedTexture2D::get_compression_mode() const {
	return compression_mode;
}
Vector<uint8_t> PortableCompressedTexture2D::_get_data() const {
	return compressed_buffer;
}

void PortableCompressedTexture2D::create_from_image(const Ref<Image> &p_image, CompressionMode p_compression_mode, bool p_normal_map, float p_lossy_quality) {
	ERR_FAIL_COND(p_image.is_null() || p_image->is_empty());

	Vector<uint8_t> buffer;

	buffer.resize(20);
	encode_uint16(p_compression_mode, buffer.ptrw());
	encode_uint16(DATA_FORMAT_UNDEFINED, buffer.ptrw() + 2);
	encode_uint32(p_image->get_format(), buffer.ptrw() + 4);
	encode_uint32(p_image->get_mipmap_count() + 1, buffer.ptrw() + 8);
	encode_uint32(p_image->get_width(), buffer.ptrw() + 12);
	encode_uint32(p_image->get_height(), buffer.ptrw() + 16);

	switch (p_compression_mode) {
		case COMPRESSION_MODE_LOSSLESS:
		case COMPRESSION_MODE_LOSSY: {
			bool lossless_force_png = GLOBAL_GET_CACHED(bool, "rendering/textures/lossless_compression/force_png") ||
					!Image::_webp_mem_loader_func; // WebP module disabled.
			bool use_webp = !lossless_force_png && p_image->get_width() <= 16383 && p_image->get_height() <= 16383; // WebP has a size limit.
			for (int i = 0; i < p_image->get_mipmap_count() + 1; i++) {
				Vector<uint8_t> data;
				if (p_compression_mode == COMPRESSION_MODE_LOSSY) {
					data = Image::webp_lossy_packer(i ? p_image->get_image_from_mipmap(i) : p_image, p_lossy_quality);
					encode_uint16(DATA_FORMAT_WEBP, buffer.ptrw() + 2);
				} else {
					if (use_webp) {
						data = Image::webp_lossless_packer(i ? p_image->get_image_from_mipmap(i) : p_image);
						encode_uint16(DATA_FORMAT_WEBP, buffer.ptrw() + 2);
					} else {
						data = Image::png_packer(i ? p_image->get_image_from_mipmap(i) : p_image);
						encode_uint16(DATA_FORMAT_PNG, buffer.ptrw() + 2);
					}
				}
				int data_len = data.size();
				buffer.resize(buffer.size() + 4);
				encode_uint32(data_len, buffer.ptrw() + buffer.size() - 4);
				buffer.append_array(data);
			}
		} break;
		case COMPRESSION_MODE_BASIS_UNIVERSAL: {
#ifdef TOOLS_ENABLED
			ERR_FAIL_COND(p_image->is_compressed());
			encode_uint16(DATA_FORMAT_BASIS_UNIVERSAL, buffer.ptrw() + 2);
			Image::UsedChannels uc = p_image->detect_used_channels(p_normal_map ? Image::COMPRESS_SOURCE_NORMAL : Image::COMPRESS_SOURCE_GENERIC);
			Vector<uint8_t> budata = Image::basis_universal_packer(p_image, uc, basisu_params);
			buffer.append_array(budata);
#else
			ERR_FAIL_MSG("Basis Universal compression can only run in editor build.");
#endif
		} break;
		case COMPRESSION_MODE_S3TC:
		case COMPRESSION_MODE_ETC2:
		case COMPRESSION_MODE_BPTC:
		case COMPRESSION_MODE_ASTC: {
			encode_uint16(DATA_FORMAT_IMAGE, buffer.ptrw() + 2);
			Ref<Image> copy = p_image;
			if (p_image->is_compressed()) {
				CompressionMode expected_compression_mode = get_expected_compression_mode(p_image->get_format());
				ERR_FAIL_COND_MSG(expected_compression_mode != p_compression_mode, vformat("Mismatched compression mode for image format %s, expected %s, got %s.", Image::get_format_name(p_image->get_format()), compression_mode_names[expected_compression_mode], compression_mode_names[p_compression_mode]));
			} else {
				copy = p_image->duplicate();
				switch (p_compression_mode) {
					case COMPRESSION_MODE_S3TC:
						copy->compress(Image::COMPRESS_S3TC);
						break;
					case COMPRESSION_MODE_ETC2:
						copy->compress(Image::COMPRESS_ETC2);
						break;
					case COMPRESSION_MODE_BPTC:
						copy->compress(Image::COMPRESS_BPTC);
						break;
					case COMPRESSION_MODE_ASTC:
						copy->compress(Image::COMPRESS_ASTC);
						break;
					default: {
					}
				}
			}
			encode_uint32(copy->get_format(), buffer.ptrw() + 4);
			buffer.append_array(copy->get_data());

		} break;
	}

	_apply_data(buffer, false);
}

Image::Format PortableCompressedTexture2D::get_format() const {
	return format;
}

Ref<Image> PortableCompressedTexture2D::get_image() const {
	if (image_stored) {
		if (streaming_state.is_valid()) {
			return _load_from_mip(streamed_file.first_mip);
		}
		return RenderingServer::get_singleton()->texture_2d_get(texture);
	} else {
		return Ref<Image>();
	}
}

int PortableCompressedTexture2D::get_width() const {
	return size.width;
}

int PortableCompressedTexture2D::get_height() const {
	return size.height;
}

RID PortableCompressedTexture2D::get_rid() const {
	if (texture.is_null()) {
		// We are in trouble, create something temporary.
		texture = RenderingServer::get_singleton()->texture_2d_placeholder_create();
	}
	return texture;
}

bool PortableCompressedTexture2D::has_alpha() const {
	return (format == Image::FORMAT_LA8 || format == Image::FORMAT_RGBA8);
}

void PortableCompressedTexture2D::draw(RID p_canvas_item, const Point2 &p_pos, const Color &p_modulate, bool p_transpose) const {
	if (size.width == 0 || size.height == 0) {
		return;
	}
	RenderingServer::get_singleton()->canvas_item_add_texture_rect(p_canvas_item, Rect2(p_pos, size), texture, false, p_modulate, p_transpose);
}

void PortableCompressedTexture2D::draw_rect(RID p_canvas_item, const Rect2 &p_rect, bool p_tile, const Color &p_modulate, bool p_transpose) const {
	if (size.width == 0 || size.height == 0) {
		return;
	}
	RenderingServer::get_singleton()->canvas_item_add_texture_rect(p_canvas_item, p_rect, texture, p_tile, p_modulate, p_transpose);
}

void PortableCompressedTexture2D::draw_rect_region(RID p_canvas_item, const Rect2 &p_rect, const Rect2 &p_src_rect, const Color &p_modulate, bool p_transpose, bool p_clip_uv) const {
	if (size.width == 0 || size.height == 0) {
		return;
	}
	RenderingServer::get_singleton()->canvas_item_add_texture_rect_region(p_canvas_item, p_rect, texture, p_src_rect, p_modulate, p_transpose, p_clip_uv);
}

bool PortableCompressedTexture2D::is_pixel_opaque(int p_x, int p_y) const {
	if (alpha_cache.is_null()) {
		Ref<Image> img = get_image();
		if (img.is_valid()) {
			if (img->is_compressed()) { //must decompress, if compressed
				Ref<Image> decom = img->duplicate();
				decom->decompress();
				img = decom;
			}
			alpha_cache.instantiate();
			alpha_cache->create_from_image_alpha(img);
		}
	}

	if (alpha_cache.is_valid()) {
		int aw = int(alpha_cache->get_size().width);
		int ah = int(alpha_cache->get_size().height);
		if (aw == 0 || ah == 0) {
			return true;
		}

		int x = p_x * aw / size.width;
		int y = p_y * ah / size.height;

		x = CLAMP(x, 0, aw - 1);
		y = CLAMP(y, 0, ah - 1);

		return alpha_cache->get_bit(x, y);
	}

	return true;
}

void PortableCompressedTexture2D::set_size_override(const Size2 &p_size) {
	size_override = p_size;
	RenderingServer::get_singleton()->texture_set_size_override(texture, size_override.width, size_override.height);
}

Size2 PortableCompressedTexture2D::get_size_override() const {
	return size_override;
}

void PortableCompressedTexture2D::set_path(const String &p_path, bool p_take_over) {
	if (texture.is_valid()) {
		RenderingServer::get_singleton()->texture_set_path(texture, p_path);
	}

	Resource::set_path(p_path, p_take_over);
}

bool PortableCompressedTexture2D::keep_all_compressed_buffers = false;

void PortableCompressedTexture2D::set_keep_all_compressed_buffers(bool p_keep) {
	keep_all_compressed_buffers = p_keep;
}

bool PortableCompressedTexture2D::is_keeping_all_compressed_buffers() {
	return keep_all_compressed_buffers;
}

void PortableCompressedTexture2D::set_keep_compressed_buffer(bool p_keep) {
	keep_compressed_buffer = p_keep;
	if (!p_keep) {
		compressed_buffer.clear();
	}
}

bool PortableCompressedTexture2D::is_keeping_compressed_buffer() const {
	return keep_compressed_buffer;
}

void PortableCompressedTexture2D::set_basisu_compressor_params(int p_uastc_level, float p_rdo_quality_loss) {
	basisu_params.uastc_level = p_uastc_level;
	basisu_params.rdo_quality_loss = p_rdo_quality_loss;
}

void PortableCompressedTexture2D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("create_from_image", "image", "compression_mode", "normal_map", "lossy_quality"), &PortableCompressedTexture2D::create_from_image, DEFVAL(false), DEFVAL(0.8));
	ClassDB::bind_method(D_METHOD("get_compression_mode"), &PortableCompressedTexture2D::get_compression_mode);

	ClassDB::bind_method(D_METHOD("set_size_override", "size"), &PortableCompressedTexture2D::set_size_override);
	ClassDB::bind_method(D_METHOD("get_size_override"), &PortableCompressedTexture2D::get_size_override);

	ClassDB::bind_method(D_METHOD("set_keep_compressed_buffer", "keep"), &PortableCompressedTexture2D::set_keep_compressed_buffer);
	ClassDB::bind_method(D_METHOD("is_keeping_compressed_buffer"), &PortableCompressedTexture2D::is_keeping_compressed_buffer);

	ClassDB::bind_method(D_METHOD("set_basisu_compressor_params", "uastc_level", "rdo_quality_loss"), &PortableCompressedTexture2D::set_basisu_compressor_params);

	ClassDB::bind_method(D_METHOD("_set_data", "data"), &PortableCompressedTexture2D::_set_data);
	ClassDB::bind_method(D_METHOD("_get_data"), &PortableCompressedTexture2D::_get_data);

	ClassDB::bind_static_method("PortableCompressedTexture2D", D_METHOD("set_keep_all_compressed_buffers", "keep"), &PortableCompressedTexture2D::set_keep_all_compressed_buffers);
	ClassDB::bind_static_method("PortableCompressedTexture2D", D_METHOD("is_keeping_all_compressed_buffers"), &PortableCompressedTexture2D::is_keeping_all_compressed_buffers);

	ADD_PROPERTY(PropertyInfo(Variant::PACKED_BYTE_ARRAY, "_data", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_NO_EDITOR | PROPERTY_USAGE_INTERNAL), "_set_data", "_get_data");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "size_override", PROPERTY_HINT_NONE, "suffix:px"), "set_size_override", "get_size_override");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "keep_compressed_buffer"), "set_keep_compressed_buffer", "is_keeping_compressed_buffer");

	BIND_ENUM_CONSTANT(COMPRESSION_MODE_LOSSLESS);
	BIND_ENUM_CONSTANT(COMPRESSION_MODE_LOSSY);
	BIND_ENUM_CONSTANT(COMPRESSION_MODE_BASIS_UNIVERSAL);
	BIND_ENUM_CONSTANT(COMPRESSION_MODE_S3TC);
	BIND_ENUM_CONSTANT(COMPRESSION_MODE_ETC2);
	BIND_ENUM_CONSTANT(COMPRESSION_MODE_BPTC);
	BIND_ENUM_CONSTANT(COMPRESSION_MODE_ASTC);
}

PortableCompressedTexture2D::~PortableCompressedTexture2D() {
	_stop_streaming();
	if (texture.is_valid()) {
		ERR_FAIL_NULL(RenderingServer::get_singleton());
		RenderingServer::get_singleton()->free_rid(texture);
	}
}
