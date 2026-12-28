/**************************************************************************/
/*  gpu_upscale_caps.cpp                                                  */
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

#include "gpu_upscale_caps.h"

#include <algorithm>
#include <cstring>

namespace GardenUpscaling {

namespace {

static char ascii_lower(char p_c) {
	if (p_c >= 'A' && p_c <= 'Z') {
		return char(p_c + ('a' - 'A'));
	}
	return p_c;
}

static bool contains_ci(std::string_view p_haystack, std::string_view p_needle) {
	if (p_needle.empty()) {
		return true;
	}
	if (p_haystack.size() < p_needle.size()) {
		return false;
	}
	for (size_t i = 0; i <= p_haystack.size() - p_needle.size(); i++) {
		bool match = true;
		for (size_t j = 0; j < p_needle.size(); j++) {
			if (ascii_lower(p_haystack[i + j]) != ascii_lower(p_needle[j])) {
				match = false;
				break;
			}
		}
		if (match) {
			return true;
		}
	}
	return false;
}

static bool is_ascii_alnum(char p_c) {
	return (p_c >= 'a' && p_c <= 'z') || (p_c >= 'A' && p_c <= 'Z') || (p_c >= '0' && p_c <= '9');
}

static bool contains_token_ci(std::string_view p_haystack, std::string_view p_needle) {
	if (p_needle.empty() || p_haystack.size() < p_needle.size()) {
		return false;
	}
	for (size_t i = 0; i <= p_haystack.size() - p_needle.size(); i++) {
		if (i > 0 && is_ascii_alnum(p_haystack[i - 1])) {
			continue;
		}
		const size_t end = i + p_needle.size();
		if (end < p_haystack.size() && is_ascii_alnum(p_haystack[end])) {
			continue;
		}
		bool match = true;
		for (size_t j = 0; j < p_needle.size(); j++) {
			if (ascii_lower(p_haystack[i + j]) != ascii_lower(p_needle[j])) {
				match = false;
				break;
			}
		}
		if (match) {
			return true;
		}
	}
	return false;
}

static bool is_ascii_digit(char p_c) {
	return p_c >= '0' && p_c <= '9';
}

static bool contains_mx_or_gt_model(std::string_view p_name) {
	for (size_t i = 0; i + 3 < p_name.size(); i++) {
		if (i > 0 && is_ascii_alnum(p_name[i - 1])) {
			continue;
		}
		const char c0 = ascii_lower(p_name[i]);
		const char c1 = ascii_lower(p_name[i + 1]);
		if (c0 == 'm' && c1 == 'x' && i + 4 < p_name.size() &&
				is_ascii_digit(p_name[i + 2]) && is_ascii_digit(p_name[i + 3]) && is_ascii_digit(p_name[i + 4])) {
			return true;
		}
		if (c0 == 'g' && c1 == 't') {
			size_t k = i + 2;
			while (k < p_name.size() && p_name[k] == ' ') {
				k++;
			}
			if (k + 2 < p_name.size() && is_ascii_digit(p_name[k]) && is_ascii_digit(p_name[k + 1]) && is_ascii_digit(p_name[k + 2])) {
				return true;
			}
		}
	}
	return false;
}

static bool match_bounded_model_suffix(std::string_view p_name, size_t p_after_digits, bool p_is_nvidia) {
	if (p_after_digits >= p_name.size() || !is_ascii_alnum(p_name[p_after_digits])) {
		return true;
	}
	const std::string_view tail = p_name.substr(p_after_digits);
	auto starts_token_ci = [&](std::string_view p_tok) {
		if (tail.size() < p_tok.size()) {
			return false;
		}
		for (size_t i = 0; i < p_tok.size(); i++) {
			if (ascii_lower(tail[i]) != ascii_lower(p_tok[i])) {
				return false;
			}
		}
		return tail.size() == p_tok.size() || !is_ascii_alnum(tail[p_tok.size()]);
	};
	if (p_is_nvidia) {
		return starts_token_ci("ti") || starts_token_ci("super");
	}
	return starts_token_ci("xt") || starts_token_ci("xtx") || starts_token_ci("gre");
}

static bool contains_prefix_series_4digit(std::string_view p_name, std::string_view p_prefix, char p_digit0, char p_digit1, bool p_is_nvidia) {
	if (p_name.size() < p_prefix.size() + 4) {
		return false;
	}
	for (size_t i = 0; i + p_prefix.size() < p_name.size(); i++) {
		if (i > 0 && is_ascii_alnum(p_name[i - 1])) {
			continue;
		}
		bool pref_match = true;
		for (size_t j = 0; j < p_prefix.size(); j++) {
			if (ascii_lower(p_name[i + j]) != ascii_lower(p_prefix[j])) {
				pref_match = false;
				break;
			}
		}
		if (!pref_match) {
			continue;
		}
		size_t k = i + p_prefix.size();
		while (k < p_name.size() && (p_name[k] == ' ' || p_name[k] == '\t')) {
			k++;
		}
		if (k + 4 <= p_name.size() &&
				p_name[k] == p_digit0 &&
				(p_digit1 == '?' ? is_ascii_digit(p_name[k + 1]) : (p_name[k + 1] == p_digit1)) &&
				is_ascii_digit(p_name[k + 2]) &&
				is_ascii_digit(p_name[k + 3]) &&
				match_bounded_model_suffix(p_name, k + 4, p_is_nvidia)) {
			return true;
		}
	}
	return false;
}

static bool contains_rtx_series(std::string_view p_name, char p_digit0, char p_digit1) {
	return contains_prefix_series_4digit(p_name, "rtx", p_digit0, p_digit1, true);
}

static bool is_nvidia_blackwell_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x2B85u:
		case 0x2B87u:
		case 0x2B8Cu:
		case 0x2C02u:
		case 0x2C05u:
		case 0x2C09u:
		case 0x2C18u:
		case 0x2C19u:
		case 0x2C2Cu:
		case 0x2C58u:
		case 0x2C59u:
		case 0x2D04u:
		case 0x2D05u:
		case 0x2D18u:
		case 0x2D19u:
		case 0x2D58u:
		case 0x2D59u:
		case 0x2D83u:
		case 0x2D98u:
		case 0x2DD8u:
		case 0x2F02u:
		case 0x2F04u:
		case 0x2F06u:
		case 0x2F18u:
		case 0x2F58u:
			return true;
		default:
			return false;
	}
}

static bool is_nvidia_ada_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x2682u:
		case 0x2684u:
		case 0x2685u:
		case 0x2687u:
		case 0x2689u:
		case 0x26B1u:
		case 0x26B2u:
		case 0x26B3u:
		case 0x2702u:
		case 0x2703u:
		case 0x2704u:
		case 0x2705u:
		case 0x2709u:
		case 0x2717u:
		case 0x2730u:
		case 0x2757u:
		case 0x2770u:
		case 0x2782u:
		case 0x2783u:
		case 0x2786u:
		case 0x2788u:
		case 0x27A0u:
		case 0x27B0u:
		case 0x27B1u:
		case 0x27B2u:
		case 0x27BAu:
		case 0x27BBu:
		case 0x27E0u:
		case 0x2803u:
		case 0x2805u:
		case 0x2808u:
		case 0x2820u:
		case 0x2838u:
		case 0x2860u:
		case 0x2870u:
		case 0x2871u:
		case 0x2882u:
		case 0x28A0u:
		case 0x28A1u:
		case 0x28B0u:
		case 0x28B1u:
		case 0x28B8u:
		case 0x28B9u:
		case 0x28BAu:
		case 0x28E0u:
		case 0x28E1u:
			return true;
		default:
			return false;
	}
}

static bool is_nvidia_ampere_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x2203u:
		case 0x2204u:
		case 0x2205u:
		case 0x2206u:
		case 0x2207u:
		case 0x2208u:
		case 0x220Au:
		case 0x2216u:
		case 0x222Bu:
		case 0x222Fu:
		case 0x2230u:
		case 0x2231u:
		case 0x2232u:
		case 0x2233u:
		case 0x2414u:
		case 0x2420u:
		case 0x2438u:
		case 0x2460u:
		case 0x2482u:
		case 0x2484u:
		case 0x2486u:
		case 0x2487u:
		case 0x2488u:
		case 0x2489u:
		case 0x248Cu:
		case 0x248Du:
		case 0x248Eu:
		case 0x249Cu:
		case 0x249Du:
		case 0x24A0u:
		case 0x24ADu:
		case 0x24AFu:
		case 0x24B0u:
		case 0x24B1u:
		case 0x24B6u:
		case 0x24B7u:
		case 0x24B8u:
		case 0x24B9u:
		case 0x24BAu:
		case 0x24BBu:
		case 0x24BFu:
		case 0x24C7u:
		case 0x24C8u:
		case 0x24C9u:
		case 0x24DCu:
		case 0x24DDu:
		case 0x24E0u:
		case 0x24FAu:
		case 0x2501u:
		case 0x2503u:
		case 0x2504u:
		case 0x2507u:
		case 0x2508u:
		case 0x2509u:
		case 0x2520u:
		case 0x2521u:
		case 0x2523u:
		case 0x252Fu:
		case 0x2531u:
		case 0x2544u:
		case 0x2560u:
		case 0x2561u:
		case 0x2563u:
		case 0x2571u:
		case 0x2582u:
		case 0x2583u:
		case 0x2584u:
		case 0x25A0u:
		case 0x25A2u:
		case 0x25A5u:
		case 0x25A7u:
		case 0x25A9u:
		case 0x25ABu:
		case 0x25ACu:
		case 0x25ADu:
		case 0x25AFu:
		case 0x25B0u:
		case 0x25B2u:
		case 0x25B8u:
		case 0x25B9u:
		case 0x25BAu:
		case 0x25BBu:
		case 0x25BCu:
		case 0x25BDu:
		case 0x25E0u:
		case 0x25E2u:
		case 0x25E5u:
		case 0x25ECu:
		case 0x25EDu:
		case 0x25F9u:
		case 0x25FAu:
		case 0x25FBu:
		case 0x2822u:
		case 0x28A3u:
		case 0x28E3u:
			return true;
		default:
			return false;
	}
}

static bool is_nvidia_turing_rtx_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x1E02u:
		case 0x1E03u:
		case 0x1E04u:
		case 0x1E07u:
		case 0x1E2Du:
		case 0x1E2Eu:
		case 0x1E30u:
		case 0x1E36u:
		case 0x1E37u:
		case 0x1E3Cu:
		case 0x1E3Du:
		case 0x1E3Eu:
		case 0x1E78u:
		case 0x1E81u:
		case 0x1E82u:
		case 0x1E84u:
		case 0x1E87u:
		case 0x1E89u:
		case 0x1E90u:
		case 0x1E91u:
		case 0x1E93u:
		case 0x1EB0u:
		case 0x1EB1u:
		case 0x1EB5u:
		case 0x1EB6u:
		case 0x1EC2u:
		case 0x1EC7u:
		case 0x1ED0u:
		case 0x1ED1u:
		case 0x1ED3u:
		case 0x1EF5u:
		case 0x1F02u:
		case 0x1F03u:
		case 0x1F04u:
		case 0x1F06u:
		case 0x1F07u:
		case 0x1F08u:
		case 0x1F10u:
		case 0x1F11u:
		case 0x1F12u:
		case 0x1F14u:
		case 0x1F15u:
		case 0x1F36u:
		case 0x1F42u:
		case 0x1F47u:
		case 0x1F50u:
		case 0x1F51u:
		case 0x1F54u:
		case 0x1F55u:
		case 0x1F76u:
			return true;
		default:
			return false;
	}
}

static bool is_amd_rdna4_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x7550u:
		case 0x7551u:
		case 0x7590u:
			return true;
		default:
			return false;
	}
}

static bool is_amd_rdna3_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x73F0u:
		case 0x7444u:
		case 0x7446u:
		case 0x7448u:
		case 0x7449u:
		case 0x744Au:
		case 0x744Bu:
		case 0x744Cu:
		case 0x745Eu:
		case 0x7460u:
		case 0x7461u:
		case 0x7470u:
		case 0x7471u:
		case 0x7479u:
		case 0x747Eu:
		case 0x7480u:
		case 0x7481u:
		case 0x7483u:
		case 0x7487u:
		case 0x7489u:
		case 0x7499u:
		case 0x749Fu:
			return true;
		default:
			return false;
	}
}

static bool is_amd_rdna2_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x73A1u:
		case 0x73A2u:
		case 0x73A3u:
		case 0x73A5u:
		case 0x73ABu:
		case 0x73AEu:
		case 0x73AFu:
		case 0x73BFu:
		case 0x73DFu:
		case 0x73E0u:
		case 0x73E1u:
		case 0x73E3u:
		case 0x73E8u:
		case 0x73E9u:
		case 0x73EAu:
		case 0x73EBu:
		case 0x73ECu:
		case 0x73EDu:
		case 0x73EFu:
		case 0x73FFu:
		case 0x7421u:
		case 0x7422u:
		case 0x7423u:
		case 0x7424u:
		case 0x743Fu:
			return true;
		default:
			return false;
	}
}

static bool is_intel_arc_id(uint32_t p_device_id) {
	switch (p_device_id) {
		case 0x5690u:
		case 0x5691u:
		case 0x5692u:
		case 0x5693u:
		case 0x5694u:
		case 0x5696u:
		case 0x5697u:
		case 0x5698u:
		case 0x56A0u:
		case 0x56A1u:
		case 0x56A2u:
		case 0x56A3u:
		case 0x56A4u:
		case 0x56A5u:
		case 0x56A6u:
		case 0x56A7u:
		case 0x56A8u:
		case 0x56A9u:
		case 0x56B0u:
		case 0x56B1u:
		case 0x56B2u:
		case 0x56B3u:
		case 0x56BAu:
		case 0x56BBu:
		case 0x56BCu:
		case 0x56BDu:
		case 0x56BEu:
		case 0x56BFu:
		case 0xE202u:
		case 0xE20Bu:
		case 0xE20Cu:
		case 0xE211u:
		case 0xE212u:
		case 0xE216u:
		case 0xE220u:
		case 0xE221u:
		case 0xE222u:
		case 0xE223u:
			return true;
		default:
			return false;
	}
}

static bool match_ci_token_at(std::string_view p_name, size_t p_pos, std::string_view p_token, size_t &r_end) {
	if (p_pos + p_token.size() > p_name.size()) {
		return false;
	}
	for (size_t j = 0; j < p_token.size(); j++) {
		if (ascii_lower(p_name[p_pos + j]) != ascii_lower(p_token[j])) {
			return false;
		}
	}
	const size_t end = p_pos + p_token.size();
	if (end < p_name.size() && is_ascii_alnum(p_name[end])) {
		return false;
	}
	r_end = end;
	return true;
}

static bool is_workstation_ada_sep(char p_c) {
	return p_c == ' ' || p_c == '\t' || p_c == '-' || p_c == '/' || p_c == '(' || p_c == ')';
}

static bool contains_rtx_workstation_ada(std::string_view p_name) {
	static constexpr std::string_view kModels[] = {
		"500", "1000", "2000", "3000", "3500", "4000", "4500", "5000", "6000"
	};
	static constexpr std::string_view kModifiers[] = {
		"sff", "laptop", "mobile", "embedded", "gpu", "workstation"
	};
	for (size_t i = 0; i + 3 < p_name.size(); i++) {
		if (i > 0 && is_ascii_alnum(p_name[i - 1])) {
			continue;
		}
		if (ascii_lower(p_name[i]) != 'r' ||
				ascii_lower(p_name[i + 1]) != 't' ||
				ascii_lower(p_name[i + 2]) != 'x') {
			continue;
		}
		size_t k = i + 3;
		while (k < p_name.size() && (p_name[k] == ' ' || p_name[k] == '\t')) {
			k++;
		}
		size_t after_model = 0;
		bool matched_model = false;
		for (std::string_view model : kModels) {
			if (match_ci_token_at(p_name, k, model, after_model)) {
				matched_model = true;
				break;
			}
		}
		if (!matched_model) {
			continue;
		}
		size_t cur = after_model;
		for (;;) {
			while (cur < p_name.size() && is_workstation_ada_sep(p_name[cur])) {
				cur++;
			}
			size_t ada_end = 0;
			if (match_ci_token_at(p_name, cur, "ada", ada_end)) {
				return true;
			}
			bool matched_mod = false;
			for (std::string_view mod : kModifiers) {
				size_t mod_end = 0;
				if (match_ci_token_at(p_name, cur, mod, mod_end)) {
					cur = mod_end;
					matched_mod = true;
					break;
				}
			}
			if (!matched_mod) {
				break;
			}
		}
	}
	return false;
}

static bool contains_rtx_workstation_ampere(std::string_view p_name) {
	for (size_t i = 0; i + 5 < p_name.size(); i++) {
		if (i > 0 && is_ascii_alnum(p_name[i - 1])) {
			continue;
		}
		if (ascii_lower(p_name[i]) == 'r' &&
				ascii_lower(p_name[i + 1]) == 't' &&
				ascii_lower(p_name[i + 2]) == 'x') {
			size_t k = i + 3;
			while (k < p_name.size() && (p_name[k] == ' ' || p_name[k] == '\t')) {
				k++;
			}
			if (k + 3 < p_name.size() && ascii_lower(p_name[k]) == 'a' &&
					is_ascii_digit(p_name[k + 1]) && is_ascii_digit(p_name[k + 2]) && is_ascii_digit(p_name[k + 3])) {
				size_t end = k + 4;
				if (end < p_name.size() && is_ascii_digit(p_name[end])) {
					end++;
				}
				if (end == p_name.size() || !is_ascii_alnum(p_name[end])) {
					return true;
				}
			}
		}
	}
	return false;
}

static bool contains_gtx_prefix(std::string_view p_name) {
	for (size_t i = 0; i + 2 < p_name.size(); i++) {
		if (i > 0 && is_ascii_alnum(p_name[i - 1])) {
			continue;
		}
		if (ascii_lower(p_name[i]) == 'g' && ascii_lower(p_name[i + 1]) == 't' && ascii_lower(p_name[i + 2]) == 'x') {
			return i + 3 == p_name.size() || !is_ascii_alnum(p_name[i + 3]) || is_ascii_digit(p_name[i + 3]);
		}
	}
	return false;
}

static GpuArchitecture classify_nvidia_name_fallback(std::string_view p_name) {
	if (contains_gtx_prefix(p_name) || contains_mx_or_gt_model(p_name) ||
			contains_token_ci(p_name, "cmp") || contains_token_ci(p_name, "tesla") ||
			contains_token_ci(p_name, "gb200") || contains_token_ci(p_name, "l40") ||
			contains_token_ci(p_name, "l40s") || contains_token_ci(p_name, "l20") ||
			contains_token_ci(p_name, "l4") || contains_token_ci(p_name, "l2")) {
		return GpuArchitecture::NvidiaOlder;
	}
	if (contains_token_ci(p_name, "quadro")) {
		return contains_ci(p_name, "quadro rtx") ? GpuArchitecture::NvidiaTuring : GpuArchitecture::NvidiaOlder;
	}
	if (contains_token_ci(p_name, "titan") && contains_token_ci(p_name, "rtx")) {
		return GpuArchitecture::NvidiaTuring;
	}
	if (contains_rtx_workstation_ampere(p_name)) {
		return GpuArchitecture::NvidiaAmpere;
	}
	if (contains_rtx_workstation_ada(p_name)) {
		return GpuArchitecture::NvidiaAda;
	}
	if (contains_rtx_series(p_name, '5', '0')) {
		return contains_token_ci(p_name, "ada") ? GpuArchitecture::NvidiaAda : GpuArchitecture::NvidiaBlackwell;
	}
	if (contains_rtx_series(p_name, '4', '0')) {
		return GpuArchitecture::NvidiaAda;
	}
	if (contains_rtx_series(p_name, '3', '0')) {
		return GpuArchitecture::NvidiaAmpere;
	}
	if (contains_rtx_series(p_name, '2', '0')) {
		return GpuArchitecture::NvidiaTuring;
	}
	if (contains_token_ci(p_name, "nvidia") || contains_token_ci(p_name, "geforce")) {
		return GpuArchitecture::NvidiaOlder;
	}
	return GpuArchitecture::Unknown;
}

static GpuArchitecture classify_amd_name_fallback(std::string_view p_name) {
	if (contains_prefix_series_4digit(p_name, "rx", '9', '0', false)) {
		return GpuArchitecture::AmdRdna4;
	}
	if (contains_prefix_series_4digit(p_name, "rx", '7', '?', false)) {
		return GpuArchitecture::AmdRdna3;
	}
	if (contains_prefix_series_4digit(p_name, "rx", '6', '?', false)) {
		return GpuArchitecture::AmdRdna2;
	}
	if (contains_token_ci(p_name, "radeon") || contains_token_ci(p_name, "amd")) {
		return GpuArchitecture::AmdOlder;
	}
	return GpuArchitecture::Unknown;
}

static GpuArchitecture classify_intel_name_fallback(std::string_view p_name) {
	if (contains_ci(p_name, "arc ")) {
		return GpuArchitecture::IntelArc;
	}
	if (contains_ci(p_name, "intel")) {
		return GpuArchitecture::IntelOther;
	}
	return GpuArchitecture::Unknown;
}

static GpuArchitecture classify_from_name_fallback(GpuVendor p_vendor_hint, std::string_view p_name) {
	switch (p_vendor_hint) {
		case GpuVendor::Nvidia:
			return classify_nvidia_name_fallback(p_name);
		case GpuVendor::Amd:
			return classify_amd_name_fallback(p_name);
		case GpuVendor::Intel:
			return classify_intel_name_fallback(p_name);
		case GpuVendor::Other:
			return GpuArchitecture::Unknown;
		case GpuVendor::Unknown:
		default: {
			const GpuArchitecture nv = classify_nvidia_name_fallback(p_name);
			if (nv != GpuArchitecture::Unknown) {
				return nv;
			}
			const GpuArchitecture amd = classify_amd_name_fallback(p_name);
			if (amd != GpuArchitecture::Unknown) {
				return amd;
			}
			return classify_intel_name_fallback(p_name);
		}
	}
}

} // namespace

GpuVendor classify_gpu_vendor(uint32_t p_vendor_id) {
	switch (p_vendor_id) {
		case 0:
			return GpuVendor::Unknown;
		case uint32_t(GpuVendor::Nvidia):
			return GpuVendor::Nvidia;
		case uint32_t(GpuVendor::Amd):
			return GpuVendor::Amd;
		case uint32_t(GpuVendor::Intel):
			return GpuVendor::Intel;
		default:
			return GpuVendor::Other;
	}
}

GpuArchitecture classify_gpu_architecture(uint32_t p_vendor_id, uint32_t p_device_id, std::string_view p_device_name, bool *r_used_name_fallback) {
	if (r_used_name_fallback != nullptr) {
		*r_used_name_fallback = false;
	}
	const GpuVendor vendor = classify_gpu_vendor(p_vendor_id);
	if (p_vendor_id == 0 || p_device_id == 0) {
		if (r_used_name_fallback != nullptr) {
			*r_used_name_fallback = !p_device_name.empty();
		}
		return classify_from_name_fallback(vendor, p_device_name);
	}

	switch (vendor) {
		case GpuVendor::Nvidia:
			if (is_nvidia_blackwell_id(p_device_id)) {
				return GpuArchitecture::NvidiaBlackwell;
			}
			if (is_nvidia_ada_id(p_device_id)) {
				return GpuArchitecture::NvidiaAda;
			}
			if (is_nvidia_ampere_id(p_device_id)) {
				return GpuArchitecture::NvidiaAmpere;
			}
			if (is_nvidia_turing_rtx_id(p_device_id)) {
				return GpuArchitecture::NvidiaTuring;
			}
			return GpuArchitecture::NvidiaOlder;
		case GpuVendor::Amd:
			if (is_amd_rdna4_id(p_device_id)) {
				return GpuArchitecture::AmdRdna4;
			}
			if (is_amd_rdna3_id(p_device_id)) {
				return GpuArchitecture::AmdRdna3;
			}
			if (is_amd_rdna2_id(p_device_id)) {
				return GpuArchitecture::AmdRdna2;
			}
			return GpuArchitecture::AmdOlder;
		case GpuVendor::Intel:
			return is_intel_arc_id(p_device_id) ? GpuArchitecture::IntelArc : GpuArchitecture::IntelOther;
		default:
			return GpuArchitecture::Unknown;
	}
}

UpscaleCapabilities evaluate_upscale_capabilities(
		uint32_t p_vendor_id,
		uint32_t p_device_id,
		std::string_view p_device_name,
		const UpscaleRuntimeProbes &p_probes) {
	UpscaleCapabilities caps;
	caps.vendor_id = p_vendor_id;
	caps.device_id = p_device_id;
	caps.architecture = classify_gpu_architecture(p_vendor_id, p_device_id, p_device_name, &caps.used_name_fallback);
	caps.vendor = classify_gpu_vendor(p_vendor_id);
	if (caps.vendor == GpuVendor::Unknown && caps.used_name_fallback) {
		if (caps.architecture >= GpuArchitecture::NvidiaBlackwell && caps.architecture <= GpuArchitecture::NvidiaOlder) {
			caps.vendor = GpuVendor::Nvidia;
		} else if (caps.architecture >= GpuArchitecture::AmdRdna4 && caps.architecture <= GpuArchitecture::AmdOlder) {
			caps.vendor = GpuVendor::Amd;
		} else if (caps.architecture == GpuArchitecture::IntelArc || caps.architecture == GpuArchitecture::IntelOther) {
			caps.vendor = GpuVendor::Intel;
		}
	}

	caps.hw_fsr3_sr = true;
	caps.hw_fsr3_fg = true;

	const bool is_nvidia = caps.vendor == GpuVendor::Nvidia;
	const bool is_amd = caps.vendor == GpuVendor::Amd;
	const bool is_rtx_20_to_50 = is_nvidia &&
			(caps.architecture == GpuArchitecture::NvidiaBlackwell ||
					caps.architecture == GpuArchitecture::NvidiaAda ||
					caps.architecture == GpuArchitecture::NvidiaAmpere ||
					caps.architecture == GpuArchitecture::NvidiaTuring);
	const bool is_rtx_40_or_50 = is_nvidia &&
			(caps.architecture == GpuArchitecture::NvidiaBlackwell ||
					caps.architecture == GpuArchitecture::NvidiaAda);
	const bool is_rtx_50 = is_nvidia && caps.architecture == GpuArchitecture::NvidiaBlackwell;
	const bool is_amd_rdna4 = is_amd && caps.architecture == GpuArchitecture::AmdRdna4;

	caps.hw_dlss_4_5_sr = is_rtx_20_to_50;
	caps.hw_dlss_4_5_rr = is_rtx_20_to_50;
	caps.hw_reflex = is_rtx_20_to_50;
	caps.hw_dlss_fg_2x = is_rtx_40_or_50;
	caps.hw_dlss_mfg_3x_4x = is_rtx_50;
	caps.hw_dlss_5_nr = is_rtx_50;

	caps.hw_fsr4_sr = is_amd_rdna4;
	caps.hw_fsr4_fg = is_amd_rdna4;
	caps.hw_anti_lag_2 = is_amd && p_probes.has_vk_amd_anti_lag;

	const bool sl_ready = p_probes.has_streamline_interposer;
	caps.supports_dlss_4_5_sr = caps.hw_dlss_4_5_sr && sl_ready && p_probes.has_dlss_sr;
	caps.supports_dlss_4_5_rr = caps.hw_dlss_4_5_rr && sl_ready && p_probes.has_dlss_rr;
	caps.supports_reflex = caps.hw_reflex && sl_ready && p_probes.has_reflex;
	caps.supports_dlss_fg_2x = caps.hw_dlss_fg_2x && sl_ready && p_probes.has_dlss_fg && caps.supports_reflex;

	if (caps.supports_dlss_fg_2x) {
		const uint32_t reported_max = std::min(p_probes.sl_dlssg_max_frames_to_generate, 3u);
		const uint32_t hw_cap = caps.hw_dlss_mfg_3x_4x ? 3u : 1u;
		caps.max_dlss_mfg_frames = std::min(reported_max, hw_cap);
		if (caps.max_dlss_mfg_frames == 0) {
			caps.supports_dlss_fg_2x = false;
			caps.supports_dlss_mfg_3x_4x = false;
			caps.dynamic_mfg_supported = false;
		} else {
			caps.supports_dlss_mfg_3x_4x = caps.hw_dlss_mfg_3x_4x && caps.max_dlss_mfg_frames >= 2u;
			caps.dynamic_mfg_supported = caps.hw_dlss_mfg_3x_4x && caps.max_dlss_mfg_frames >= 2u && p_probes.sl_dlssg_dynamic_mfg;
		}
	} else {
		caps.max_dlss_mfg_frames = 0;
		caps.supports_dlss_mfg_3x_4x = false;
		caps.dynamic_mfg_supported = false;
	}

	caps.probe_dlss_nr_supported = caps.hw_dlss_5_nr && sl_ready && p_probes.has_dlss_nr;
	caps.supports_dlss_5_nr = false;

	const bool ffx_ready = p_probes.has_ffx_vk_loader;
	caps.supports_fsr3_sr = caps.hw_fsr3_sr && ffx_ready && p_probes.has_ffx_fsr3_sr;
	caps.supports_fsr3_fg = caps.hw_fsr3_fg && ffx_ready && p_probes.has_ffx_fsr3_fg;
	caps.supports_fsr4_sr = caps.hw_fsr4_sr && ffx_ready && p_probes.has_ffx_fsr4_sr;
	caps.supports_fsr4_fg = caps.hw_fsr4_fg && ffx_ready && p_probes.has_ffx_fsr4_fg;
	caps.supports_anti_lag_2 = caps.hw_anti_lag_2;

	uint32_t max_mult = 1u;
	if (caps.supports_dlss_fg_2x) {
		max_mult = std::max(max_mult, 1u + caps.max_dlss_mfg_frames);
	}
	if (caps.supports_fsr4_fg || caps.supports_fsr3_fg) {
		max_mult = std::max(max_mult, 2u);
	}
	caps.max_frame_gen_multiplier = std::min(max_mult, 4u);

	if (!caps.hw_dlss_4_5_sr) {
		caps.dlss_sr_reason = "Requires an NVIDIA GeForce RTX 20-series or newer GPU.";
	} else if (!sl_ready) {
		caps.dlss_sr_reason = "Streamline interposer runtime (sl.interposer) is not installed.";
	} else if (!p_probes.has_dlss_sr) {
		caps.dlss_sr_reason = "DLSS Super Resolution runtime plugin is missing or unsupported by driver.";
	}

	if (!caps.hw_dlss_4_5_rr) {
		caps.dlss_rr_reason = "Requires an NVIDIA GeForce RTX 20-series or newer GPU.";
	} else if (!sl_ready) {
		caps.dlss_rr_reason = "Streamline interposer runtime (sl.interposer) is not installed.";
	} else if (!p_probes.has_dlss_rr) {
		caps.dlss_rr_reason = "DLSS Ray Reconstruction runtime plugin is missing or unsupported by driver.";
	}

	if (!caps.hw_dlss_fg_2x) {
		caps.dlss_fg_reason = "Requires an NVIDIA GeForce RTX 40-series or newer GPU.";
	} else if (!sl_ready) {
		caps.dlss_fg_reason = "Streamline interposer runtime (sl.interposer) is not installed.";
	} else if (!p_probes.has_dlss_fg) {
		caps.dlss_fg_reason = "DLSS Frame Generation runtime plugin is missing or unsupported by driver.";
	} else if (!caps.supports_reflex) {
		caps.dlss_fg_reason = "DLSS Frame Generation requires NVIDIA Reflex runtime support.";
	} else if (p_probes.sl_dlssg_max_frames_to_generate == 0) {
		caps.dlss_fg_reason = "Driver or Streamline plugin did not report a supported DLSS-G frame limit.";
	}

	if (!caps.hw_dlss_mfg_3x_4x) {
		caps.dlss_mfg_reason = "Multi-Frame Generation (3x/4x) requires an NVIDIA GeForce RTX 50-series (Blackwell) GPU.";
	} else if (!caps.supports_dlss_fg_2x) {
		caps.dlss_mfg_reason = caps.dlss_fg_reason;
	} else if (!caps.supports_dlss_mfg_3x_4x) {
		caps.dlss_mfg_reason = "Driver or Streamline plugin reported max multiplier below 3x.";
	}

	if (!caps.hw_dlss_5_nr) {
		caps.dlss_nr_reason = "DLSS 5 Neural Rendering requires an NVIDIA GeForce RTX 50-series (Blackwell) GPU.";
	} else if (!sl_ready) {
		caps.dlss_nr_reason = "Streamline interposer runtime (sl.interposer) is not installed.";
	} else if (!p_probes.has_dlss_nr) {
		caps.dlss_nr_reason = "DLSS 5 Neural Rendering runtime plugin is not present or unsupported by driver.";
	} else {
		caps.dlss_nr_reason = "DLSS 5 Neural Rendering dispatch pending PR 2.";
	}

	if (!caps.hw_reflex) {
		caps.reflex_reason = "NVIDIA Reflex requires an NVIDIA GeForce RTX 20-series or newer GPU.";
	} else if (!sl_ready) {
		caps.reflex_reason = "Streamline interposer runtime (sl.interposer) is not installed.";
	} else if (!p_probes.has_reflex) {
		caps.reflex_reason = "NVIDIA Reflex runtime plugin is missing or unsupported by driver.";
	}

	if (!ffx_ready) {
		caps.fsr3_sr_reason = "AMD FidelityFX Vulkan runtime library is not installed.";
		caps.fsr3_fg_reason = "AMD FidelityFX Vulkan runtime library is not installed.";
	} else {
		if (!p_probes.has_ffx_fsr3_sr) {
			caps.fsr3_sr_reason = "FSR 3 upscaling provider is not available in the loaded FidelityFX runtime.";
		}
		if (!p_probes.has_ffx_fsr3_fg) {
			caps.fsr3_fg_reason = "FSR 3 Frame Generation provider is not available in the loaded FidelityFX runtime.";
		}
	}

	if (!caps.hw_fsr4_sr) {
		caps.fsr4_sr_reason = "FSR 4 requires an AMD Radeon RX 9000-series (RDNA 4) GPU.";
	} else if (!ffx_ready) {
		caps.fsr4_sr_reason = "AMD FidelityFX Vulkan runtime library is not installed.";
	} else if (!p_probes.has_ffx_fsr4_sr) {
		caps.fsr4_sr_reason = "FSR 4 upscaling provider is not available in the loaded FidelityFX runtime.";
	}

	if (!caps.hw_fsr4_fg) {
		caps.fsr4_fg_reason = "FSR 4 Frame Generation requires an AMD Radeon RX 9000-series (RDNA 4) GPU.";
	} else if (!ffx_ready) {
		caps.fsr4_fg_reason = "AMD FidelityFX Vulkan runtime library is not installed.";
	} else if (!p_probes.has_ffx_fsr4_fg) {
		caps.fsr4_fg_reason = "FSR 4 Frame Generation provider is not available in the loaded FidelityFX runtime.";
	}

	if (!is_amd) {
		caps.anti_lag_2_reason = "AMD Anti-Lag 2 requires an AMD Radeon GPU.";
	} else if (!p_probes.has_vk_amd_anti_lag) {
		caps.anti_lag_2_reason = "Driver does not expose the VK_AMD_anti_lag Vulkan extension.";
	}

	return caps;
}

DlssRrPresetKind resolve_dlss_rr_preset(const UpscaleCapabilities &p_caps, DlssRrPresetKind p_requested) {
	if (!p_caps.hw_dlss_4_5_rr) {
		return DlssRrPresetKind::Default;
	}
	if (p_requested == DlssRrPresetKind::Default) {
		return DlssRrPresetKind::PresetF;
	}
	return p_requested;
}

UpscaleResolvedConfig clamp_request(const UpscaleCapabilities &p_caps, const UpscaleRequest &p_request) {
	UpscaleResolvedConfig out;
	out.quality = p_request.quality;
	out.sharpness = std::clamp(p_request.sharpness, 0.0f, 1.0f);
	out.dlss_rr_preset = DlssRrPresetKind::Default;

	switch (p_request.upscaler) {
		case UpscalerTech::Dlss45:
			if (p_caps.supports_dlss_4_5_sr) {
				out.upscaler = UpscalerTech::Dlss45;
			} else if (p_caps.supports_fsr4_sr) {
				out.upscaler = UpscalerTech::Fsr4;
				out.fallback_applied = true;
				out.fallback_reason = p_caps.dlss_sr_reason;
			} else if (p_caps.supports_fsr3_sr) {
				out.upscaler = UpscalerTech::Fsr3;
				out.fallback_applied = true;
				out.fallback_reason = p_caps.dlss_sr_reason;
			} else {
				out.upscaler = UpscalerTech::None;
				out.fallback_applied = true;
				out.fallback_reason = p_caps.dlss_sr_reason;
			}
			break;
		case UpscalerTech::Fsr4:
			if (p_caps.supports_fsr4_sr) {
				out.upscaler = UpscalerTech::Fsr4;
			} else if (p_caps.supports_fsr3_sr) {
				out.upscaler = UpscalerTech::Fsr3;
				out.fallback_applied = true;
				out.fallback_reason = p_caps.fsr4_sr_reason;
			} else {
				out.upscaler = UpscalerTech::None;
				out.fallback_applied = true;
				out.fallback_reason = p_caps.fsr4_sr_reason;
			}
			break;
		case UpscalerTech::Fsr3:
			if (p_caps.supports_fsr3_sr) {
				out.upscaler = UpscalerTech::Fsr3;
			} else {
				out.upscaler = UpscalerTech::None;
				out.fallback_applied = true;
				out.fallback_reason = p_caps.fsr3_sr_reason;
			}
			break;
		case UpscalerTech::None:
		default:
			out.upscaler = UpscalerTech::None;
			break;
	}

	if (p_request.ray_reconstruction) {
		if (p_caps.supports_dlss_4_5_rr) {
			out.ray_reconstruction = true;
			out.dlss_rr_preset = resolve_dlss_rr_preset(p_caps, DlssRrPresetKind::PresetF);
		} else {
			out.ray_reconstruction = false;
			out.fallback_applied = true;
			if (out.fallback_reason[0] == '\0') {
				out.fallback_reason = p_caps.dlss_rr_reason;
			}
		}
	}

	if (p_request.neural_rendering) {
		if (p_caps.supports_dlss_5_nr) {
			out.neural_rendering = true;
		} else {
			out.neural_rendering = false;
			out.fallback_applied = true;
			if (out.fallback_reason[0] == '\0') {
				out.fallback_reason = p_caps.dlss_nr_reason;
			}
		}
	}

	const uint32_t requested_mult = std::clamp(p_request.frame_gen_multiplier, 1u, 4u);
	switch (p_request.frame_gen) {
		case FrameGenTech::DlssFg:
			if (requested_mult <= 1u) {
				out.frame_gen = FrameGenTech::None;
				out.frame_gen_multiplier = 1u;
				out.frame_gen_dynamic = false;
			} else if (p_caps.supports_dlss_fg_2x) {
				out.frame_gen = FrameGenTech::DlssFg;
				const uint32_t allowed_mult = 1u + p_caps.max_dlss_mfg_frames;
				out.frame_gen_multiplier = std::min(requested_mult, std::min(allowed_mult, 4u));
				out.frame_gen_dynamic = p_request.frame_gen_dynamic && p_caps.dynamic_mfg_supported;
				if (out.frame_gen_multiplier < requested_mult) {
					out.fallback_applied = true;
					if (out.fallback_reason[0] == '\0') {
						out.fallback_reason = (p_caps.dlss_mfg_reason[0] != '\0')
								? p_caps.dlss_mfg_reason
								: "Requested frame generation multiplier exceeded the runtime DLSS-G limit.";
					}
				}
			} else if (p_caps.supports_fsr4_fg) {
				out.frame_gen = FrameGenTech::Fsr4Fg;
				out.frame_gen_multiplier = 2u;
				out.fallback_applied = true;
				if (out.fallback_reason[0] == '\0') {
					out.fallback_reason = p_caps.dlss_fg_reason;
				}
			} else if (p_caps.supports_fsr3_fg) {
				out.frame_gen = FrameGenTech::Fsr3Fg;
				out.frame_gen_multiplier = 2u;
				out.fallback_applied = true;
				if (out.fallback_reason[0] == '\0') {
					out.fallback_reason = p_caps.dlss_fg_reason;
				}
			} else {
				out.frame_gen = FrameGenTech::None;
				out.frame_gen_multiplier = 1u;
				out.fallback_applied = true;
				if (out.fallback_reason[0] == '\0') {
					out.fallback_reason = p_caps.dlss_fg_reason;
				}
			}
			break;
		case FrameGenTech::Fsr4Fg:
			if (requested_mult <= 1u) {
				out.frame_gen = FrameGenTech::None;
				out.frame_gen_multiplier = 1u;
				out.frame_gen_dynamic = false;
			} else if (p_caps.supports_fsr4_fg) {
				out.frame_gen = FrameGenTech::Fsr4Fg;
				out.frame_gen_multiplier = 2u;
			} else if (p_caps.supports_fsr3_fg) {
				out.frame_gen = FrameGenTech::Fsr3Fg;
				out.frame_gen_multiplier = 2u;
				out.fallback_applied = true;
				if (out.fallback_reason[0] == '\0') {
					out.fallback_reason = p_caps.fsr4_fg_reason;
				}
			} else {
				out.frame_gen = FrameGenTech::None;
				out.frame_gen_multiplier = 1u;
				out.fallback_applied = true;
				if (out.fallback_reason[0] == '\0') {
					out.fallback_reason = p_caps.fsr4_fg_reason;
				}
			}
			break;
		case FrameGenTech::Fsr3Fg:
			if (requested_mult <= 1u) {
				out.frame_gen = FrameGenTech::None;
				out.frame_gen_multiplier = 1u;
				out.frame_gen_dynamic = false;
			} else if (p_caps.supports_fsr3_fg) {
				out.frame_gen = FrameGenTech::Fsr3Fg;
				out.frame_gen_multiplier = 2u;
			} else {
				out.frame_gen = FrameGenTech::None;
				out.frame_gen_multiplier = 1u;
				out.fallback_applied = true;
				if (out.fallback_reason[0] == '\0') {
					out.fallback_reason = p_caps.fsr3_fg_reason;
				}
			}
			break;
		case FrameGenTech::None:
		default:
			out.frame_gen = FrameGenTech::None;
			out.frame_gen_multiplier = 1u;
			break;
	}

	if (out.frame_gen == FrameGenTech::DlssFg && p_caps.supports_reflex) {
		out.low_latency = (p_request.low_latency == LowLatencyTech::NvidiaReflexBoost)
				? LowLatencyTech::NvidiaReflexBoost
				: LowLatencyTech::NvidiaReflex;
	} else {
		switch (p_request.low_latency) {
			case LowLatencyTech::NvidiaReflex:
			case LowLatencyTech::NvidiaReflexBoost:
				if (p_caps.supports_reflex) {
					out.low_latency = p_request.low_latency;
				} else if (p_caps.supports_anti_lag_2) {
					out.low_latency = LowLatencyTech::AmdAntiLag2;
					out.fallback_applied = true;
					if (out.fallback_reason[0] == '\0') {
						out.fallback_reason = p_caps.reflex_reason;
					}
				} else {
					out.low_latency = LowLatencyTech::None;
					out.fallback_applied = true;
					if (out.fallback_reason[0] == '\0') {
						out.fallback_reason = p_caps.reflex_reason;
					}
				}
				break;
			case LowLatencyTech::AmdAntiLag2:
				if (p_caps.supports_anti_lag_2) {
					out.low_latency = LowLatencyTech::AmdAntiLag2;
				} else {
					out.low_latency = LowLatencyTech::None;
					out.fallback_applied = true;
					if (out.fallback_reason[0] == '\0') {
						out.fallback_reason = p_caps.anti_lag_2_reason;
					}
				}
				break;
			case LowLatencyTech::None:
			default:
				out.low_latency = LowLatencyTech::None;
				break;
		}
	}

	return out;
}

const char *gpu_vendor_name(GpuVendor p_vendor) {
	switch (p_vendor) {
		case GpuVendor::Nvidia:
			return "NVIDIA";
		case GpuVendor::Amd:
			return "AMD";
		case GpuVendor::Intel:
			return "Intel";
		case GpuVendor::Other:
			return "Other";
		case GpuVendor::Unknown:
		default:
			return "Unknown";
	}
}

const char *gpu_architecture_name(GpuArchitecture p_arch) {
	switch (p_arch) {
		case GpuArchitecture::NvidiaBlackwell:
			return "NVIDIA Blackwell (RTX 50)";
		case GpuArchitecture::NvidiaAda:
			return "NVIDIA Ada Lovelace (RTX 40)";
		case GpuArchitecture::NvidiaAmpere:
			return "NVIDIA Ampere (RTX 30)";
		case GpuArchitecture::NvidiaTuring:
			return "NVIDIA Turing (RTX 20)";
		case GpuArchitecture::NvidiaOlder:
			return "NVIDIA (Pre-RTX / Non-RTX)";
		case GpuArchitecture::AmdRdna4:
			return "AMD RDNA 4 (RX 9000)";
		case GpuArchitecture::AmdRdna3:
			return "AMD RDNA 3 (RX 7000)";
		case GpuArchitecture::AmdRdna2:
			return "AMD RDNA 2 (RX 6000)";
		case GpuArchitecture::AmdOlder:
			return "AMD (Older)";
		case GpuArchitecture::IntelArc:
			return "Intel Arc";
		case GpuArchitecture::IntelOther:
			return "Intel (Non-Arc)";
		case GpuArchitecture::Unknown:
		default:
			return "Unknown";
	}
}

} // namespace GardenUpscaling
