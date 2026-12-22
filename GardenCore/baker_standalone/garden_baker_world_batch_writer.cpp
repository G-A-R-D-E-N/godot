/**************************************************************************/
/*  garden_baker_world_batch_writer.cpp                                   */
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

#include "garden_baker_world_batch_writer.h"

#include "baker_worldspace_tscn.h"
#include "core/io/dir_access.h"
#include "core/os/os.h"
#include "garden_baker_world_tscn_json.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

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

constexpr int MIN_WORKERS = 1;
constexpr int MAX_WORKERS = 64;

std::atomic<uint64_t> g_batch_seq{ 1 };

struct BatchCounters {
	std::atomic<int> compiled{ 0 };
	std::atomic<int> skipped{ 0 };
	std::atomic<int> failed{ 0 };
	std::mutex mutex;
	std::vector<std::string> compiled_stems;
	std::vector<std::pair<std::string, std::string>> errors;

	void add_compiled(const std::string &p_stem) {
		std::lock_guard<std::mutex> lock(mutex);
		compiled_stems.push_back(p_stem);
	}

	void add_error(const std::string &p_stem, const std::string &p_err) {
		std::lock_guard<std::mutex> lock(mutex);
		errors.emplace_back(p_stem, p_err);
	}
};

struct BatchContext {
	const std::vector<GardenBaker::WorldspaceCellSpec> *jobs = nullptr;
	std::string out_dir;
	bool overwrite = true;
	int64_t pid = 0;
	BatchCounters *counters = nullptr;
};

struct ReplaceResult {
	bool ok = false;
	bool skipped = false;
	std::string error;
};

bool is_safe_stem(const std::string &p_stem) {
	if (p_stem.empty() || p_stem.find("..") != std::string::npos) {
		return false;
	}
	for (char c : p_stem) {
		if (c == '/' || c == '\\' || c == '\0') {
			return false;
		}
	}
	return true;
}

std::string join_path(const std::string &p_dir, const std::string &p_file) {
	if (p_dir.empty()) {
		return p_file;
	}
	const char last = p_dir.back();
	return (last == '/' || last == '\\') ? (p_dir + p_file) : (p_dir + "/" + p_file);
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
	size_t off = 0;
	while (off < p_data.size()) {
		const size_t rem = p_data.size() - off;
		const DWORD chunk = static_cast<DWORD>(rem < (1u << 20) ? rem : (1u << 20));
		DWORD wrote = 0;
		if (!WriteFile(h, p_data.data() + off, chunk, &wrote, nullptr) || wrote == 0) {
			r_err = "WriteFile failed for '" + p_path + "' (winerr=" + std::to_string(GetLastError()) + ")";
			CloseHandle(h);
			return false;
		}
		off += wrote;
	}
	CloseHandle(h);
	return true;
}

void remove_quiet(const std::string &p_path) {
	DeleteFileW(utf8_to_wide(p_path).c_str());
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
	size_t off = 0;
	while (off < p_data.size()) {
		const ssize_t n = ::write(fd, p_data.data() + off, p_data.size() - off);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0) {
			r_err = "write failed for '" + p_path + "' (errno=" + std::to_string(errno) + ")";
			::close(fd);
			return false;
		}
		off += static_cast<size_t>(n);
	}
	if (::close(fd) != 0) {
		r_err = "close failed for '" + p_path + "' (errno=" + std::to_string(errno) + ")";
		return false;
	}
	return true;
}

void remove_quiet(const std::string &p_path) {
	::unlink(p_path.c_str());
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

void run_single_job(const GardenBaker::WorldspaceCellSpec &p_job, const BatchContext &p_ctx) {
	BatchCounters &counters = *p_ctx.counters;
	if (!p_job.valid) {
		counters.failed.fetch_add(1, std::memory_order_relaxed);
		counters.add_error(p_job.stem, p_job.parse_error);
		return;
	}
	const std::string dst = join_path(p_ctx.out_dir, p_job.stem + ".tscn");
	if (!p_ctx.overwrite && file_non_empty(dst)) {
		counters.skipped.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	std::string tscn;
	std::string err;
	if (!GardenBaker::emit_worldspace_cell_tscn(p_job, tscn, err)) {
		counters.failed.fetch_add(1, std::memory_order_relaxed);
		counters.add_error(p_job.stem, err);
		return;
	}
	const uint64_t seq = g_batch_seq.fetch_add(1, std::memory_order_relaxed);
	const std::string tmp = dst + ".tmp." + std::to_string(p_ctx.pid) + "." + std::to_string(seq);
	if (!write_all_bytes(tmp, tscn, err)) {
		remove_quiet(tmp);
		counters.failed.fetch_add(1, std::memory_order_relaxed);
		counters.add_error(p_job.stem, err);
		return;
	}
	if (!p_job.failure_marker_path.empty() && !p_job.failure_marker_text.empty()) {
		std::string marker_err;
		write_all_bytes(p_job.failure_marker_path, p_job.failure_marker_text, marker_err);
	}
	const ReplaceResult replaced = atomic_replace(tmp, dst, p_ctx.overwrite);
	if (!replaced.ok) {
		remove_quiet(tmp);
		counters.failed.fetch_add(1, std::memory_order_relaxed);
		counters.add_error(p_job.stem, replaced.error);
		return;
	}
	if (replaced.skipped) {
		remove_quiet(tmp);
		counters.skipped.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	if (!p_job.failure_marker_path.empty() && p_job.failure_marker_text.empty()) {
		remove_quiet(p_job.failure_marker_path);
	}
	counters.compiled.fetch_add(1, std::memory_order_relaxed);
	counters.add_compiled(p_job.stem);
}

GardenBaker::WorldspaceCellSpec parse_one_job(const Variant &p_raw, int64_t p_idx) {
	GardenBaker::WorldspaceCellSpec cell;
	if (p_raw.get_type() != Variant::DICTIONARY) {
		cell.stem = "cell_" + std::to_string(p_idx);
		cell.valid = false;
		cell.parse_error = "cell entry must be a JSON object";
		return cell;
	}
	const Dictionary d = p_raw;
	if (!GardenBakerWorldApi::parse_worldspace_cell_spec(d, cell, cell.parse_error)) {
		cell.valid = false;
		return cell;
	}
	if (!is_safe_stem(cell.stem)) {
		cell.valid = false;
		cell.parse_error = "invalid cell stem (path separator or '..' not allowed)";
		return cell;
	}
	cell.failure_marker_path = String(d.get("failure_marker_path", "")).strip_edges().std_string();
	cell.failure_marker_text = String(d.get("failure_marker_text", "")).std_string();
	return cell;
}

size_t run_pool(const BatchContext &p_ctx, size_t p_workers) {
	if (p_workers <= 1u) {
		for (const auto &job : *p_ctx.jobs) {
			run_single_job(job, p_ctx);
		}
		return 1u;
	}
	std::atomic<size_t> next{ 0 };
	auto drain = [&]() {
		while (true) {
			const size_t i = next.fetch_add(1, std::memory_order_relaxed);
			if (i >= p_ctx.jobs->size()) {
				break;
			}
			run_single_job((*p_ctx.jobs)[i], p_ctx);
		}
	};
	std::vector<std::thread> workers;
	workers.reserve(p_workers - 1u);
	for (size_t t = 1u; t < p_workers; t++) {
		try {
			workers.emplace_back(drain);
		} catch (...) {
			break;
		}
	}
	drain();
	for (std::thread &w : workers) {
		if (w.joinable()) {
			w.join();
		}
	}
	return workers.size() + 1u;
}

Dictionary pack_batch_result(const BatchCounters &p_counters, int p_threads, int64_t p_elapsed_ms) {
	Dictionary out;
	const int failed = p_counters.failed.load(std::memory_order_relaxed);
	out["ok"] = (failed == 0);
	out["compiled"] = p_counters.compiled.load(std::memory_order_relaxed);
	out["skipped"] = p_counters.skipped.load(std::memory_order_relaxed);
	out["failed"] = failed;
	out["threads_used"] = p_threads;
	out["elapsed_ms"] = p_elapsed_ms;
	PackedStringArray stems;
	for (const std::string &s : p_counters.compiled_stems) {
		stems.push_back(String::utf8(s.c_str(), static_cast<int>(s.size())));
	}
	out["compiled_stems"] = stems;
	Array errs;
	for (const auto &kv : p_counters.errors) {
		Dictionary ed;
		ed["stem"] = String::utf8(kv.first.c_str(), static_cast<int>(kv.first.size()));
		ed["error"] = String::utf8(kv.second.c_str(), static_cast<int>(kv.second.size()));
		errs.push_back(ed);
	}
	out["errors"] = errs;
	return out;
}

} // namespace

Dictionary dispatch_worldspace_batch(const Dictionary &p_root) {
	const uint64_t start_ms = OS::get_singleton() ? OS::get_singleton()->get_ticks_msec() : 0ULL;
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	if (!spec.has("cells") || spec["cells"].get_type() != Variant::ARRAY) {
		BatchCounters c;
		c.failed.store(1);
		c.add_error("", "worldspace_batch requires 'cells' array");
		return pack_batch_result(c, 0, 0);
	}
	const Array cells = spec["cells"];
	if (cells.is_empty()) {
		return pack_batch_result(BatchCounters{}, 0, 0);
	}
	const String out_dir = String(spec.get("out_dir", "")).strip_edges();
	if (out_dir.is_empty()) {
		BatchCounters c;
		c.failed.store(static_cast<int>(cells.size()));
		c.add_error("", "out_dir is empty");
		return pack_batch_result(c, 0, 0);
	}
	const Error mk_err = DirAccess::make_dir_recursive_absolute(out_dir);
	if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
		BatchCounters c;
		c.failed.store(static_cast<int>(cells.size()));
		c.add_error("", "failed to create out_dir (err=" + std::to_string(int(mk_err)) + ")");
		return pack_batch_result(c, 0, 0);
	}
	std::vector<GardenBaker::WorldspaceCellSpec> jobs;
	jobs.reserve(static_cast<size_t>(cells.size()));
	for (int64_t i = 0; i < cells.size(); i++) {
		jobs.push_back(parse_one_job(cells[i], i));
	}
	const unsigned int hw_raw = std::thread::hardware_concurrency();
	const int hw = static_cast<int>(hw_raw > 0u ? hw_raw : 1u);
	const int req = spec.has("threads") && int(spec["threads"]) > 0 ? int(spec["threads"]) : hw;
	const int clamped = req < MIN_WORKERS ? MIN_WORKERS : (req > MAX_WORKERS ? MAX_WORKERS : req);
	const size_t job_count = jobs.size();
	const size_t workers = static_cast<size_t>(clamped) < job_count ? static_cast<size_t>(clamped) : job_count;
	BatchCounters counters;
	const int64_t pid = OS::get_singleton() ? static_cast<int64_t>(OS::get_singleton()->get_process_id()) : 0;
	const BatchContext ctx{ &jobs, out_dir.std_string(), bool(spec.get("overwrite", true)), pid, &counters };
	const size_t used = run_pool(ctx, workers > 0u ? workers : 1u);
	const uint64_t end_ms = OS::get_singleton() ? OS::get_singleton()->get_ticks_msec() : start_ms;
	return pack_batch_result(counters, static_cast<int>(used), static_cast<int64_t>(end_ms - start_ms));
}

} // namespace GardenBakerWorldExtras
