/**************************************************************************/
/*  file_access_gpak.h                                                    */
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

#include "core/io/file_access_pack.h"
#include "core/io/gpak_format.h"
#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

struct ZSTD_DCtx_s;

class GpakPackSource : public PackSource {
public:
	struct MountedEntry {
		String pack_path;
		uint64_t archive_offset = 0;
		uint64_t data_offset = 0;
		uint64_t compressed_size = 0;
		uint64_t uncompressed_size = 0;
		uint8_t codec = GPAK_CODEC_RAW;
		uint32_t payload_crc32 = 0;
	};

private:
	static inline GpakPackSource *singleton = nullptr;

	Mutex mutex;
	HashMap<String, MountedEntry> mounted_entries;

	static String _simplify_key(const String &p_path);

public:
	static GpakPackSource *get_singleton() { return singleton; }

	virtual bool try_open_pack(const String &p_path, bool p_replace_files, uint64_t p_offset, const Vector<uint8_t> &p_decryption_key = Vector<uint8_t>()) override;
	virtual Ref<FileAccess> get_file(const String &p_path, PackedData::PackedFile *p_file, const Vector<uint8_t> &p_decryption_key = Vector<uint8_t>()) override;
	bool try_open_pack_with_prefix(const String &p_path, bool p_replace_files, uint64_t p_offset, const String &p_mount_prefix_override);

	GpakPackSource();
	virtual ~GpakPackSource();
};

class FileAccessGpak : public FileAccess {
	GDSOFTCLASS(FileAccessGpak, FileAccess);

	String path;
	GpakPackSource::MountedEntry entry;
	uint64_t abs_data_offset = 0;
	bool open_ok = false;
	bool streaming_zstd = false;

	mutable Ref<FileAccess> f;
	Vector<uint8_t> decompressed_buf;

	mutable ZSTD_DCtx_s *dctx = nullptr;
	mutable Vector<uint8_t> stream_in_buf;
	mutable size_t stream_in_pos = 0;
	mutable size_t stream_in_size = 0;
	mutable Vector<uint8_t> stream_out_buf;
	mutable size_t stream_out_pos = 0;
	mutable size_t stream_out_size = 0;
	mutable uint64_t compressed_consumed = 0;
	mutable bool stream_frame_done = false;

	mutable uint64_t pos = 0;
	mutable bool eof = false;
	mutable Error last_error = OK;

	bool _reset_zstd_stream() const;
	uint64_t _read_zstd_stream(uint8_t *p_dst, uint64_t p_length) const;
	void _cleanup();

	virtual Error open_internal(const String &p_path, int p_mode_flags) override;
	virtual uint64_t _get_modified_time(const String &p_file) override { return 0; }
	virtual uint64_t _get_access_time(const String &p_file) override { return 0; }
	virtual int64_t _get_size(const String &p_file) override { return -1; }
	virtual BitField<FileAccess::UnixPermissionFlags> _get_unix_permissions(const String &p_file) override { return 0; }
	virtual Error _set_unix_permissions(const String &p_file, BitField<FileAccess::UnixPermissionFlags> p_permissions) override { return FAILED; }
	virtual bool _get_hidden_attribute(const String &p_file) override { return false; }
	virtual Error _set_hidden_attribute(const String &p_file, bool p_hidden) override { return ERR_UNAVAILABLE; }
	virtual bool _get_read_only_attribute(const String &p_file) override { return false; }
	virtual Error _set_read_only_attribute(const String &p_file, bool p_ro) override { return ERR_UNAVAILABLE; }

public:
	virtual bool is_open() const override;

	virtual String get_path() const override { return path; }
	virtual String get_path_absolute() const override { return path; }

	virtual void seek(uint64_t p_position) override;
	virtual void seek_end(int64_t p_position = 0) override;
	virtual uint64_t get_position() const override;
	virtual uint64_t get_length() const override;

	virtual bool eof_reached() const override;

	virtual uint64_t get_buffer(uint8_t *p_dst, uint64_t p_length) const override;

	virtual void set_big_endian(bool p_big_endian) override;

	virtual Error get_error() const override;

	virtual Error resize(int64_t p_length) override { return ERR_UNAVAILABLE; }
	virtual void flush() override;
	virtual bool store_buffer(const uint8_t *p_src, uint64_t p_length) override;

	virtual bool file_exists(const String &p_name) override;

	virtual void close() override;

	FileAccessGpak(const String &p_path, const GpakPackSource::MountedEntry &p_entry);
	virtual ~FileAccessGpak();
};

class GpakArchive : public RefCounted {
	GDCLASS(GpakArchive, RefCounted);

	static void _bind_methods();

public:
	static Error mount(const String &p_path, bool p_replace_files = true, const String &p_mount_prefix_override = String());
	static PackedStringArray list_entries(const String &p_path);
	static Dictionary inspect(const String &p_path);
	static bool verify(const String &p_path, bool p_verify_blobs = false);
};
