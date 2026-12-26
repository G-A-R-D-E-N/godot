#define VGEO_SHADOW_FLIP_WINDING 1u
#define VGEO_SHADOW_PANCAKE 2u
#define VGEO_SHADOW_COLLECT_STATS 4u

struct ShadowRound {
	VisbufView view;
	vec4 frustum[6];
	vec4 main_camera;
	float pixel_scale;
	float picture_error_px;
	float shadow_error;
	uint flags;
	uint first_batch;
	uint batch_count;
	uint first_cluster;
	uint first_piece;
	uint first_cut_out;
	uint pad0;
	uint pad1;
	uint pad2;
};
