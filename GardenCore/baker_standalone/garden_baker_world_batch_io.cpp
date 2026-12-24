/**************************************************************************/
/*  garden_baker_world_batch_io.cpp                                       */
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

#include "garden_baker_world_batch_io.h"

#include "core/os/os.h"

#include <atomic>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace GardenBakerWorldExtras {

namespace {

constexpr int MAX_TMP_ATTEMPTS = 16;

std::atomic<uint64_t> g_batch_seq{ 1 };

uint64_t next_temp_nonce(int64_t p_pid, uint64_t p_seq) {
	uint64_t x = static_cast<uint64_t>(p_pid) ^ (p_seq * 0x9e3779b97f4a7c15ULL);
	if (OS::get_singleton()) {
		x ^= OS::get_singleton()->get_ticks_usec() * 0xbf58476d1ce4e5b9ULL;
	}
	x ^= x >> 30;
	x *= 0xbf58476d1ce4e5b9ULL;
	x ^= x >> 27;
	x *= 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

std::string make_temp_path(const std::string &p_dst, int64_t p_pid) {
	const uint64_t seq = g_batch_seq.fetch_add(1, std::memory_order_relaxed);
	const uint64_t nonce = next_temp_nonce(p_pid, seq);
	return p_dst + ".tmp." + std::to_string(p_pid) + "." + std::to_string(seq) + "." + std::to_string(nonce);
}

#ifdef _WIN32

std::wstring utf8_to_wide(const std::string &p_utf8) {
	if (p_utf8.empty()) {
		return std::wstring();
	}
	const int n = MultiByteToWideChar(CP_UTF8, 0, p_utf8.data(), static_cast<int>(p_utf8.size()), nullptr, 0);
	if (n <= 0) {
		return std::wstring();
	}
	std::wstring out(static_cast<size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, p_utf8.data(), static_cast<int>(p_utf8.size()), out.data(), n);
	return out;
}

bool write_handle_all(HANDLE p_h, const std::string &p_path, const std::string &p_data, std::string &r_err) {
	size_t off = 0;
	while (off < p_data.size()) {
		const size_t rem = p_data.size() - off;
		const DWORD chunk = static_cast<DWORD>(rem < (1u << 20) ? rem : (1u << 20));
		DWORD wrote = 0;
		if (!WriteFile(p_h, p_data.data() + off, chunk, &wrote, nullptr) || wrote == 0) {
			r_err = "WriteFile failed for '" + p_path + "' (winerr=" + std::to_string(GetLastError()) + ")";
			CloseHandle(p_h);
			return false;
		}
		off += wrote;
	}
	CloseHandle(p_h);
	return true;
}

#else

bool write_fd_all(int p_fd, const std::string &p_path, const std::string &p_data, std::string &r_err) {
	size_t off = 0;
	while (off < p_data.size()) {
		const ssize_t n = ::write(p_fd, p_data.data() + off, p_data.size() - off);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0) {
			r_err = "write failed for '" + p_path + "' (errno=" + std::to_string(errno) + ")";
			::close(p_fd);
			return false;
		}
		off += static_cast<size_t>(n);
	}
	if (::close(p_fd) != 0) {
		r_err = "close failed for '" + p_path + "' (errno=" + std::to_string(errno) + ")";
		return false;
	}
	return true;
}

#endif

} // namespace

#ifdef _WIN32

bool file_non_empty(const std::string &p_path) {
	WIN32_FILE_ATTRIBUTE_DATA fad;
	if (!GetFileAttributesExW(utf8_to_wide(p_path).c_str(), GetFileExInfoStandard, &fad)) {
		return false;
	}
	if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
		return false;
	}
	const uint64_t sz = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | static_cast<uint64_t>(fad.nFileSizeLow);
	return sz > 0;
}

bool write_all_bytes(const std::string &p_path, const std::string &p_data, std::string &r_err) {
	HANDLE h = CreateFileW(utf8_to_wide(p_path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		r_err = "CreateFileW failed for '" + p_path + "' (winerr=" + std::to_string(GetLastError()) + ")";
		return false;
	}
	return write_handle_all(h, p_path, p_data, r_err);
}

void remove_quiet(const std::string &p_path) {
	DeleteFileW(utf8_to_wide(p_path).c_str());
}

TempWriteResult write_exclusive_temp(const std::string &p_dst, const std::string &p_data, int64_t p_pid) {
	TempWriteResult res;
	for (int attempt = 0; attempt < MAX_TMP_ATTEMPTS; attempt++) {
		const std::string cand = make_temp_path(p_dst, p_pid);
		HANDLE h = CreateFileW(utf8_to_wide(cand).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) {
			const DWORD err = GetLastError();
			if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) {
				continue;
			}
			res.error = "CreateFileW(CREATE_NEW) failed for '" + cand + "' (winerr=" + std::to_string(err) + ")";
			return res;
		}
		res.path = cand;
		res.ok = write_handle_all(h, cand, p_data, res.error);
		if (!res.ok) {
			remove_quiet(res.path);
			res.path.clear();
		}
		return res;
	}
	res.error = "failed to create unique temp file for '" + p_dst + "'";
	return res;
}

ReplaceResult atomic_replace(const std::string &p_tmp, const std::string &p_dst, bool p_overwrite) {
	ReplaceResult res;
	const std::wstring wtmp = utf8_to_wide(p_tmp);
	const std::wstring wdst = utf8_to_wide(p_dst);
	const DWORD flags = MOVEFILE_WRITE_THROUGH | (p_overwrite ? MOVEFILE_REPLACE_EXISTING : 0);
	if (MoveFileExW(wtmp.c_str(), wdst.c_str(), flags)) {
		res.ok = true;
		return res;
	}
	const DWORD err = GetLastError();
	if (!p_overwrite && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)) {
		if (file_non_empty(p_dst)) {
			res.ok = true;
			res.skipped = true;
			return res;
		}
		if (MoveFileExW(wtmp.c_str(), wdst.c_str(), MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING)) {
			res.ok = true;
			return res;
		}
	}
	res.error = "MoveFileExW failed '" + p_tmp + "' -> '" + p_dst + "' (winerr=" + std::to_string(GetLastError()) + ")";
	return res;
}

#else

bool file_non_empty(const std::string &p_path) {
	struct stat st;
	return ::stat(p_path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

bool write_all_bytes(const std::string &p_path, const std::string &p_data, std::string &r_err) {
	const int fd = ::open(p_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		r_err = "open failed for '" + p_path + "' (errno=" + std::to_string(errno) + ")";
		return false;
	}
	return write_fd_all(fd, p_path, p_data, r_err);
}

void remove_quiet(const std::string &p_path) {
	::unlink(p_path.c_str());
}

TempWriteResult write_exclusive_temp(const std::string &p_dst, const std::string &p_data, int64_t p_pid) {
	TempWriteResult res;
	int open_flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_NOFOLLOW
	open_flags |= O_NOFOLLOW;
#endif
	for (int attempt = 0; attempt < MAX_TMP_ATTEMPTS; attempt++) {
		const std::string cand = make_temp_path(p_dst, p_pid);
		const int fd = ::open(cand.c_str(), open_flags, 0600);
		if (fd < 0) {
			if (errno == EEXIST) {
				continue;
			}
			res.error = "open(O_EXCL) failed for '" + cand + "' (errno=" + std::to_string(errno) + ")";
			return res;
		}
		res.path = cand;
		res.ok = write_fd_all(fd, cand, p_data, res.error);
		if (!res.ok) {
			remove_quiet(res.path);
			res.path.clear();
		}
		return res;
	}
	res.error = "failed to create unique temp file for '" + p_dst + "'";
	return res;
}

ReplaceResult atomic_replace(const std::string &p_tmp, const std::string &p_dst, bool p_overwrite) {
	ReplaceResult res;
	if (p_overwrite) {
		res.ok = (::rename(p_tmp.c_str(), p_dst.c_str()) == 0);
		if (!res.ok) {
			res.error = "rename failed '" + p_tmp + "' -> '" + p_dst + "' (errno=" + std::to_string(errno) + ")";
		}
		return res;
	}
	if (::link(p_tmp.c_str(), p_dst.c_str()) == 0) {
		::unlink(p_tmp.c_str());
		res.ok = true;
		return res;
	}
	if (errno == EEXIST && file_non_empty(p_dst)) {
		res.ok = true;
		res.skipped = true;
		return res;
	}
	if (errno == EEXIST && ::rename(p_tmp.c_str(), p_dst.c_str()) == 0) {
		res.ok = true;
		return res;
	}
	res.error = "link failed '" + p_tmp + "' -> '" + p_dst + "' (errno=" + std::to_string(errno) + ")";
	return res;
}

#endif

} // namespace GardenBakerWorldExtras
