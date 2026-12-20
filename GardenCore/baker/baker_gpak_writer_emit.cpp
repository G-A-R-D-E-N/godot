/**************************************************************************/
/*  baker_gpak_writer_emit.cpp                                            */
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

#include "baker_gpak_writer_internal.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"

#include <atomic>
#include <limits>
#include <unordered_map>

namespace GardenBaker {
namespace GpakBatchInternal {

namespace {

static std::atomic<uint64_t> g_pack_tmp_seq{ 0 };

struct BlobKey {
	uint8_t sha256[32] = {};
	uint64_t uncompressed_size = 0;

	bool operator==(const BlobKey &p_other) const {
		return uncompressed_size == p_other.uncompressed_size && memcmp(sha256, p_other.sha256, 32) == 0;
	}
};

struct BlobKeyHash {
	size_t operator()(const BlobKey &p_key) const {
		uint64_t h = decode_uint64(p_key.sha256) ^ decode_uint64(p_key.sha256 + 8) ^ p_key.uncompressed_size;
		return static_cast<size_t>(h ^ (h >> 32));
	}
};

struct FileSink : ByteSink {
	Ref<FileAccess> file;
	Error err = OK;

	bool write_bytes(const uint8_t *p_data, uint64_t p_size) override {
		if (p_size == 0) {
			return true;
		}
		if (!file->store_buffer(p_data, p_size)) {
			const Error ferr = file->get_error();
			err = (ferr != OK) ? ferr : ERR_FILE_CANT_WRITE;
			return false;
		}
		return true;
	}

	Error get_error() const override { return err; }
};

bool checked_align_up_8(uint64_t p_val, uint64_t &r_aligned, uint64_t &r_pad) {
	if (p_val > UINT64_MAX - 7ULL) {
		return false;
	}
	r_aligned = (p_val + 7ULL) & ~7ULL;
	r_pad = r_aligned - p_val;
	return true;
}

bool compute_bucket_count(uint64_t p_entry_count, uint64_t &r_count) {
	if (p_entry_count == 0) {
		r_count = 0;
		return true;
	}
	uint64_t doubled = 0;
	if (!gpak_checked_mul(p_entry_count, 2ULL, doubled)) {
		return false;
	}
	const uint64_t target = (doubled > 16ULL) ? doubled : 16ULL;
	if (target > (1ULL << 63)) {
		return false;
	}
	uint64_t pow2 = 1ULL;
	while (pow2 < target) {
		pow2 <<= 1;
	}
	r_count = pow2;
	return true;
}

bool append_unique_blob(const PackInputItem &p_in, const PreparedItem &p_prep, uint64_t &r_cursor, PackLayout &r_layout, uint32_t &r_blob_index) {
	PlannedBlob pb;
	memcpy(pb.record.content_sha256, p_prep.sha256, 32);
	pb.record.uncompressed_size = p_prep.uncompressed_size;
	pb.record.codec = p_prep.codec;
	pb.record.payload_crc32 = p_prep.payload_crc32;
	if (p_prep.uncompressed_size > 0) {
		uint64_t aligned = 0;
		if (!checked_align_up_8(r_cursor, aligned, pb.pad_before)) {
			return false;
		}
		const bool is_zstd = (p_prep.codec == GPAK_CODEC_ZSTD);
		pb.payload_ptr = is_zstd ? p_prep.compressed_bytes.data() : p_in.raw_bytes.ptr();
		pb.payload_size = is_zstd ? static_cast<uint64_t>(p_prep.compressed_bytes.size()) : p_prep.uncompressed_size;
		if (!gpak_checked_add(aligned, pb.payload_size, r_cursor)) {
			return false;
		}
		pb.record.data_offset = aligned;
		pb.record.compressed_size = pb.payload_size;
	}
	if (r_layout.blobs.size() >= GPAK_INVALID_INDEX) {
		return false;
	}
	r_blob_index = static_cast<uint32_t>(r_layout.blobs.size());
	r_layout.blobs.push_back(pb);
	r_layout.stats.compressed_bytes += pb.payload_size;
	return true;
}

void push_entry_record(const PackInputItem &p_in, const PreparedItem &p_prep, uint32_t p_blob_index, PackLayout &r_layout) {
	GpakEntryRecord rec;
	rec.path_hash = p_prep.path_hash;
	rec.path_offset = static_cast<uint64_t>(r_layout.string_table.size());
	rec.path_length = static_cast<uint32_t>(p_in.path_utf8.size());
	rec.blob_index = p_blob_index;
	r_layout.entries.push_back(rec);
	r_layout.string_table.insert(r_layout.string_table.end(), p_in.path_utf8.begin(), p_in.path_utf8.end());
}

bool build_dedup_and_entries(const std::vector<PackInputItem> &p_inputs, const std::vector<PreparedItem> &p_preps, const std::string &p_prefix, uint64_t &r_data_end, PackLayout &r_layout) {
	if (p_inputs.size() >= GPAK_INVALID_INDEX) {
		return false;
	}
	r_layout.string_table.assign(p_prefix.begin(), p_prefix.end());
	r_layout.entries.reserve(p_inputs.size());
	std::unordered_map<BlobKey, uint32_t, BlobKeyHash> dedup;
	dedup.reserve(p_inputs.size());
	r_data_end = GPAK_HEADER_SIZE;
	for (size_t i = 0; i < p_inputs.size(); i++) {
		BlobKey key;
		memcpy(key.sha256, p_preps[i].sha256, 32);
		key.uncompressed_size = p_preps[i].uncompressed_size;
		r_layout.stats.uncompressed_bytes += key.uncompressed_size;
		uint32_t blob_index = GPAK_INVALID_INDEX;
		const auto it = dedup.find(key);
		if (it != dedup.end()) {
			blob_index = it->second;
			r_layout.stats.dedup_bytes_saved += key.uncompressed_size;
		} else {
			if (!append_unique_blob(p_inputs[i], p_preps[i], r_data_end, r_layout, blob_index)) {
				return false;
			}
			dedup.emplace(key, blob_index);
		}
		push_entry_record(p_inputs[i], p_preps[i], blob_index, r_layout);
	}
	return true;
}

bool build_hash_table(const std::vector<GpakEntryRecord> &p_entries, std::vector<GpakHashBucket> &r_buckets) {
	uint64_t bucket_count = 0;
	if (!compute_bucket_count(static_cast<uint64_t>(p_entries.size()), bucket_count)) {
		return false;
	}
	r_buckets.assign(static_cast<size_t>(bucket_count), GpakHashBucket{});
	if (bucket_count == 0) {
		return true;
	}
	const uint64_t mask = bucket_count - 1ULL;
	for (uint32_t i = 0; i < static_cast<uint32_t>(p_entries.size()); i++) {
		uint64_t slot = p_entries[i].path_hash & mask;
		while (r_buckets[static_cast<size_t>(slot)].entry_index != GPAK_INVALID_INDEX) {
			slot = (slot + 1ULL) & mask;
		}
		r_buckets[static_cast<size_t>(slot)].path_hash = p_entries[i].path_hash;
		r_buckets[static_cast<size_t>(slot)].entry_index = i;
	}
	return true;
}

bool compute_layout_offsets(PackLayout &r_layout) {
	uint64_t blob_bytes = 0;
	uint64_t entry_bytes = 0;
	uint64_t bucket_bytes = 0;
	if (!gpak_checked_mul(r_layout.blobs.size(), 64ULL, blob_bytes) ||
			!gpak_checked_add(r_layout.toc_offset, blob_bytes, r_layout.entry_table_offset) ||
			!gpak_checked_mul(r_layout.entries.size(), 32ULL, entry_bytes) ||
			!gpak_checked_add(r_layout.entry_table_offset, entry_bytes, r_layout.string_table_offset)) {
		return false;
	}
	if (!gpak_checked_add(r_layout.string_table_offset, r_layout.string_table.size(), r_layout.hash_table_offset) ||
			!gpak_checked_mul(r_layout.buckets.size(), 16ULL, bucket_bytes) ||
			!gpak_checked_add(r_layout.hash_table_offset, bucket_bytes, r_layout.footer_offset) ||
			!gpak_checked_add(r_layout.footer_offset, GPAK_FOOTER_SIZE, r_layout.total_size)) {
		return false;
	}
	return r_layout.total_size <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
}

bool emit_zero_pad(ByteSink &r_sink, uint64_t p_pad_bytes) {
	static const uint8_t zeros[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	return p_pad_bytes == 0 || r_sink.write_bytes(zeros, p_pad_bytes);
}

bool emit_and_crc(ByteSink &r_sink, const uint8_t *p_data, uint64_t p_size, uint32_t &r_crc) {
	if (p_size == 0) {
		return true;
	}
	if (!r_sink.write_bytes(p_data, p_size)) {
		return false;
	}
	r_crc = gpak_crc32_update(r_crc, p_data, static_cast<size_t>(p_size));
	return true;
}

bool emit_toc_tables(const PackLayout &p_layout, ByteSink &r_sink, uint32_t &r_toc_crc) {
	uint8_t buf[64];
	for (const PlannedBlob &pb : p_layout.blobs) {
		gpak_encode_blob(pb.record, buf);
		if (!emit_and_crc(r_sink, buf, 64, r_toc_crc)) {
			return false;
		}
	}
	for (const GpakEntryRecord &rec : p_layout.entries) {
		gpak_encode_entry(rec, buf);
		if (!emit_and_crc(r_sink, buf, 32, r_toc_crc)) {
			return false;
		}
	}
	if (!emit_and_crc(r_sink, p_layout.string_table.data(), static_cast<uint64_t>(p_layout.string_table.size()), r_toc_crc)) {
		return false;
	}
	for (const GpakHashBucket &b : p_layout.buckets) {
		gpak_encode_bucket(b, buf);
		if (!emit_and_crc(r_sink, buf, 16, r_toc_crc)) {
			return false;
		}
	}
	return true;
}

bool emit_toc_and_footer(const PackLayout &p_layout, ByteSink &r_sink) {
	uint32_t toc_crc = 0;
	if (!emit_toc_tables(p_layout, r_sink, toc_crc)) {
		return false;
	}
	GpakFooter footer;
	footer.blob_table_offset = p_layout.toc_offset;
	footer.entry_table_offset = p_layout.entry_table_offset;
	footer.string_table_offset = p_layout.string_table_offset;
	footer.string_table_size = static_cast<uint64_t>(p_layout.string_table.size());
	footer.hash_table_offset = p_layout.hash_table_offset;
	footer.hash_bucket_count = static_cast<uint64_t>(p_layout.buckets.size());
	footer.toc_crc32 = toc_crc;
	uint8_t footer_buf[GPAK_FOOTER_SIZE];
	gpak_encode_footer(footer, footer_buf);
	return r_sink.write_bytes(footer_buf, GPAK_FOOTER_SIZE);
}

String make_unique_tmp_path(const String &p_output_path) {
	const int64_t pid = OS::get_singleton() ? static_cast<int64_t>(OS::get_singleton()->get_process_id()) : 0;
	const uint64_t ticks = OS::get_singleton() ? OS::get_singleton()->get_ticks_usec() : 0;
	String candidate;
	do {
		const uint64_t seq = g_pack_tmp_seq.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
		candidate = p_output_path + "." + itos(pid) + "." + itos(static_cast<int64_t>(ticks)) + "." + itos(static_cast<int64_t>(seq)) + ".tmp";
	} while (FileAccess::exists(candidate));
	return candidate;
}

Error ensure_parent_dir(const String &p_output_path, String &r_err) {
	const String parent_dir = p_output_path.get_base_dir();
	if (parent_dir.is_empty() || DirAccess::dir_exists_absolute(parent_dir)) {
		return OK;
	}
	const Error mk_err = DirAccess::make_dir_recursive_absolute(parent_dir);
	if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
		r_err = "Failed to create output directory";
		return mk_err;
	}
	return OK;
}

Error commit_temp_archive(const String &p_tmp_path, const String &p_output_path, uint64_t p_expected_size, String &r_err) {
	const int64_t actual_size = FileAccess::get_size(p_tmp_path);
	Error err = (actual_size >= 0 && static_cast<uint64_t>(actual_size) == p_expected_size) ? OK : ERR_FILE_CANT_WRITE;
	if (err == OK) {
		err = DirAccess::rename_absolute(p_tmp_path, p_output_path);
	}
	if (err != OK) {
		if (FileAccess::exists(p_tmp_path)) {
			DirAccess::remove_absolute(p_tmp_path);
		}
		r_err = "Failed to commit output archive";
	}
	return err;
}

} // namespace

Error build_layout(const std::vector<PackInputItem> &p_inputs, const std::vector<PreparedItem> &p_preps, const PackOptions &p_opt, int p_threads_used, PackLayout &r_layout) {
	uint64_t data_end = GPAK_HEADER_SIZE;
	if (!build_dedup_and_entries(p_inputs, p_preps, p_opt.mount_prefix_utf8, data_end, r_layout) ||
			!build_hash_table(r_layout.entries, r_layout.buckets) ||
			!checked_align_up_8(data_end, r_layout.toc_offset, r_layout.toc_pad) ||
			!compute_layout_offsets(r_layout)) {
		return ERR_INVALID_PARAMETER;
	}
	r_layout.header.flags = GPAK_HEADER_FLAG_FINALIZED | (p_opt.is_delta ? GPAK_HEADER_FLAG_DELTA : 0U);
	r_layout.header.footer_offset = r_layout.footer_offset;
	r_layout.header.toc_offset = r_layout.toc_offset;
	r_layout.header.blob_count = static_cast<uint64_t>(r_layout.blobs.size());
	r_layout.header.entry_count = static_cast<uint64_t>(r_layout.entries.size());
	r_layout.header.mount_prefix_length = static_cast<uint32_t>(p_opt.mount_prefix_utf8.size());
	r_layout.stats.entry_count = r_layout.header.entry_count;
	r_layout.stats.blob_count = r_layout.header.blob_count;
	r_layout.stats.archive_bytes = r_layout.total_size;
	r_layout.stats.thread_count_used = p_threads_used;
	return OK;
}

Error emit_archive(const PackLayout &p_layout, ByteSink &r_sink) {
	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(p_layout.header, header_buf);
	if (!r_sink.write_bytes(header_buf, GPAK_HEADER_SIZE)) {
		return r_sink.get_error();
	}
	for (const PlannedBlob &pb : p_layout.blobs) {
		if (!emit_zero_pad(r_sink, pb.pad_before) || !r_sink.write_bytes(pb.payload_ptr, pb.payload_size)) {
			return r_sink.get_error();
		}
	}
	if (!emit_zero_pad(r_sink, p_layout.toc_pad) || !emit_toc_and_footer(p_layout, r_sink)) {
		return r_sink.get_error();
	}
	return OK;
}

Error write_archive_to_file_atomic(const PackLayout &p_layout, const String &p_output_path, String &r_err) {
	const Error dir_err = ensure_parent_dir(p_output_path, r_err);
	if (dir_err != OK) {
		return dir_err;
	}
	const String tmp_path = make_unique_tmp_path(p_output_path);
	Error open_err = OK;
	FileSink sink;
	sink.file = FileAccess::open(tmp_path, FileAccess::WRITE | FileAccess::SKIP_PACK, &open_err);
	if (open_err != OK || sink.file.is_null()) {
		r_err = "Failed to open temporary output file";
		return (open_err != OK) ? open_err : ERR_CANT_CREATE;
	}
	Error err = emit_archive(p_layout, sink);
	if (err == OK) {
		sink.file->flush();
		err = sink.file->get_error();
	}
	sink.file->close();
	const Error close_err = sink.file->get_error();
	sink.file = Ref<FileAccess>();
	if (err != OK || close_err != OK) {
		if (FileAccess::exists(tmp_path)) {
			DirAccess::remove_absolute(tmp_path);
		}
		r_err = "Failed to write temporary output archive";
		return (err != OK) ? err : close_err;
	}
	return commit_temp_archive(tmp_path, p_output_path, p_layout.total_size, r_err);
}

} // namespace GpakBatchInternal
} // namespace GardenBaker
