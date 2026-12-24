/**************************************************************************/
/*  rendering_device_encoded_draws.cpp                                    */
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

#include "core/os/os.h"
#include "core/templates/prefetch.h"
#include "servers/rendering/rendering_device.h"

#include <thread>

bool RenderingDevice::can_encode_fast_draws() const {
#ifdef DEBUG_ENABLED
	return false;
#else
	return driver_honors_pipeline_barriers && descriptor_set_batching && driver_shader_change_invalidation == RDD::SHADER_CHANGE_INVALIDATION_INCOMPATIBLE_SETS_PLUS_CASCADE;
#endif
}

void RenderingDevice::_wait_for_draw_resource_readers() {
	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	uint32_t spins = 0;
	while (draw_resource_readers.load(std::memory_order_seq_cst) != 0) {
		if (++spins > 256) {
			std::this_thread::yield();
		}
	}
	const uint32_t waited = uint32_t(MIN(OS::get_singleton()->get_ticks_usec() - start, uint64_t(UINT32_MAX)));
	draw_resource_waits.fetch_add(1, std::memory_order_relaxed);
	uint32_t longest = draw_resource_longest_wait_usec.load(std::memory_order_relaxed);
	while (longest < waited && !draw_resource_longest_wait_usec.compare_exchange_weak(longest, waited, std::memory_order_relaxed)) {
	}
}

void RenderingDevice::take_encoding_waits(uint32_t &r_waits, uint32_t &r_longest_usec) {
	r_waits = draw_resource_waits.exchange(0, std::memory_order_relaxed);
	r_longest_usec = draw_resource_longest_wait_usec.exchange(0, std::memory_order_relaxed);
}

bool RenderingDevice::encode_fast_draws_begin(FastDrawEncoding &r_encoding, bool p_without_material_set) {
	r_encoding.resource_changes = 0;
	r_encoding.without_material_set = p_without_material_set;
	r_encoding.bound_sets.clear();
	r_encoding.runs.clear();
	r_encoding.draws.clear();
	draw_resource_readers.fetch_add(1, std::memory_order_seq_cst);
	if (unlikely(draw_resource_writers.load(std::memory_order_seq_cst) != 0)) {
		encode_fast_draws_end();
		return false;
	}
	r_encoding.resource_changes = draw_resource_changes.load(std::memory_order_acquire);
	return true;
}

void RenderingDevice::encode_fast_draws_end() {
	draw_resource_readers.fetch_sub(1, std::memory_order_release);
}

bool RenderingDevice::encode_fast_draws(const FastDrawItem *p_items, uint32_t p_from, uint32_t p_to, uint32_t p_xforms_set_index, uint32_t p_material_set_index, uint32_t p_push_size, FastDrawEncoding &r_encoding) {
	static constexpr uint32_t AHEAD = 8;
	const uint32_t set_index[2] = { p_xforms_set_index, p_material_set_index };
	const uint32_t last_needed_set = r_encoding.without_material_set ? p_xforms_set_index : MAX(p_xforms_set_index, p_material_set_index);
	const auto expected_format = [&set_index](const RenderPipeline *p_pipeline, uint32_t p_set) -> uint32_t {
		return set_index[p_set] < uint32_t(p_pipeline->set_formats.size()) ? p_pipeline->set_formats[set_index[p_set]] : 0u;
	};
	struct BoundSet {
		RID rid;
		UniformSet *set = nullptr;
		bool bound = false;
	};

	uint32_t at = p_from;
	while (at < p_to) {
		const FastDrawItem &first = p_items[at];
		FastDrawRun run;
		run.first = at;
		run.count = 1;
		run.data_from = RDG::encoded_size(r_encoding.draws);
		run.data_to = run.data_from;

		const RenderPipeline *pipeline = render_pipeline_owner.get_or_null(first.pipeline);
		const VertexArray *vertex_array = vertex_array_owner.get_or_null(first.vertex_array);
		const IndexArray *index_array = first.use_indices ? index_array_owner.get_or_null(first.index_array) : nullptr;
		BoundSet sets[2];
		if (pipeline && vertex_array && index_array && p_push_size > 0 && uint32_t(pipeline->set_formats.size()) > last_needed_set) {
			const RID first_sets[2] = { first.xforms_uniform_set, first.material_uniform_set };
			for (uint32_t k = 0; k < 2; k++) {
				sets[k].set = first_sets[k].is_valid() ? uniform_set_owner.get_or_null(first_sets[k]) : nullptr;
				sets[k].rid = sets[k].set ? first_sets[k] : RID();
				sets[k].bound = expected_format(pipeline, k) != 0 && !(sets[k].set && sets[k].set->waits_for_bind);
			}
			for (uint32_t i = at + 1; i < p_to; i++) {
				if (unlikely(draw_resource_writers.load(std::memory_order_relaxed) != 0)) {
					r_encoding.resource_changes = 0;
					return false;
				}
				const FastDrawItem &item = p_items[i];
				const FastDrawItem &before = p_items[i - 1];
				if (i + AHEAD < p_to) {
					const FastDrawItem &next = p_items[i + AHEAD];
					prefetch_read(vertex_array_owner.get_address_unchecked(next.vertex_array), sizeof(VertexArray));
					prefetch_read(index_array_owner.get_address_unchecked(next.index_array), sizeof(IndexArray));
					prefetch_read(uniform_set_owner.get_address_unchecked(next.xforms_uniform_set), sizeof(UniformSet));
					prefetch_read(uniform_set_owner.get_address_unchecked(next.material_uniform_set), sizeof(UniformSet));
				}
				if (!item.use_indices || item.pipeline.is_null()) {
					break;
				}

				const VertexArray *next_vertex_array = vertex_array;
				if (item.vertex_array != before.vertex_array) {
					next_vertex_array = vertex_array_owner.get_or_null(item.vertex_array);
					if (!next_vertex_array || next_vertex_array->transfer_pending || next_vertex_array->has_dynamic_buffers) {
						break;
					}
				}
				const IndexArray *next_index_array = index_array;
				if (item.index_array != before.index_array) {
					next_index_array = index_array_owner.get_or_null(item.index_array);
					if (!next_index_array || next_index_array->transfer_worker_index != -1) {
						break;
					}
				}

				BoundSet next_sets[2] = { sets[0], sets[1] };
				const RenderPipeline *next_pipeline = pipeline;
				uint32_t dirty = 0;
				if (item.pipeline != before.pipeline) {
					next_pipeline = render_pipeline_owner.get_or_null(item.pipeline);
					if (!next_pipeline) {
						break;
					}
					if (next_pipeline->shader != pipeline->shader) {
						const uint32_t format_count = pipeline->set_formats.size();
						if (next_pipeline->push_constant_size != pipeline->push_constant_size || uint32_t(next_pipeline->set_formats.size()) != format_count) {
							break;
						}
						const uint32_t *formats = pipeline->set_formats.ptr();
						const uint32_t *next_formats = next_pipeline->set_formats.ptr();
						uint32_t changed = 0;
						while (changed < format_count && formats[changed] == next_formats[changed]) {
							changed++;
						}
						bool other_sets = false;
						for (uint32_t f = changed; f < format_count; f++) {
							other_sets = other_sets || (f != set_index[0] && f != set_index[1] && (formats[f] != 0 || next_formats[f] != 0));
						}
						if (other_sets) {
							break;
						}
						for (uint32_t k = 0; k < 2; k++) {
							if (set_index[k] >= changed) {
								next_sets[k].bound = false;
								dirty |= expected_format(next_pipeline, k) != 0 ? (1u << k) : 0u;
							}
						}
					}
				}

				const RID wanted[2] = { item.xforms_uniform_set, item.material_uniform_set };
				uint32_t bind = 0;
				bool usable = true;
				for (uint32_t k = 0; k < 2 && usable; k++) {
					BoundSet &next = next_sets[k];
					if (wanted[k].is_valid() && next.rid.is_null()) {
						usable = false;
						break;
					}
					if (wanted[k].is_valid() && (wanted[k] != next.rid || !next.bound)) {
						if (wanted[k] != next.rid) {
							next.set = uniform_set_owner.get_or_null(wanted[k]);
							next.rid = wanted[k];
						}
						next.bound = false;
						dirty |= 1u << k;
						usable = next.set != nullptr;
					}
					if (usable && (dirty & (1u << k)) && expected_format(next_pipeline, k) != 0) {
						usable = next.set != nullptr && !next.set->waits_for_bind && !next.set->has_dynamic_buffers && next.set->shared_textures_to_update.is_empty() && next.set->pending_clear_textures.is_empty();
						next.bound = true;
						bind |= 1u << k;
					}
				}
				if (!usable) {
					break;
				}

				if (next_vertex_array != vertex_array) {
					RDG::encode_bind_vertex_buffers(r_encoding.draws, next_vertex_array->buffers, next_vertex_array->offsets);
					for (int t = 0; t < next_vertex_array->draw_trackers.size(); t++) {
						RDG::encode_usage(r_encoding.draws, next_vertex_array->draw_trackers[t], RDG::RESOURCE_USAGE_VERTEX_BUFFER_READ);
					}
				}
				if (next_index_array != index_array) {
					RDG::encode_bind_index_buffer(r_encoding.draws, next_index_array->driver_id, next_index_array->format, next_index_array->offset * (next_index_array->format == INDEX_BUFFER_FORMAT_UINT16 ? sizeof(uint16_t) : sizeof(uint32_t)));
					if (next_index_array->draw_tracker) {
						RDG::encode_usage(r_encoding.draws, next_index_array->draw_tracker, RDG::RESOURCE_USAGE_INDEX_BUFFER_READ);
					}
				}
				if (item.pipeline != before.pipeline) {
					RDG::encode_bind_pipeline(r_encoding.draws, next_pipeline->driver_id, next_pipeline->stage_bits);
				}
				for (uint32_t k = 0; k < 2; k++) {
					if (bind & (1u << k)) {
						UniformSet *set = next_sets[k].set;
						r_encoding.bound_sets.push_back(set);
						for (int t = 0; t < set->draw_trackers.size(); t++) {
							RDG::encode_usage(r_encoding.draws, set->draw_trackers[t], set->draw_trackers_usage[t]);
						}
						RDG::encode_bind_uniform_set(r_encoding.draws, next_pipeline->shader_driver_id, set->driver_id, set_index[k]);
					}
				}
				RDG::encode_push_and_draw_indexed(r_encoding.draws, next_pipeline->shader_driver_id, item.push_data, p_push_size, next_index_array->indices, item.instance_count);

				vertex_array = next_vertex_array;
				index_array = next_index_array;
				pipeline = next_pipeline;
				sets[0] = next_sets[0];
				sets[1] = next_sets[1];
				run.count++;
			}
			run.data_to = RDG::encoded_size(r_encoding.draws);
			run.index_count = index_array->indices;
			run.vertex_count = vertex_array->vertex_count;
			run.xforms_uniform_set = sets[0].rid;
			run.material_uniform_set = sets[1].rid;
		}
		at = run.first + run.count;

		FastDrawRun *last = r_encoding.runs.is_empty() ? nullptr : &r_encoding.runs[r_encoding.runs.size() - 1];
		if (run.count == 1 && last && last->data_from == last->data_to && last->first + last->count == run.first) {
			last->count++;
		} else {
			if (run.count == 1) {
				run.data_to = run.data_from;
			}
			r_encoding.runs.push_back(run);
		}
	}
	return true;
}

bool RenderingDevice::draw_list_use_encoding(const FastDrawEncoding &p_encoding, bool p_check_only) {
	if (p_encoding.resource_changes != draw_resource_changes.load(std::memory_order_relaxed)) {
		return false;
	}
	if (!p_check_only) {
		if (frames_drawn % (RECENTLY_BOUND_FRAMES / 2) == 0) {
			for (UniformSet *set : p_encoding.bound_sets) {
				set->last_bound_frame = frames_drawn;
			}
		}
		draw_graph.add_draw_list_encoded_usages(p_encoding.draws);
	}
	return true;
}

void RenderingDevice::_set_fast_run_state(const FastDrawItem &p_last, const FastDrawRun &p_run, uint32_t p_xforms_set_index, uint32_t p_material_set_index) {
	DrawList::State &state = draw_list.state;
	state.vertex_array = p_last.vertex_array;
	state.index_array = p_last.index_array;
	draw_list.validation.vertex_array_size = p_run.vertex_count;
	draw_list.validation.index_array_count = p_run.index_count;
	if (p_last.pipeline != state.pipeline) {
		const RenderPipeline *pipeline = render_pipeline_owner.get_or_null(p_last.pipeline);
		ERR_FAIL_NULL(pipeline);
		state.pipeline = p_last.pipeline;
		if (state.pipeline_shader != pipeline->shader) {
			const uint32_t format_count = pipeline->set_formats.size();
			for (uint32_t i = 0; i < format_count; i++) {
				state.sets[i].pipeline_expected_format = pipeline->set_formats[i];
			}
			state.pipeline_shader = pipeline->shader;
			state.pipeline_shader_driver_id = pipeline->shader_driver_id;
			state.pipeline_shader_layout_hash = pipeline->shader_layout_hash;
		}
	}
	const RenderPipeline *run_pipeline = render_pipeline_owner.get_or_null(state.pipeline);
	const uint32_t used_sets = run_pipeline ? uint32_t(run_pipeline->set_formats.size()) : 0u;
	const uint32_t set_index[2] = { p_xforms_set_index, p_material_set_index };
	const RID set_rids[2] = { p_run.xforms_uniform_set, p_run.material_uniform_set };
	for (uint32_t k = 0; k < 2; k++) {
		ListSetState &set_state = state.sets[set_index[k]];
		if (set_rids[k].is_valid() && set_rids[k] != set_state.uniform_set) {
			UniformSet *uniform_set = uniform_set_owner.get_or_null(set_rids[k]);
			ERR_CONTINUE(uniform_set == nullptr);
			set_state.uniform_set_driver_id = uniform_set->driver_id;
			set_state.uniform_set_format = uniform_set->format;
			set_state.uniform_set = set_rids[k];
			set_state.uniform_set_ptr = uniform_set;
		}
		set_state.bound = set_index[k] < used_sets && set_state.pipeline_expected_format != 0;
	}
}

uint32_t RenderingDevice::draw_list_submit_fast_run(DrawListID p_list, const FastDrawItem *p_items, const FastDrawEncoding &p_encoding, uint32_t p_run, uint32_t p_xforms_set_index, uint32_t p_material_set_index, uint32_t p_push_size) {
	const FastDrawRun &run = p_encoding.runs[p_run];
	const FastDrawItem *items = p_items + run.first;
	if (run.data_from == run.data_to) {
		draw_list_submit_fast_batch(p_list, items, run.count, p_xforms_set_index, p_material_set_index, p_push_size);
		return 0;
	}
	draw_list_submit_fast_batch(p_list, items, 1, p_xforms_set_index, p_material_set_index, p_push_size);
	const DrawList::State &state = draw_list.state;
	if (unlikely(state.vertex_array != items[0].vertex_array || state.index_array != items[0].index_array || state.pipeline != items[0].pipeline)) {
		draw_list_submit_fast_batch(p_list, items + 1, run.count - 1, p_xforms_set_index, p_material_set_index, p_push_size);
		return 0;
	}
	draw_graph.add_draw_list_encoded(p_encoding.draws, run.data_from, run.data_to);
	_set_fast_run_state(items[run.count - 1], run, p_xforms_set_index, p_material_set_index);
	return run.count - 1;
}

uint32_t RenderingDevice::draw_list_check_fast_run(DrawListID p_list, const FastDrawItem *p_items, const FastDrawEncoding &p_encoding, uint32_t p_run, uint32_t p_xforms_set_index, uint32_t p_material_set_index, uint32_t p_push_size) {
	const FastDrawRun &run = p_encoding.runs[p_run];
	const FastDrawItem *items = p_items + run.first;
	if (run.data_from == run.data_to) {
		draw_list_submit_fast_batch(p_list, items, run.count, p_xforms_set_index, p_material_set_index, p_push_size);
		return 0;
	}
	draw_list_submit_fast_batch(p_list, items, 1, p_xforms_set_index, p_material_set_index, p_push_size);
	const DrawList::State base = draw_list.state;
	const RDG::EncodedCheck check = draw_graph.begin_encoded_check(run.count * 400u);
	draw_list_submit_fast_batch(p_list, items + 1, run.count - 1, p_xforms_set_index, p_material_set_index, p_push_size);
	uint32_t wrong = draw_graph.end_encoded_check(p_encoding.draws, run.data_from, run.data_to, check);

	const DrawList::State expected = draw_list.state;
	const uint32_t expected_vertex_count = draw_list.validation.vertex_array_size;
	const uint32_t expected_index_count = draw_list.validation.index_array_count;
	draw_list.state = base;
	_set_fast_run_state(items[run.count - 1], run, p_xforms_set_index, p_material_set_index);
	const DrawList::State &state = draw_list.state;
	wrong += state.pipeline != expected.pipeline || state.pipeline_shader != expected.pipeline_shader || state.pipeline_shader_driver_id != expected.pipeline_shader_driver_id || state.pipeline_shader_layout_hash != expected.pipeline_shader_layout_hash || state.pipeline_push_constant_size != expected.pipeline_push_constant_size;
	wrong += state.vertex_array != expected.vertex_array || state.index_array != expected.index_array || draw_list.validation.vertex_array_size != expected_vertex_count || draw_list.validation.index_array_count != expected_index_count;
	wrong += state.set_count != expected.set_count || state.dirty_sets_mask != expected.dirty_sets_mask;
	for (uint32_t i = 0; i < MAX(expected.set_count, p_material_set_index + 1u); i++) {
		const ListSetState &a = state.sets[i];
		const ListSetState &b = expected.sets[i];
		wrong += a.bound != b.bound && i >= expected.set_count;
		wrong += a.pipeline_expected_format != b.pipeline_expected_format || (b.pipeline_expected_format != 0 && (a.bound != b.bound || a.uniform_set != b.uniform_set || a.uniform_set_driver_id != b.uniform_set_driver_id || a.uniform_set_format != b.uniform_set_format || a.uniform_set_ptr != b.uniform_set_ptr));
	}
	draw_list.state = expected;
	return wrong;
}

uint32_t RenderingDevice::draw_list_check_encoding(const FastDrawEncoding &p_encoding) const {
	return draw_graph.check_encoded_usages(p_encoding.draws);
}
