#pragma once

#include "gnmp2_ntc_decode.glsl.gen.h"
#include "gnmp2_ntc_loader.h"

#include "core/io/image.h"
#include "servers/rendering/rendering_device.h"

namespace RendererRD::Gnmp2 {

struct Gnmp2DecodedTextureSet {
	Ref<Image> albedo_alpha;
	Ref<Image> normal_xy;
	Ref<Image> rmos;
	Ref<Image> height;
	uint32_t decoded_width = 0;
	uint32_t decoded_height = 0;
	uint32_t mip_level = 0;
};

class Gnmp2NtcDecoderRD {
	Gnmp2NtcDecodeShaderRD ntc_shader;
	RID ntc_version;
	RID ntc_pipeline;
	bool initialized = false;

	struct NtcPushConstant {
		uint32_t out_w;
		uint32_t out_h;
		uint32_t fine_w;
		uint32_t fine_h;
		uint32_t coarse_w;
		uint32_t coarse_h;
		uint32_t c_micro;
		uint32_t c_fine;
		uint32_t c_coarse;
		uint32_t hidden;
		uint32_t total_weight_f16;
		uint32_t mip_level;
	};

public:
	Gnmp2NtcDecoderRD() = default;
	~Gnmp2NtcDecoderRD();

	bool initialize();
	void shutdown();
	bool is_initialized() const { return initialized; }

	bool decode_to_buffer(
			uint32_t base_width,
			uint32_t base_height,
			uint32_t mip_level,
			uint32_t c_micro,
			uint32_t c_fine,
			uint32_t c_coarse,
			uint32_t hidden,
			uint32_t total_weight_f16,
			RID mlp_weights_buf,
			RID micro_buf,
			RID fine_buf,
			RID coarse_buf,
			RID pbr_out_buf);

	static Gnmp2DecodedTextureSet transcode_pbr_to_bcn_images(
			const uint16_t *pbr_fp16_chw,
			uint32_t width,
			uint32_t height,
			uint32_t mip_level,
			bool compress_bcn = true);
};

} // namespace RendererRD::Gnmp2
