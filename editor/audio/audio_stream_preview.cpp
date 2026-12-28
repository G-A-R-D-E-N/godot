/**************************************************************************/
/*  audio_stream_preview.cpp                                              */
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

#include "audio_stream_preview.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "servers/audio/audio_server.h"

float AudioStreamPreview::get_length() const {
	return length;
}

float AudioStreamPreview::get_max(float p_time, float p_time_next) const {
	if (length == 0) {
		return 0;
	}

	int max = preview.size() / 2;
	if (max == 0) {
		return 0;
	}

	int time_from = p_time / length * max;
	int time_to = p_time_next / length * max;
	time_from = CLAMP(time_from, 0, max - 1);
	time_to = CLAMP(time_to, 0, max - 1);

	if (time_to <= time_from) {
		time_to = time_from + 1;
	}

	const uint8_t *preview_ptr = preview.ptr();
	uint8_t vmax = preview_ptr[time_from * 2 + 1];

	for (int i = time_from + 1; i < time_to; i++) {
		uint8_t v = preview_ptr[i * 2 + 1];
		if (v > vmax) {
			vmax = v;
		}
	}

	return (vmax / 255.0) * 2.0 - 1.0;
}

float AudioStreamPreview::get_min(float p_time, float p_time_next) const {
	if (length == 0) {
		return 0;
	}

	int max = preview.size() / 2;
	if (max == 0) {
		return 0;
	}

	int time_from = p_time / length * max;
	int time_to = p_time_next / length * max;
	time_from = CLAMP(time_from, 0, max - 1);
	time_to = CLAMP(time_to, 0, max - 1);

	if (time_to <= time_from) {
		time_to = time_from + 1;
	}

	const uint8_t *preview_ptr = preview.ptr();
	uint8_t vmin = preview_ptr[time_from * 2];

	for (int i = time_from + 1; i < time_to; i++) {
		uint8_t v = preview_ptr[i * 2];
		if (v < vmin) {
			vmin = v;
		}
	}

	return (vmin / 255.0) * 2.0 - 1.0;
}

AudioStreamPreview::AudioStreamPreview() {
	length = 0;
}

////

void AudioStreamPreviewGenerator::_update_emit(ObjectID p_id) {
	emit_signal(SNAME("preview_updated"), p_id);
}

void AudioStreamPreviewGenerator::_preview_thread(void *p_preview) {
	Thread::set_name("AudioStreamPreviewGenerator");

	Preview *preview = static_cast<Preview *>(p_preview);

	float muxbuff_chunk_s = 0.25;
	const float mix_rate = AudioServer::get_singleton()->get_mix_rate();

	int mixbuff_chunk_frames = mix_rate * muxbuff_chunk_s;

	LocalVector<AudioFrame> mix_chunk;
	mix_chunk.resize(mixbuff_chunk_frames);
	AudioFrame *mix_ptr = mix_chunk.ptr();

	int frames_total = mix_rate * preview->preview->length;
	int frames_todo = frames_total;

	const uint64_t update_interval_usec = 16000; // Roughly 60 Hz.
	uint64_t time_accum_usec = 0;
	OS *os = OS::get_singleton();
	uint64_t last_time_usec = os->get_ticks_usec();

	uint8_t *preview_w = preview->preview->preview.ptr();
	const uint64_t preview_samples = preview->preview->preview.size() / 2;

	preview->playback->start();

	while (frames_todo) {
		int ofs_write = uint64_t(frames_total - frames_todo) * preview_samples / uint64_t(frames_total);
		int to_read = MIN(frames_todo, mixbuff_chunk_frames);
		int to_write = uint64_t(to_read) * preview_samples / uint64_t(frames_total);
		to_write = MIN(to_write, int(preview_samples) - ofs_write);

		preview->playback->mix(mix_ptr, 1.0, to_read);

		for (int i = 0; i < to_write; i++) {
			float max = -1000;
			float min = 1000;
			int from = uint64_t(i) * to_read / to_write;
			int to = (uint64_t(i) + 1) * to_read / to_write;
			to = MIN(to, to_read);
			from = MIN(from, to_read - 1);
			if (to == from) {
				to = from + 1;
			}

			for (int j = from; j < to; j++) {
				const AudioFrame &frame = mix_ptr[j];
				max = MAX(max, frame.left);
				max = MAX(max, frame.right);

				min = MIN(min, frame.left);
				min = MIN(min, frame.right);
			}

			uint8_t pfrom = CLAMP((min * 0.5 + 0.5) * 255, 0, 255);
			uint8_t pto = CLAMP((max * 0.5 + 0.5) * 255, 0, 255);

			preview_w[(ofs_write + i) * 2 + 0] = pfrom;
			preview_w[(ofs_write + i) * 2 + 1] = pto;
		}

		frames_todo -= to_read;

		uint64_t new_time_usec = os->get_ticks_usec();
		time_accum_usec += new_time_usec - last_time_usec;
		last_time_usec = new_time_usec;
		if (time_accum_usec >= update_interval_usec) {
			time_accum_usec = 0;
			callable_mp(singleton, &AudioStreamPreviewGenerator::_update_emit).call_deferred(preview->id);
		}
	}

	callable_mp(singleton, &AudioStreamPreviewGenerator::_update_emit).call_deferred(preview->id);

	preview->preview->version++;

	preview->playback->stop();

	preview->generating.clear();
}

Ref<AudioStreamPreview> AudioStreamPreviewGenerator::generate_preview(const Ref<AudioStream> &p_stream) {
	ERR_FAIL_COND_V(p_stream.is_null(), Ref<AudioStreamPreview>());

	const ObjectID id = p_stream->get_instance_id();
	if (Preview *existing = previews.getptr(id)) {
		return existing->preview;
	}

	//no preview exists

	Preview *preview = &previews.insert(id, Preview())->value;
	preview->base_stream = p_stream;
	preview->playback = preview->base_stream->instantiate_playback();
	preview->generating.set();
	preview->id = id;

	float len_s = preview->base_stream->get_length();
	if (len_s == 0) {
		len_s = 60 * 5; //five minutes
	}

	int frames = AudioServer::get_singleton()->get_mix_rate() * len_s;
	int pw = frames / 20;
	const int preview_bytes = pw * 2;

	preview->preview.instantiate();
	preview->preview->preview.resize(preview_bytes);
	if (preview_bytes > 0) {
		memset(preview->preview->preview.ptr(), 127, preview_bytes);
	}
	preview->preview->length = len_s;

	if (preview->playback.is_valid()) {
		preview->task_id = WorkerThreadPool::get_singleton()->add_native_task(&AudioStreamPreviewGenerator::_preview_thread, preview, true, "AudioStreamPreviewGenerator");
	}

	return preview->preview;
}

void AudioStreamPreviewGenerator::_bind_methods() {
	ClassDB::bind_method(D_METHOD("generate_preview", "stream"), &AudioStreamPreviewGenerator::generate_preview);

	ADD_SIGNAL(MethodInfo("preview_updated", PropertyInfo(Variant::INT, "obj_id")));
}

AudioStreamPreviewGenerator *AudioStreamPreviewGenerator::singleton = nullptr;

void AudioStreamPreviewGenerator::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_PROCESS: {
			LocalVector<ObjectID> to_erase;
			WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
			for (KeyValue<ObjectID, Preview> &E : previews) {
				if (!E.value.generating.is_set()) {
					if (E.value.task_id != WorkerThreadPool::INVALID_TASK_ID) {
						if (wtp->is_task_completed(E.value.task_id)) {
							wtp->wait_for_task_completion(E.value.task_id);
							E.value.task_id = WorkerThreadPool::INVALID_TASK_ID;
						}
					} else if (!ObjectDB::get_instance(E.key)) { //no longer in use, get rid of preview
						to_erase.push_back(E.key);
					}
				}
			}

			for (const ObjectID &id : to_erase) {
				previews.erase(id);
			}
		} break;
	}
}

AudioStreamPreviewGenerator::AudioStreamPreviewGenerator() {
	singleton = this;
	set_process(true);
}

AudioStreamPreviewGenerator::~AudioStreamPreviewGenerator() {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	for (KeyValue<ObjectID, Preview> &E : previews) {
		if (E.value.task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(E.value.task_id);
		}
	}
	previews.clear();
}
