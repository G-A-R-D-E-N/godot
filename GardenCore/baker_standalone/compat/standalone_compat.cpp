/**************************************************************************/
/*  standalone_compat.cpp                                                 */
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

#include "GardenCore/gpak/gpak_writer.h"
#include "core/crypto/crypto_core.h"
#include "core/io/compression.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"

#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;

#if defined(_WIN32)
std::wstring utf8_to_wide(const String &p_str) {
	const CharString u = p_str.utf8();
	if (u.length() == 0) {
		return std::wstring();
	}
	const int wlen = MultiByteToWideChar(CP_UTF8, 0, u.get_data(), u.length(), nullptr, 0);
	if (wlen <= 0) {
		return std::wstring();
	}
	std::wstring out(static_cast<size_t>(wlen), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, u.get_data(), u.length(), out.data(), wlen);
	return out;
}
#endif

fs::path path_from_utf8(const String &p_str) {
	return fs::u8path(p_str.std_string());
}

// ---------- FIPS 180-4 SHA-256 ----------

constexpr uint32_t kSha256K[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
	0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
	0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
	0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
	0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
	0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
	0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

inline uint32_t rotr32(uint32_t p_x, uint32_t p_n) {
	return (p_x >> p_n) | (p_x << (32u - p_n));
}

void sha256_transform(uint32_t r_state[8], const uint8_t p_block[64]) {
	uint32_t w[64];
	for (int i = 0; i < 16; i++) {
		w[i] = (static_cast<uint32_t>(p_block[i * 4 + 0]) << 24) |
				(static_cast<uint32_t>(p_block[i * 4 + 1]) << 16) |
				(static_cast<uint32_t>(p_block[i * 4 + 2]) << 8) |
				static_cast<uint32_t>(p_block[i * 4 + 3]);
	}
	for (int i = 16; i < 64; i++) {
		const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	uint32_t a = r_state[0];
	uint32_t b = r_state[1];
	uint32_t c = r_state[2];
	uint32_t d = r_state[3];
	uint32_t e = r_state[4];
	uint32_t f = r_state[5];
	uint32_t g = r_state[6];
	uint32_t h = r_state[7];

	for (int i = 0; i < 64; i++) {
		const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		const uint32_t ch = (e & f) ^ ((~e) & g);
		const uint32_t temp1 = h + s1 + ch + kSha256K[i] + w[i];
		const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		const uint32_t temp2 = s0 + maj;

		h = g;
		g = f;
		f = e;
		e = d + temp1;
		d = c;
		c = b;
		b = a;
		a = temp1 + temp2;
	}

	r_state[0] += a;
	r_state[1] += b;
	r_state[2] += c;
	r_state[3] += d;
	r_state[4] += e;
	r_state[5] += f;
	r_state[6] += g;
	r_state[7] += h;
}

// ---------- GPAK writer helpers ----------

static std::atomic<uint64_t> g_gpak_staging_seq{ 0 };

uint64_t next_pow2_u64(uint64_t p_v) {
	if (p_v <= 1ULL) {
		return 1ULL;
	}
	p_v--;
	p_v |= p_v >> 1;
	p_v |= p_v >> 2;
	p_v |= p_v >> 4;
	p_v |= p_v >> 8;
	p_v |= p_v >> 16;
	p_v |= p_v >> 32;
	return p_v + 1ULL;
}

uint64_t compute_hash_bucket_count(uint64_t p_entry_count) {
	if (p_entry_count == 0) {
		return 0;
	}
	uint64_t doubled = 0;
	if (!gpak_checked_mul(p_entry_count, 2ULL, doubled)) {
		return 0;
	}
	return next_pow2_u64(MAX(16ULL, doubled));
}

bool write_zero_padding(const Ref<FileAccess> &p_f, uint64_t p_pad_bytes) {
	static const uint8_t zeros[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	while (p_pad_bytes > 0) {
		const uint64_t n = MIN(p_pad_bytes, 8ULL);
		if (!p_f->store_buffer(zeros, n)) {
			return false;
		}
		p_pad_bytes -= n;
	}
	return true;
}

// ---------- WorkerThreadPool state ----------

thread_local int64_t tls_caller_group_id = WorkerThreadPool::INVALID_TASK_ID;

} // namespace

// ---------- CryptoCore::SHA256Context ----------

Error CryptoCore::SHA256Context::start() {
	state[0] = 0x6a09e667u;
	state[1] = 0xbb67ae85u;
	state[2] = 0x3c6ef372u;
	state[3] = 0xa54ff53au;
	state[4] = 0x510e527fu;
	state[5] = 0x9b05688cu;
	state[6] = 0x1f83d9abu;
	state[7] = 0x5be0cd19u;
	bit_len = 0;
	buffer_len = 0;
	return OK;
}

Error CryptoCore::SHA256Context::update(const uint8_t *p_src, size_t p_len) {
	if (p_len == 0) {
		return OK;
	}
	if (p_src == nullptr) {
		return ERR_INVALID_PARAMETER;
	}
	bit_len += static_cast<uint64_t>(p_len) * 8ULL;
	size_t offset = 0;
	if (buffer_len > 0) {
		const size_t take = std::min(size_t(64) - buffer_len, p_len);
		std::memcpy(buffer + buffer_len, p_src, take);
		buffer_len += take;
		offset += take;
		if (buffer_len == 64) {
			sha256_transform(state, buffer);
			buffer_len = 0;
		}
	}
	while (offset + 64 <= p_len) {
		sha256_transform(state, p_src + offset);
		offset += 64;
	}
	if (offset < p_len) {
		buffer_len = p_len - offset;
		std::memcpy(buffer, p_src + offset, buffer_len);
	}
	return OK;
}

Error CryptoCore::SHA256Context::finish(uint8_t r_hash[32]) {
	buffer[buffer_len++] = 0x80u;
	if (buffer_len > 56) {
		std::memset(buffer + buffer_len, 0, 64 - buffer_len);
		sha256_transform(state, buffer);
		buffer_len = 0;
	}
	std::memset(buffer + buffer_len, 0, 56 - buffer_len);
	for (int i = 0; i < 8; i++) {
		buffer[56 + i] = static_cast<uint8_t>((bit_len >> (56 - i * 8)) & 0xFFu);
	}
	sha256_transform(state, buffer);
	for (int i = 0; i < 8; i++) {
		r_hash[i * 4 + 0] = static_cast<uint8_t>((state[i] >> 24) & 0xFFu);
		r_hash[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16) & 0xFFu);
		r_hash[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8) & 0xFFu);
		r_hash[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xFFu);
	}
	return OK;
}

// ---------- Compression ----------

int64_t Compression::get_max_compressed_buffer_size(int64_t p_src_size, Mode p_mode) {
	if (p_mode != MODE_ZSTD || p_src_size < 0) {
		return -1;
	}
	const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_src_size));
	return ZSTD_isError(bound) ? -1 : static_cast<int64_t>(bound);
}

int64_t Compression::compress(uint8_t *p_dst, const uint8_t *p_src, int64_t p_src_size, Mode p_mode) {
	if (p_mode != MODE_ZSTD || p_dst == nullptr || p_src_size < 0 || (p_src_size > 0 && p_src == nullptr)) {
		return -1;
	}
	const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_src_size));
	if (ZSTD_isError(bound)) {
		return -1;
	}
	const size_t csize = ZSTD_compress(p_dst, bound, p_src, static_cast<size_t>(p_src_size), 3);
	return ZSTD_isError(csize) ? -1 : static_cast<int64_t>(csize);
}

// ---------- FileAccess ----------

Ref<FileAccess> FileAccess::open(const String &p_path, int p_mode_flags, Error *r_error) {
	const int rw = p_mode_flags & 7;
	FILE *f = nullptr;
#if defined(_WIN32)
	const wchar_t *mode = L"rb";
	if (rw == WRITE) {
		mode = L"wb";
	} else if (rw == READ_WRITE) {
		mode = L"r+b";
	} else if (rw == WRITE_READ) {
		mode = L"w+b";
	}
	f = _wfopen(utf8_to_wide(p_path).c_str(), mode);
#else
	const char *mode = "rb";
	if (rw == WRITE) {
		mode = "wb";
	} else if (rw == READ_WRITE) {
		mode = "r+b";
	} else if (rw == WRITE_READ) {
		mode = "w+b";
	}
	f = std::fopen(p_path.std_string().c_str(), mode);
#endif
	if (f == nullptr) {
		if (r_error != nullptr) {
			*r_error = (rw == READ) ? ERR_FILE_NOT_FOUND : ERR_CANT_CREATE;
		}
		return Ref<FileAccess>();
	}
	Ref<FileAccess> out;
	out.instantiate();
	out->fp = f;
	out->last_error = OK;
	if (r_error != nullptr) {
		*r_error = OK;
	}
	return out;
}

bool FileAccess::exists(const String &p_path) {
	std::error_code ec;
	return fs::exists(path_from_utf8(p_path), ec) && !ec;
}

int64_t FileAccess::get_size(const String &p_path) {
	std::error_code ec;
	const uintmax_t sz = fs::file_size(path_from_utf8(p_path), ec);
	return ec ? -1 : static_cast<int64_t>(sz);
}

bool FileAccess::store_buffer(const uint8_t *p_src, uint64_t p_length) {
	if (fp == nullptr) {
		last_error = ERR_FILE_CANT_WRITE;
		return false;
	}
	if (p_length == 0) {
		return true;
	}
	if (std::fwrite(p_src, 1, static_cast<size_t>(p_length), fp) != static_cast<size_t>(p_length)) {
		last_error = ERR_FILE_CANT_WRITE;
		return false;
	}
	return true;
}

void FileAccess::seek(uint64_t p_position) {
	if (fp == nullptr) {
		last_error = ERR_FILE_CANT_WRITE;
		return;
	}
#if defined(_WIN32)
	if (_fseeki64(fp, static_cast<long long>(p_position), SEEK_SET) != 0) {
		last_error = ERR_FILE_CANT_WRITE;
	}
#else
	if (fseeko(fp, static_cast<off_t>(p_position), SEEK_SET) != 0) {
		last_error = ERR_FILE_CANT_WRITE;
	}
#endif
}

void FileAccess::flush() {
	if (fp != nullptr && std::fflush(fp) != 0) {
		last_error = ERR_FILE_CANT_WRITE;
	}
}

void FileAccess::close() {
	if (fp != nullptr) {
		if (std::fclose(fp) != 0 && last_error == OK) {
			last_error = ERR_FILE_CANT_WRITE;
		}
		fp = nullptr;
	}
}

FileAccess::~FileAccess() {
	close();
}

// ---------- DirAccess ----------

bool DirAccess::dir_exists_absolute(const String &p_dir) {
	std::error_code ec;
	return fs::is_directory(path_from_utf8(p_dir), ec) && !ec;
}

Error DirAccess::make_dir_recursive_absolute(const String &p_dir) {
	std::error_code ec;
	const fs::path p = path_from_utf8(p_dir);
	if (fs::is_directory(p, ec)) {
		return OK;
	}
	ec.clear();
	fs::create_directories(p, ec);
	return ec ? ERR_CANT_CREATE : OK;
}

Error DirAccess::rename_absolute(const String &p_from, const String &p_to) {
#if defined(_WIN32)
	const std::wstring from_w = utf8_to_wide(p_from);
	const std::wstring to_w = utf8_to_wide(p_to);
	if (!MoveFileExW(from_w.c_str(), to_w.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		return FAILED;
	}
	return OK;
#else
	std::error_code ec;
	fs::rename(path_from_utf8(p_from), path_from_utf8(p_to), ec);
	return ec ? FAILED : OK;
#endif
}

Error DirAccess::remove_absolute(const String &p_path) {
	std::error_code ec;
	fs::remove(path_from_utf8(p_path), ec);
	return ec ? FAILED : OK;
}

// ---------- OS ----------

OS *OS::get_singleton() {
	static OS instance;
	return &instance;
}

int OS::get_process_id() const {
#if defined(_WIN32)
	return static_cast<int>(GetCurrentProcessId());
#else
	return static_cast<int>(getpid());
#endif
}

uint64_t OS::get_ticks_usec() const {
	static const auto start = std::chrono::steady_clock::now();
	const auto now = std::chrono::steady_clock::now();
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now - start).count());
}

uint64_t OS::get_ticks_msec() const {
	return get_ticks_usec() / 1000ULL;
}

Error OS::open_dynamic_library(const String &p_path, void *&r_library_handle, GDExtensionData *p_data) {
	r_library_handle = nullptr;
#if defined(_WIN32)
	const std::wstring wpath = utf8_to_wide(p_path);
	HMODULE mod = nullptr;
	if (p_data != nullptr && p_data->also_set_library_path) {
		mod = LoadLibraryExW(wpath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
	}
	if (mod == nullptr) {
		mod = LoadLibraryW(wpath.c_str());
	}
	if (mod == nullptr) {
		return ERR_CANT_OPEN;
	}
	r_library_handle = static_cast<void *>(mod);
	return OK;
#else
	(void)p_data;
	void *handle = dlopen(p_path.std_string().c_str(), RTLD_NOW | RTLD_LOCAL);
	if (handle == nullptr) {
		return ERR_CANT_OPEN;
	}
	r_library_handle = handle;
	return OK;
#endif
}

Error OS::close_dynamic_library(void *p_library_handle) {
	if (p_library_handle == nullptr) {
		return OK;
	}
#if defined(_WIN32)
	FreeLibrary(static_cast<HMODULE>(p_library_handle));
#else
	dlclose(p_library_handle);
#endif
	return OK;
}

Error OS::get_dynamic_library_symbol_handle(void *p_library_handle, const String &p_name, void *&r_symbol_handle, bool p_optional) {
	(void)p_optional;
	r_symbol_handle = nullptr;
	if (p_library_handle == nullptr) {
		return ERR_INVALID_PARAMETER;
	}
#if defined(_WIN32)
	FARPROC sym = GetProcAddress(static_cast<HMODULE>(p_library_handle), p_name.std_string().c_str());
	if (sym == nullptr) {
		return ERR_DOES_NOT_EXIST;
	}
	static_assert(sizeof(FARPROC) == sizeof(void *), "function pointer size mismatch");
	std::memcpy(&r_symbol_handle, &sym, sizeof(void *));
	return OK;
#else
	void *sym = dlsym(p_library_handle, p_name.std_string().c_str());
	if (sym == nullptr) {
		return ERR_DOES_NOT_EXIST;
	}
	r_symbol_handle = sym;
	return OK;
#endif
}

// ---------- WorkerThreadPool ----------

WorkerThreadPool *WorkerThreadPool::get_singleton() {
	static WorkerThreadPool instance;
	return &instance;
}

int WorkerThreadPool::get_thread_count() const {
	const unsigned int hw = std::thread::hardware_concurrency();
	return hw > 0 ? static_cast<int>(hw) : 1;
}

WorkerThreadPool::TaskID WorkerThreadPool::get_caller_task_id() const {
	return INVALID_TASK_ID;
}

WorkerThreadPool::GroupID WorkerThreadPool::get_caller_group_id() const {
	return tls_caller_group_id;
}

WorkerThreadPool::GroupID WorkerThreadPool::add_native_group_task(
		void (*p_func)(void *, uint32_t),
		void *p_userdata,
		int p_elements,
		int p_tasks,
		bool p_high_priority,
		const String &p_description) {
	(void)p_high_priority;
	(void)p_description;
	static std::atomic<GroupID> next_gid{ 1 };
	const GroupID gid = next_gid.fetch_add(1, std::memory_order_relaxed);
	if (p_elements <= 0 || p_func == nullptr) {
		return gid;
	}
	const int hw = get_thread_count();
	const int worker_count = std::max(1, std::min(p_elements, (p_tasks > 0) ? p_tasks : hw));
	if (worker_count == 1) {
		const GroupID prev = tls_caller_group_id;
		tls_caller_group_id = gid;
		for (int i = 0; i < p_elements; i++) {
			p_func(p_userdata, static_cast<uint32_t>(i));
		}
		tls_caller_group_id = prev;
		return gid;
	}
	std::atomic<int> cursor{ 0 };
	std::vector<std::thread> threads;
	threads.reserve(static_cast<size_t>(worker_count - 1));
	auto run = [&]() {
		const GroupID prev = tls_caller_group_id;
		tls_caller_group_id = gid;
		while (true) {
			const int idx = cursor.fetch_add(1, std::memory_order_relaxed);
			if (idx >= p_elements) {
				break;
			}
			p_func(p_userdata, static_cast<uint32_t>(idx));
		}
		tls_caller_group_id = prev;
	};
	for (int t = 1; t < worker_count; t++) {
		threads.emplace_back(run);
	}
	run();
	for (std::thread &th : threads) {
		th.join();
	}
	return gid;
}

void WorkerThreadPool::wait_for_group_task_completion(GroupID p_group_id) {
	(void)p_group_id;
	// add_native_group_task completes synchronously before returning.
}

// ---------- Standalone GpakWriter ----------

String GpakWriter::_make_chunk_path(uint32_t p_index) const {
	if (max_chunk_bytes == 0 && p_index == 0) {
		return base_path;
	}
	String stem = base_path;
	if (stem.ends_with(".gpak")) {
		stem = stem.substr(0, stem.length() - 5);
	}
	std::ostringstream oss;
	oss << stem.std_string() << "_" << std::setw(2) << std::setfill('0') << (p_index + 1U) << ".gpak";
	return String(oss.str());
}

String GpakWriter::_make_unique_tmp_path(const String &p_chunk_path) const {
	const int64_t pid = OS::get_singleton() ? static_cast<int64_t>(OS::get_singleton()->get_process_id()) : 0;
	const uint64_t ticks = OS::get_singleton() ? OS::get_singleton()->get_ticks_usec() : 0;
	String candidate;
	do {
		const uint64_t seq = g_gpak_staging_seq.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
		candidate = p_chunk_path + "." + itos(pid) + "." + itos(static_cast<int64_t>(ticks)) + "." + itos(static_cast<int64_t>(seq)) + ".tmp";
	} while (FileAccess::exists(candidate));
	return candidate;
}

uint64_t GpakWriter::_estimate_toc_bytes(uint64_t p_extra_blobs, uint64_t p_extra_entries, uint64_t p_extra_string_bytes) const {
	const uint64_t blobs = static_cast<uint64_t>(chunk_blobs.size()) + p_extra_blobs;
	const uint64_t entries = static_cast<uint64_t>(chunk_entries.size()) + p_extra_entries;
	const uint64_t strings = chunk_string_bytes + p_extra_string_bytes;
	const uint64_t buckets = compute_hash_bucket_count(entries);
	return blobs * 64ULL + entries * 32ULL + strings + buckets * 16ULL + GPAK_FOOTER_SIZE;
}

void GpakWriter::_reset_chunk_state_locked() {
	chunk_file = Ref<FileAccess>();
	current_chunk_path = String();
	current_tmp_path = String();
	current_data_pos = 0;
	chunk_blobs.clear();
	chunk_entries.clear();
	chunk_path_to_entry.clear();
	chunk_dedup.clear();
	chunk_string_bytes = static_cast<uint64_t>(mount_prefix_utf8.length());
}

Error GpakWriter::_fail_chunk_locked(Error p_err) {
	if (sticky_error == OK) {
		sticky_error = p_err;
	}
	if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
	}
	if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
		DirAccess::remove_absolute(current_tmp_path);
	}
	_reset_chunk_state_locked();
	return sticky_error;
}

Error GpakWriter::_open_chunk_locked() {
	_reset_chunk_state_locked();

	current_chunk_path = _make_chunk_path(chunk_index);
	current_tmp_path = _make_unique_tmp_path(current_chunk_path);

	const String parent_dir = current_chunk_path.get_base_dir();
	if (!parent_dir.is_empty() && !DirAccess::dir_exists_absolute(parent_dir)) {
		const Error mk_err = DirAccess::make_dir_recursive_absolute(parent_dir);
		if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
			return _fail_chunk_locked(mk_err);
		}
	}

	Error err = OK;
	chunk_file = FileAccess::open(current_tmp_path, FileAccess::WRITE | FileAccess::SKIP_PACK, &err);
	if (err != OK || chunk_file.is_null()) {
		return _fail_chunk_locked(err != OK ? err : ERR_CANT_CREATE);
	}

	GpakHeader provisional;
	provisional.magic = GPAK_HEADER_MAGIC;
	provisional.version = GPAK_FORMAT_VERSION_V1;
	provisional.header_size = GPAK_HEADER_SIZE;
	provisional.flags = 0;
	provisional.chunk_index = chunk_index;

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(provisional, header_buf);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}

	current_data_pos = GPAK_HEADER_SIZE;
	return OK;
}

void GpakWriter::_abort_locked() {
	if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
	}
	if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
		DirAccess::remove_absolute(current_tmp_path);
	}
	_reset_chunk_state_locked();
	opened = false;
	session_id++;
}

Error GpakWriter::open(const String &p_base_path, int64_t p_max_chunk_bytes, const String &p_mount_prefix, bool p_is_delta, int p_zstd_level) {
	MutexLock lock(mutex);
	if (opened) {
		_abort_locked();
	}
	if (p_base_path.is_empty() || p_max_chunk_bytes < 0) {
		return ERR_INVALID_PARAMETER;
	}
	const uint64_t chunk_limit = static_cast<uint64_t>(p_max_chunk_bytes);
	if (chunk_limit != 0 && chunk_limit < GPAK_MIN_CHUNK_BYTES) {
		return ERR_INVALID_PARAMETER;
	}
	const CharString prefix_utf8 = p_mount_prefix.utf8();
	if (prefix_utf8.length() > 0 && !gpak_is_valid_utf8_no_nul(reinterpret_cast<const uint8_t *>(prefix_utf8.get_data()), static_cast<size_t>(prefix_utf8.length()))) {
		return ERR_INVALID_PARAMETER;
	}
	base_path = p_base_path;
	max_chunk_bytes = chunk_limit;
	mount_prefix = p_mount_prefix;
	mount_prefix_utf8 = prefix_utf8;
	is_delta = p_is_delta;
	zstd_level = p_zstd_level;
	sticky_error = OK;
	chunk_index = 0;
	written_chunks.clear();
	total_entries = 0;
	total_unique_blobs = 0;
	total_dedup_bytes_saved = 0;
	total_uncompressed_bytes = 0;
	total_compressed_bytes = 0;

	const Error err = _open_chunk_locked();
	if (err != OK) {
		_abort_locked();
		return err;
	}
	session_id++;
	opened = true;
	return OK;
}

Error GpakWriter::_build_toc_locked(std::vector<uint8_t> &r_string_table, std::vector<GpakEntryRecord> &r_entries, std::vector<GpakHashBucket> &r_buckets) const {
	const uint64_t entry_count = static_cast<uint64_t>(chunk_entries.size());
	const uint32_t mount_prefix_length = static_cast<uint32_t>(mount_prefix_utf8.length());

	uint64_t total_str_size = mount_prefix_length;
	for (const PendingEntry &pe : chunk_entries) {
		total_str_size += static_cast<uint64_t>(pe.path_utf8.length());
	}
	r_string_table.resize(static_cast<size_t>(total_str_size));
	r_entries.resize(chunk_entries.size());

	uint64_t str_cursor = 0;
	if (mount_prefix_length > 0) {
		std::memcpy(r_string_table.data(), mount_prefix_utf8.get_data(), mount_prefix_length);
		str_cursor += mount_prefix_length;
	}

	for (size_t i = 0; i < chunk_entries.size(); i++) {
		const PendingEntry &pe = chunk_entries[i];
		const uint32_t plen = static_cast<uint32_t>(pe.path_utf8.length());
		if (plen > 0) {
			std::memcpy(r_string_table.data() + str_cursor, pe.path_utf8.get_data(), plen);
		}
		GpakEntryRecord rec;
		rec.path_hash = pe.path_hash;
		rec.path_offset = str_cursor;
		rec.path_length = plen;
		rec.blob_index = pe.blob_index;
		rec.entry_flags = pe.entry_flags;
		rec.reserved = 0;
		r_entries[i] = rec;
		str_cursor += plen;
	}

	const uint64_t hash_bucket_count = compute_hash_bucket_count(entry_count);
	r_buckets.assign(static_cast<size_t>(hash_bucket_count), GpakHashBucket{});
	if (hash_bucket_count == 0) {
		return OK;
	}
	const uint64_t mask = hash_bucket_count - 1ULL;
	for (uint64_t i = 0; i < entry_count; i++) {
		const uint64_t h = r_entries[static_cast<size_t>(i)].path_hash;
		uint64_t slot = h & mask;
		while (r_buckets[static_cast<size_t>(slot)].entry_index != GPAK_INVALID_INDEX) {
			slot = (slot + 1ULL) & mask;
		}
		r_buckets[static_cast<size_t>(slot)].path_hash = h;
		r_buckets[static_cast<size_t>(slot)].entry_index = static_cast<uint32_t>(i);
		r_buckets[static_cast<size_t>(slot)].reserved = 0;
	}
	return OK;
}

Error GpakWriter::_write_toc_and_footer_locked(uint64_t p_blob_table_offset, const std::vector<uint8_t> &p_string_table, const std::vector<GpakEntryRecord> &p_entries, const std::vector<GpakHashBucket> &p_buckets, uint64_t &r_footer_offset) {
	uint32_t toc_crc = 0;
	uint8_t buf[64];
	for (const GpakBlobRecord &blob : chunk_blobs) {
		gpak_encode_blob(blob, buf);
		if (!chunk_file->store_buffer(buf, 64)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, buf, 64);
	}
	for (const GpakEntryRecord &rec : p_entries) {
		gpak_encode_entry(rec, buf);
		if (!chunk_file->store_buffer(buf, 32)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, buf, 32);
	}
	const uint64_t str_size = static_cast<uint64_t>(p_string_table.size());
	if (str_size > 0) {
		if (!chunk_file->store_buffer(p_string_table.data(), str_size)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, p_string_table.data(), static_cast<size_t>(str_size));
	}
	for (const GpakHashBucket &b : p_buckets) {
		gpak_encode_bucket(b, buf);
		if (!chunk_file->store_buffer(buf, 16)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, buf, 16);
	}

	const uint64_t entry_table_offset = p_blob_table_offset + static_cast<uint64_t>(chunk_blobs.size()) * 64ULL;
	const uint64_t string_table_offset = entry_table_offset + static_cast<uint64_t>(p_entries.size()) * 32ULL;
	const uint64_t hash_table_offset = string_table_offset + str_size;
	const uint64_t hash_bucket_count = static_cast<uint64_t>(p_buckets.size());
	r_footer_offset = hash_table_offset + hash_bucket_count * 16ULL;

	GpakFooter footer;
	footer.blob_table_offset = p_blob_table_offset;
	footer.entry_table_offset = entry_table_offset;
	footer.string_table_offset = string_table_offset;
	footer.string_table_size = str_size;
	footer.hash_table_offset = hash_table_offset;
	footer.hash_bucket_count = hash_bucket_count;
	footer.toc_crc32 = toc_crc;
	footer.version = GPAK_FORMAT_VERSION_V1;
	footer.magic = GPAK_FOOTER_MAGIC;

	uint8_t footer_buf[GPAK_FOOTER_SIZE];
	gpak_encode_footer(footer, footer_buf);
	return chunk_file->store_buffer(footer_buf, GPAK_FOOTER_SIZE) ? OK : ERR_FILE_CANT_WRITE;
}

Error GpakWriter::_commit_chunk_locked() {
	if (chunk_file.is_null()) {
		return ERR_UNCONFIGURED;
	}
	const uint64_t aligned_toc = gpak_align_up_8(current_data_pos);
	if (!write_zero_padding(chunk_file, aligned_toc - current_data_pos)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}
	current_data_pos = aligned_toc;

	const uint64_t blob_count = static_cast<uint64_t>(chunk_blobs.size());
	const uint64_t entry_count = static_cast<uint64_t>(chunk_entries.size());
	if (blob_count >= GPAK_INVALID_INDEX || entry_count >= GPAK_INVALID_INDEX) {
		return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
	}

	std::vector<uint8_t> string_table;
	std::vector<GpakEntryRecord> entry_records;
	std::vector<GpakHashBucket> buckets;
	const Error build_err = _build_toc_locked(string_table, entry_records, buckets);
	if (build_err != OK) {
		return _fail_chunk_locked(build_err);
	}

	uint64_t footer_offset = 0;
	const Error write_err = _write_toc_and_footer_locked(current_data_pos, string_table, entry_records, buckets, footer_offset);
	if (write_err != OK) {
		return _fail_chunk_locked(write_err);
	}
	if (chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error());
	}

	GpakHeader header;
	header.magic = GPAK_HEADER_MAGIC;
	header.version = GPAK_FORMAT_VERSION_V1;
	header.header_size = GPAK_HEADER_SIZE;
	header.flags = GPAK_HEADER_FLAG_FINALIZED | (is_delta ? GPAK_HEADER_FLAG_DELTA : 0U);
	header.chunk_index = chunk_index;
	header.footer_offset = footer_offset;
	header.toc_offset = current_data_pos;
	header.blob_count = blob_count;
	header.entry_count = entry_count;
	header.mount_prefix_offset = 0;
	header.mount_prefix_length = static_cast<uint32_t>(mount_prefix_utf8.length());
	header.reserved = 0;

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(header, header_buf);
	chunk_file->seek(0);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE) || chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error() != OK ? chunk_file->get_error() : ERR_FILE_CANT_WRITE);
	}
	chunk_file->flush();
	if (chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error());
	}
	chunk_file->close();
	const Error close_err = chunk_file->get_error();
	chunk_file = Ref<FileAccess>();
	if (close_err != OK) {
		return _fail_chunk_locked(close_err);
	}

	const uint64_t expected_size = footer_offset + GPAK_FOOTER_SIZE;
	const int64_t actual_size = FileAccess::get_size(current_tmp_path);
	if (actual_size < 0 || static_cast<uint64_t>(actual_size) != expected_size) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}
	const Error rename_err = DirAccess::rename_absolute(current_tmp_path, current_chunk_path);
	if (rename_err != OK) {
		return _fail_chunk_locked(rename_err);
	}
	written_chunks.push_back(current_chunk_path);
	chunk_index++;
	_reset_chunk_state_locked();
	return OK;
}

void GpakWriter::_record_entry_locked(const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash, uint32_t p_blob_index) {
	auto existing = chunk_path_to_entry.find(p_virtual_path);
	if (existing != chunk_path_to_entry.end()) {
		PendingEntry &pe = chunk_entries[static_cast<size_t>(existing->second)];
		pe.blob_index = p_blob_index;
		pe.entry_flags = 0;
	} else {
		PendingEntry pe;
		pe.path = p_virtual_path;
		pe.path_utf8 = p_path_utf8;
		pe.path_hash = p_path_hash;
		pe.blob_index = p_blob_index;
		pe.entry_flags = 0;
		const uint32_t entry_idx = static_cast<uint32_t>(chunk_entries.size());
		chunk_entries.push_back(std::move(pe));
		chunk_path_to_entry.emplace(p_virtual_path, entry_idx);
		chunk_string_bytes += static_cast<uint64_t>(p_path_utf8.length());
		total_entries++;
	}
}

bool GpakWriter::_try_dedup_locked(const BlobKey &p_key, const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash) {
	auto it = chunk_dedup.find(p_key);
	if (it == chunk_dedup.end()) {
		return false;
	}
	total_dedup_bytes_saved += p_key.uncompressed_size;
	total_uncompressed_bytes += p_key.uncompressed_size;
	_record_entry_locked(p_virtual_path, p_path_utf8, p_path_hash, it->second);
	return true;
}

Error GpakWriter::_ensure_active_chunk_locked(bool p_check_session, uint64_t p_expected_session_id) {
	if (!opened || (p_check_session && session_id != p_expected_session_id)) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (chunk_file.is_null()) {
		return _open_chunk_locked();
	}
	return OK;
}

Error GpakWriter::_write_prepared_blob_locked(const BlobKey &p_key, const uint8_t *p_store_data, uint64_t p_store_size, uint64_t p_uncompressed_size, uint8_t p_codec, uint32_t p_payload_crc, size_t p_path_len, uint32_t &r_blob_index) {
	const uint64_t aligned_pos = gpak_align_up_8(current_data_pos);
	const uint64_t projected_toc = _estimate_toc_bytes(1ULL, 1ULL, p_path_len);
	uint64_t projected_total = 0;
	const bool overflowed = !gpak_checked_add(aligned_pos, p_store_size, projected_total) ||
			!gpak_checked_add(projected_total, projected_toc, projected_total);

	if (max_chunk_bytes > 0 && !chunk_entries.empty() && (overflowed || projected_total > max_chunk_bytes)) {
		const Error commit_err = _commit_chunk_locked();
		if (commit_err != OK) {
			return commit_err;
		}
		const Error open_err = _open_chunk_locked();
		if (open_err != OK) {
			return open_err;
		}
	}

	uint64_t data_offset = GPAK_HEADER_SIZE;
	if (p_uncompressed_size > 0) {
		const uint64_t aligned = gpak_align_up_8(current_data_pos);
		if (!write_zero_padding(chunk_file, aligned - current_data_pos)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos = aligned;
		data_offset = current_data_pos;
		if (!chunk_file->store_buffer(p_store_data, p_store_size)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos += p_store_size;
	}

	GpakBlobRecord blob;
	std::memcpy(blob.content_sha256, p_key.sha256, 32);
	blob.data_offset = data_offset;
	blob.compressed_size = p_store_size;
	blob.uncompressed_size = p_uncompressed_size;
	blob.codec = p_codec;
	blob.blob_flags = 0;
	blob.reserved = 0;
	blob.payload_crc32 = p_uncompressed_size > 0 ? p_payload_crc : 0;

	r_blob_index = static_cast<uint32_t>(chunk_blobs.size());
	chunk_blobs.push_back(blob);
	chunk_dedup.emplace(p_key, r_blob_index);

	total_unique_blobs++;
	total_uncompressed_bytes += p_uncompressed_size;
	total_compressed_bytes += p_store_size;
	return OK;
}

Error GpakWriter::prepare_blob_bytes(const String &p_virtual_path, std::vector<uint8_t> &&p_data, CompressionMode p_mode, int p_zstd_level, PreparedBlob &r_out) {
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}
	const CharString path_utf8 = p_virtual_path.utf8();
	const auto *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	const uint64_t p_size = static_cast<uint64_t>(p_data.size());
	const uint8_t *raw_ptr = p_data.empty() ? nullptr : p_data.data();

	r_out.virtual_path = p_virtual_path;
	r_out.path_utf8 = path_utf8;
	r_out.path_hash = gpak_fnv1a_64(path_bytes, path_len);
	r_out.uncompressed_size = p_size;
	r_out.codec = GPAK_CODEC_RAW;
	r_out.store_bytes.clear();

	CryptoCore::SHA256Context sha;
	if (sha.start() != OK || (p_size > 0 && sha.update(raw_ptr, static_cast<size_t>(p_size)) != OK) || sha.finish(r_out.sha256) != OK) {
		return FAILED;
	}
	if (p_size == 0) {
		r_out.payload_crc32 = 0;
		return OK;
	}

	bool compressed = false;
	if (p_mode == COMPRESSION_ZSTD && p_size >= GPAK_ZSTD_MIN_COMPRESS_SIZE) {
		thread_local struct BatchZstdCtx {
			ZSTD_CCtx *cctx = nullptr;
			~BatchZstdCtx() {
				if (cctx != nullptr) {
					ZSTD_freeCCtx(cctx);
				}
			}
		} tls_ctx;
		if (tls_ctx.cctx == nullptr) {
			tls_ctx.cctx = ZSTD_createCCtx();
		}
		const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_size));
		if (tls_ctx.cctx != nullptr && !ZSTD_isError(bound)) {
			r_out.store_bytes.resize(bound);
			const size_t csize = ZSTD_compressCCtx(tls_ctx.cctx, r_out.store_bytes.data(), bound, raw_ptr, static_cast<size_t>(p_size), p_zstd_level);
			if (!ZSTD_isError(csize) && static_cast<uint64_t>(csize) < p_size) {
				r_out.store_bytes.resize(csize);
				r_out.codec = GPAK_CODEC_ZSTD;
				compressed = true;
			}
		}
	}
	if (!compressed) {
		r_out.store_bytes = std::move(p_data);
		r_out.codec = GPAK_CODEC_RAW;
	}
	r_out.payload_crc32 = gpak_crc32(r_out.store_bytes.data(), r_out.store_bytes.size());
	return OK;
}

Error GpakWriter::add_prepared_blob(const PreparedBlob &p_blob, bool p_has_expected_session, uint64_t p_expected_session_id) {
	MutexLock lock(mutex);
	const Error state_err = _ensure_active_chunk_locked(p_has_expected_session, p_expected_session_id);
	if (state_err != OK) {
		return state_err;
	}
	BlobKey key;
	std::memcpy(key.sha256, p_blob.sha256, 32);
	key.uncompressed_size = p_blob.uncompressed_size;
	if (_try_dedup_locked(key, p_blob.virtual_path, p_blob.path_utf8, p_blob.path_hash)) {
		return OK;
	}
	uint32_t blob_index = GPAK_INVALID_INDEX;
	const uint8_t *store_ptr = p_blob.store_bytes.empty() ? nullptr : p_blob.store_bytes.data();
	const Error blob_err = _write_prepared_blob_locked(
			key,
			store_ptr,
			static_cast<uint64_t>(p_blob.store_bytes.size()),
			p_blob.uncompressed_size,
			p_blob.codec,
			p_blob.payload_crc32,
			static_cast<size_t>(p_blob.path_utf8.length()),
			blob_index);
	if (blob_err != OK) {
		return blob_err;
	}
	_record_entry_locked(p_blob.virtual_path, p_blob.path_utf8, p_blob.path_hash, blob_index);
	return OK;
}

uint64_t GpakWriter::get_session_id() const {
	MutexLock lock(mutex);
	return session_id;
}

int GpakWriter::get_zstd_level() const {
	MutexLock lock(mutex);
	return zstd_level;
}

String GpakWriter::get_mount_prefix() const {
	MutexLock lock(mutex);
	return mount_prefix;
}

bool GpakWriter::is_opened() const {
	MutexLock lock(mutex);
	return opened && sticky_error == OK;
}

Error GpakWriter::flush_chunk() {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (chunk_file.is_null() || chunk_entries.empty()) {
		return OK;
	}
	return _commit_chunk_locked();
}

Error GpakWriter::finish() {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	Error err = sticky_error;
	if (err == OK && chunk_file.is_valid() && (!chunk_entries.empty() || written_chunks.is_empty())) {
		err = _commit_chunk_locked();
	} else if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
		if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
			DirAccess::remove_absolute(current_tmp_path);
		}
		_reset_chunk_state_locked();
	}
	opened = false;
	session_id++;
	return err != OK ? err : sticky_error;
}

void GpakWriter::abort() {
	MutexLock lock(mutex);
	_abort_locked();
}

PackedStringArray GpakWriter::get_written_chunks() const {
	MutexLock lock(mutex);
	return written_chunks;
}

uint64_t GpakWriter::get_entry_count() const {
	MutexLock lock(mutex);
	return total_entries;
}

uint64_t GpakWriter::get_unique_blob_count() const {
	MutexLock lock(mutex);
	return total_unique_blobs;
}

uint64_t GpakWriter::get_dedup_bytes_saved() const {
	MutexLock lock(mutex);
	return total_dedup_bytes_saved;
}

uint64_t GpakWriter::get_total_uncompressed_bytes() const {
	MutexLock lock(mutex);
	return total_uncompressed_bytes;
}

uint64_t GpakWriter::get_total_compressed_bytes() const {
	MutexLock lock(mutex);
	return total_compressed_bytes;
}

GpakWriter::~GpakWriter() {
	abort();
}
