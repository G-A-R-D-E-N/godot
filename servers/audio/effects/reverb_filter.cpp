/**************************************************************************/
/*  reverb_filter.cpp                                                     */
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

#include "reverb_filter.h"

#include "core/os/memory.h"
#include "servers/audio/audio_frame.h"

const float Reverb::comb_tunings[MAX_COMBS] = {
	//freeverb comb tunings
	0.025306122448979593f,
	0.026938775510204082f,
	0.028956916099773241f,
	0.03074829931972789f,
	0.032244897959183672f,
	0.03380952380952381f,
	0.035306122448979592f,
	0.036666666666666667f
};

const float Reverb::allpass_tunings[MAX_ALLPASS] = {
	//freeverb allpass tunings
	0.0051020408163265302f,
	0.007732426303854875f,
	0.01f,
	0.012607709750566893f
};

void Reverb::process(float *p_src, float *p_dst, int p_frames) {
	if (p_frames > INPUT_BUFFER_MAX_SIZE) {
		p_frames = INPUT_BUFFER_MAX_SIZE;
	}

	int predelay_frames = std::rint((params.predelay / 1000.0) * params.mix_rate);
	if (predelay_frames < 10) {
		predelay_frames = 10;
	}
	if (predelay_frames >= echo_buffer_size) {
		predelay_frames = echo_buffer_size - 1;
	}

	int pos = echo_buffer_pos;
	const float predelay_fb = params.predelay_fb;
	float *echo_buf = echo_buffer;
	float *in_buf = input_buffer;
	if (p_frames > 0) {
		memset(p_dst, 0, static_cast<size_t>(p_frames) * sizeof(float));
	}
	for (int i = 0; i < p_frames; i++) {
		if (pos >= echo_buffer_size) {
			pos = 0;
		}

		int read_pos = pos - predelay_frames;
		if (read_pos < 0) {
			read_pos += echo_buffer_size;
		}

		float in = undenormalize(echo_buf[read_pos] * predelay_fb + p_src[i]);

		echo_buf[pos] = in;

		in_buf[i] = in;

		pos++;
	}
	echo_buffer_pos = pos;

	if (params.hpf > 0) {
		float hpaux = std::exp(-Math::TAU * params.hpf * 6000 / params.mix_rate);
		float hp_a1 = (1.0 + hpaux) / 2.0;
		float hp_a2 = -(1.0 + hpaux) / 2.0;
		float hp_b1 = hpaux;
		float h1 = hpf_h1;
		float h2 = hpf_h2;

		for (int i = 0; i < p_frames; i++) {
			float in = in_buf[i];
			float filtered = in * hp_a1 + h1 * hp_a2 + h2 * hp_b1;
			in_buf[i] = filtered;
			h2 = filtered;
			h1 = in;
		}
		hpf_h1 = h1;
		hpf_h2 = h2;
	}

	const double one_minus_spread = 1.0 - params.extra_spread;
	for (int i = 0; i < MAX_COMBS; i++) {
		Comb &c = comb[i];
		if (c.size <= 0 || c.buffer == nullptr) {
			continue;
		}

		int size_limit = c.size - std::rint((float)c.extra_spread_frames * one_minus_spread);
		size_limit = CLAMP(size_limit, 1, c.size);
		int c_pos = (c.pos < 0 || c.pos >= size_limit) ? 0 : c.pos;
		const float feedback = c.feedback;
		const float damp = c.damp;
		const double one_minus_damp = 1.0 - damp;
		float damp_h = c.damp_h;
		float *buf = c.buffer;
		for (int j = 0; j < p_frames; j++) {
			if (c_pos >= size_limit) {
				c_pos = 0;
			}

			float out = undenormalize(buf[c_pos] * feedback);
			out = out * one_minus_damp + damp_h * damp;
			damp_h = out;
			buf[c_pos] = in_buf[j] + out;
			p_dst[j] += out;
			c_pos++;
		}
		c.pos = c_pos;
		c.damp_h = damp_h;
	}

	static const float allpass_feedback = 0.7;
	/* this one works, but the other version is just nicer....
	int ap_size_limit[MAX_ALLPASS];

	for (int i=0;i<MAX_ALLPASS;i++) {
		AllPass &a=allpass[i];
		ap_size_limit[i]=a.size-std::rint((float)a.extra_spread_frames*(1.0-params.extra_spread));
	}

	for (int i=0;i<p_frames;i++) {
		float sample=p_dst[i];
		float aux,in;
		float AllPass*ap;

#define PROCESS_ALLPASS(m_ap) 	\
	ap=&allpass[m_ap];	\
	if (ap->pos>=ap_size_limit[m_ap])	\
		ap->pos=0;	\
	aux=undenormalize(ap->buffer[ap->pos]);	\
	in=sample;	\
	sample=-in+aux;	\
	ap->pos++;


		PROCESS_ALLPASS(0);
		PROCESS_ALLPASS(1);
		PROCESS_ALLPASS(2);
		PROCESS_ALLPASS(3);

		p_dst[i]=sample;
	}
	*/

	for (int i = 0; i < MAX_ALLPASS; i++) {
		AllPass &a = allpass[i];
		if (a.size <= 0 || a.buffer == nullptr) {
			continue;
		}
		int size_limit = a.size - std::rint((float)a.extra_spread_frames * one_minus_spread);
		size_limit = CLAMP(size_limit, 1, a.size);
		int a_pos = (a.pos < 0 || a.pos >= size_limit) ? 0 : a.pos;
		float *buf = a.buffer;

		for (int j = 0; j < p_frames; j++) {
			if (a_pos >= size_limit) {
				a_pos = 0;
			}

			float aux = buf[a_pos];
			float buf_val = undenormalize(allpass_feedback * aux + p_dst[j]);
			buf[a_pos] = buf_val;
			p_dst[j] = aux - allpass_feedback * buf_val;
			a_pos++;
		}
		a.pos = a_pos;
	}

	static const float wet_scale = 0.6;
	const float wet_gain = params.wet * wet_scale;
	const float dry_gain = params.dry;

	for (int i = 0; i < p_frames; i++) {
		p_dst[i] = p_dst[i] * wet_gain + p_src[i] * dry_gain;
	}
}

void Reverb::set_room_size(float p_size) {
	if (!Math::is_finite(p_size)) {
		return;
	}
	params.room_size = CLAMP(p_size, 0.0f, 1.0f);
	update_parameters();
}

void Reverb::set_damp(float p_damp) {
	params.damp = p_damp;
	update_parameters();
}

void Reverb::set_wet(float p_wet) {
	params.wet = p_wet;
}

void Reverb::set_dry(float p_dry) {
	params.dry = p_dry;
}

void Reverb::set_predelay(float p_predelay) {
	params.predelay = p_predelay;
}

void Reverb::set_predelay_feedback(float p_predelay_fb) {
	params.predelay_fb = p_predelay_fb;
}

void Reverb::set_highpass(float p_frq) {
	if (p_frq > 1) {
		p_frq = 1;
	}
	if (p_frq < 0) {
		p_frq = 0;
	}
	params.hpf = p_frq;
}

void Reverb::set_extra_spread(float p_spread) {
	if (!Math::is_finite(p_spread)) {
		return;
	}
	params.extra_spread = CLAMP(p_spread, 0.0f, 1.0f);
}

void Reverb::set_mix_rate(float p_mix_rate) {
	params.mix_rate = p_mix_rate;
	configure_buffers();
}

void Reverb::set_extra_spread_base(float p_sec) {
	params.extra_spread_base = p_sec;
	configure_buffers();
}

void Reverb::configure_buffers() {
	clear_buffers(); //clear if necessary

	const int spread_frames = std::rint(params.extra_spread_base * params.mix_rate);
	for (int i = 0; i < MAX_COMBS; i++) {
		Comb &c = comb[i];

		c.extra_spread_frames = spread_frames;

		int len = std::rint(comb_tunings[i] * params.mix_rate) + c.extra_spread_frames;
		if (len < 5) {
			len = 5; //may this happen?
		}

		c.buffer = memnew_arr(float, len);
		c.pos = 0;
		memset(c.buffer, 0, static_cast<size_t>(len) * sizeof(float));
		c.size = len;
	}

	for (int i = 0; i < MAX_ALLPASS; i++) {
		AllPass &a = allpass[i];

		a.extra_spread_frames = spread_frames;

		int len = std::rint(allpass_tunings[i] * params.mix_rate) + a.extra_spread_frames;
		if (len < 5) {
			len = 5; //may this happen?
		}

		a.buffer = memnew_arr(float, len);
		a.pos = 0;
		memset(a.buffer, 0, static_cast<size_t>(len) * sizeof(float));
		a.size = len;
	}

	echo_buffer_size = (int)(((float)MAX_ECHO_MS / 1000.0) * params.mix_rate + 1.0);
	echo_buffer = memnew_arr(float, echo_buffer_size);
	if (echo_buffer_size > 0) {
		memset(echo_buffer, 0, static_cast<size_t>(echo_buffer_size) * sizeof(float));
	}

	echo_buffer_pos = 0;
}

void Reverb::update_parameters() {
	//more freeverb derived constants
	static const float room_scale = 0.28f;
	static const float room_offset = 0.7f;

	float feedback = room_offset + params.room_size * room_scale;
	if (feedback < room_offset) {
		feedback = room_offset;
	} else if (feedback > (room_offset + room_scale)) {
		feedback = (room_offset + room_scale);
	}

	float auxdmp = params.damp / 2.0 + 0.5;
	auxdmp *= auxdmp;

	const float damp = std::exp(-Math::TAU * auxdmp * 10000 / params.mix_rate);

	for (int i = 0; i < MAX_COMBS; i++) {
		Comb &c = comb[i];
		c.feedback = feedback;
		c.damp = damp;
	}
}

void Reverb::clear_buffers() {
	if (echo_buffer) {
		memdelete_arr(echo_buffer);
	}

	for (int i = 0; i < MAX_COMBS; i++) {
		if (comb[i].buffer) {
			memdelete_arr(comb[i].buffer);
		}

		comb[i].buffer = nullptr;
	}

	for (int i = 0; i < MAX_ALLPASS; i++) {
		if (allpass[i].buffer) {
			memdelete_arr(allpass[i].buffer);
		}

		allpass[i].buffer = nullptr;
	}
}

Reverb::Reverb() {
	params.room_size = 0.8;
	params.damp = 0.5;
	params.dry = 1.0;
	params.wet = 0.0;
	params.mix_rate = 44100;
	params.extra_spread_base = 0;
	params.extra_spread = 1.0;
	params.predelay = 150;
	params.predelay_fb = 0.4;
	params.hpf = 0;

	input_buffer = memnew_arr(float, INPUT_BUFFER_MAX_SIZE);

	configure_buffers();
	update_parameters();
}

Reverb::~Reverb() {
	memdelete_arr(input_buffer);
	clear_buffers();
}
