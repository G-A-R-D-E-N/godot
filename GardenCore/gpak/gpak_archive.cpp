/**************************************************************************/
/*  gpak_archive.cpp                                                      */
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

#include "gpak_archive.h"

#include "core/crypto/crypto_core.h"
#include "GardenCore/gpak/file_access_gpak.h"
#include "GardenCore/gpak/gpak_parser.h"
#include "GardenCore/gpak/gpak_writer.h"
#include "core/object/class_db.h"

#include <zstd.h>

namespace {

static constexpr size_t GPAK_VERIFY_BUF_SIZE = 65536;

static bool _verify_raw_blob(const Ref<FileAccess> &p_f, const GpakBlobRecord &p_blob, Vector<uint8_t> &r_io_buf, CryptoCore::SHA256Context &r_sha, uint32_t &r_crc) {
	uint64_t remaining = p_blob.compressed_size;
	while (remaining > 0) {
		const uint64_t chunk = MIN(remaining, static_cast<uint64_t>(r_io_buf.size()));
		if (!gpak_read_exact(p_f, r_io_buf.ptrw(), chunk)) {
			return false;
		}
		r_crc = gpak_crc32_update(r_crc, r_io_buf.ptr(), static_cast<size_t>(chunk));
		r_sha.update(r_io_buf.ptr(), static_cast<size_t>(chunk));
		remaining -= chunk;
	}
	return true;
}

static bool _verify_zstd_blob(const Ref<FileAccess> &p_f, const GpakBlobRecord &p_blob, ZSTD_DCtx *&r_dctx, Vector<uint8_t> &r_io_buf, Vector<uint8_t> &r_out_buf, CryptoCore::SHA256Context &r_sha, uint32_t &r_crc) {
	if (r_dctx == nullptr) {
		r_dctx = ZSTD_createDCtx();
		if (r_dctx == nullptr) {
			return false;
		}
	} else if (ZSTD_isError(ZSTD_DCtx_reset(r_dctx, ZSTD_reset_session_only))) {
		return false;
	}

	uint64_t remaining = p_blob.compressed_size;
	uint64_t total_out = 0;
	size_t last_ret = 1;
	while (remaining > 0) {
		const uint64_t chunk = MIN(remaining, static_cast<uint64_t>(r_io_buf.size()));
		if (!gpak_read_exact(p_f, r_io_buf.ptrw(), chunk)) {
			return false;
		}
		r_crc = gpak_crc32_update(r_crc, r_io_buf.ptr(), static_cast<size_t>(chunk));
		remaining -= chunk;

		ZSTD_inBuffer in_b = { r_io_buf.ptr(), static_cast<size_t>(chunk), 0 };
		bool out_full = false;
		while (in_b.pos < in_b.size || (out_full && last_ret != 0)) {
			ZSTD_outBuffer out_b = { r_out_buf.ptrw(), static_cast<size_t>(r_out_buf.size()), 0 };
			last_ret = ZSTD_decompressStream(r_dctx, &out_b, &in_b);
			if (ZSTD_isError(last_ret)) {
				return false;
			}
			if (out_b.pos > 0) {
				r_sha.update(r_out_buf.ptr(), out_b.pos);
				total_out += out_b.pos;
			}
			out_full = (out_b.pos == out_b.size);
		}
	}
	return last_ret == 0 && total_out == p_blob.uncompressed_size;
}

static bool _verify_all_blobs(const Ref<FileAccess> &p_f, const Vector<GpakBlobRecord> &p_blobs) {
	Vector<uint8_t> io_buf;
	Vector<uint8_t> out_buf;
	if (io_buf.resize(static_cast<int64_t>(GPAK_VERIFY_BUF_SIZE)) != OK ||
			out_buf.resize(static_cast<int64_t>(GPAK_VERIFY_BUF_SIZE)) != OK) {
		return false;
	}

	ZSTD_DCtx *dctx = nullptr;
	bool all_ok = true;
	for (int64_t i = 0; i < p_blobs.size(); i++) {
		const GpakBlobRecord &blob = p_blobs[i];
		CryptoCore::SHA256Context sha;
		if (sha.start() != OK) {
			all_ok = false;
			break;
		}

		uint32_t crc = 0;
		p_f->seek(blob.data_offset);

		bool blob_ok = false;
		if (blob.codec == GPAK_CODEC_RAW) {
			blob_ok = _verify_raw_blob(p_f, blob, io_buf, sha, crc);
		} else if (blob.codec == GPAK_CODEC_ZSTD) {
			blob_ok = _verify_zstd_blob(p_f, blob, dctx, io_buf, out_buf, sha, crc);
		}

		unsigned char hash[32] = {};
		if (!blob_ok || crc != blob.payload_crc32 || sha.finish(hash) != OK || memcmp(hash, blob.content_sha256, 32) != 0) {
			all_ok = false;
			break;
		}
	}

	if (dctx != nullptr) {
		ZSTD_freeDCtx(dctx);
	}
	return all_ok;
}

} // namespace

void GpakArchive::_bind_methods() {
	ClassDB::bind_static_method("GpakArchive", D_METHOD("mount", "path", "replace_files", "mount_prefix_override"), &GpakArchive::mount, DEFVAL(true), DEFVAL(String()));
	ClassDB::bind_static_method("GpakArchive", D_METHOD("list_entries", "path"), &GpakArchive::list_entries);
	ClassDB::bind_static_method("GpakArchive", D_METHOD("inspect", "path"), &GpakArchive::inspect);
	ClassDB::bind_static_method("GpakArchive", D_METHOD("verify", "path", "verify_blobs"), &GpakArchive::verify, DEFVAL(false));
}

Error GpakArchive::mount(const String &p_path, bool p_replace_files, const String &p_mount_prefix_override) {
	GpakPackSource *src = GpakPackSource::get_singleton();
	ERR_FAIL_NULL_V_MSG(src, ERR_UNCONFIGURED, "GpakPackSource is not registered.");
	if (!src->try_open_pack_with_prefix(p_path, p_replace_files, 0, p_mount_prefix_override)) {
		return ERR_FILE_CANT_OPEN;
	}
	return OK;
}

PackedStringArray GpakArchive::list_entries(const String &p_path) {
	PackedStringArray out;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK);
	if (f.is_null()) {
		return out;
	}
	ParsedGpakArchive parsed;
	if (!gpak_parse_and_validate(f, 0, parsed)) {
		return out;
	}
	out.resize(parsed.entry_paths.size());
	for (int64_t i = 0; i < parsed.entry_paths.size(); i++) {
		out.write[i] = parsed.entry_paths[i];
	}
	return out;
}

Dictionary GpakArchive::inspect(const String &p_path) {
	Dictionary info;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK);
	if (f.is_null()) {
		return info;
	}
	ParsedGpakArchive parsed;
	if (!gpak_parse_and_validate(f, 0, parsed)) {
		return info;
	}

	uint64_t total_uncompressed = 0;
	uint64_t total_compressed = 0;
	for (int64_t i = 0; i < parsed.blobs.size(); i++) {
		total_uncompressed += parsed.blobs[i].uncompressed_size;
		total_compressed += parsed.blobs[i].compressed_size;
	}

	info["version"] = static_cast<int64_t>(parsed.header.version);
	info["chunk_index"] = static_cast<int64_t>(parsed.header.chunk_index);
	info["is_delta"] = (parsed.header.flags & GPAK_HEADER_FLAG_DELTA) != 0;
	info["mount_prefix"] = parsed.mount_prefix;
	info["entry_count"] = static_cast<int64_t>(parsed.header.entry_count);
	info["blob_count"] = static_cast<int64_t>(parsed.header.blob_count);
	info["total_uncompressed_bytes"] = static_cast<int64_t>(total_uncompressed);
	info["total_compressed_bytes"] = static_cast<int64_t>(total_compressed);
	return info;
}

bool GpakArchive::verify(const String &p_path, bool p_verify_blobs) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK);
	if (f.is_null()) {
		return false;
	}
	ParsedGpakArchive parsed;
	if (!gpak_parse_and_validate(f, 0, parsed)) {
		return false;
	}
	if (!p_verify_blobs) {
		return true;
	}
	return _verify_all_blobs(f, parsed.blobs);
}

void register_gpak_types() {
	GDREGISTER_CLASS(GpakWriter);
	GDREGISTER_CLASS(GpakArchive);
}
