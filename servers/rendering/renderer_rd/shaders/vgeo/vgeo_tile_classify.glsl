#[compute]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif
#extension GL_KHR_shader_subgroup_basic : enable
#extension GL_KHR_shader_subgroup_arithmetic : enable

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef USE_HW_ROP
layout(r32ui, set = 0, binding = 0) uniform readonly uimage2D visbuf_payload_u32;
#elif defined(USE_INT64_ATOMIC)
layout(r64ui, set = 0, binding = 0) uniform readonly u64image2D visbuf_u64;
#else
layout(r32ui, set = 0, binding = 0) uniform readonly uimage2D visbuf_depth_u32;
layout(r32ui, set = 0, binding = 1) uniform readonly uimage2D visbuf_payload_u32;
#endif

layout(set = 0, binding = 2, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 3, std430) readonly buffer MeshletDescBuffer {
	MeshletDesc meshlets[];
} meshlet_descs;

layout(set = 0, binding = 4, std430) writeonly buffer TileMaterialMaskBuffer {
	uvec2 masks[];
} tile_masks;

layout(set = 0, binding = 5, std430) writeonly buffer MaterialTileListBuffer {
	uint packed_tiles[];
} material_tile_list;

layout(set = 0, binding = 6, std430) buffer MaterialDispatchIndirectBuffer {
	SwDispatchIndirectCmd cmds[VGEO_VISBUF_MAX_MAT_BUCKETS];
} material_dispatch;

layout(push_constant, std430) uniform Params {
	ivec2 viewport_size;
	uvec2 tile_grid_size;
	uint max_tiles_per_bucket;
	uint visible_cluster_count;
	uint pad0;
	uint pad1;
} params;

shared uint s_mask_lo;
shared uint s_mask_hi;

bool fetch_vis_payload(ivec2 p_pixel, out uint r_payload) {
#ifdef USE_HW_ROP
	uint raw = imageLoad(visbuf_payload_u32, p_pixel).r;
	if (raw == 0u) {
		r_payload = 0u;
		return false;
	}
	r_payload = raw - 1u;
	return true;
#elif defined(USE_INT64_ATOMIC)
	uint64_t packed = imageLoad(visbuf_u64, p_pixel).r;
	if (packed == 0ul) {
		r_payload = 0u;
		return false;
	}
	r_payload = vgeo_unpack_vis64_payload(packed);
	return true;
#else
	uint depth_bits = imageLoad(visbuf_depth_u32, p_pixel).r;
	if (depth_bits == 0u) {
		r_payload = 0u;
		return false;
	}
	r_payload = imageLoad(visbuf_payload_u32, p_pixel).r;
	return true;
#endif
}

void emit_bucket_tiles(uint p_mask, uint p_bucket_base, uint p_packed_tile) {
	uint bits = p_mask;
	while (bits != 0u) {
		int bit = findLSB(bits);
		bits &= (bits - 1u);
		uint bucket = p_bucket_base + uint(bit);
		uint dst = atomicAdd(material_dispatch.cmds[bucket].x, 1u);
		if (dst < params.max_tiles_per_bucket) {
			material_tile_list.packed_tiles[bucket * params.max_tiles_per_bucket + dst] = p_packed_tile;
		}
	}
}

void main() {
	if (gl_LocalInvocationIndex == 0u) {
		s_mask_lo = 0u;
		s_mask_hi = 0u;
	}
	memoryBarrierShared();
	barrier();

	uint local_lo = 0u;
	uint local_hi = 0u;
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (all(lessThan(pixel, params.viewport_size))) {
		uint payload = 0u;
		if (fetch_vis_payload(pixel, payload)) {
			uint cluster_slot = vgeo_unpack_cluster_id(payload);
			if (cluster_slot < params.visible_cluster_count) {
				VisbufClusterRef cref = visible_clusters.clusters[cluster_slot];
				uint mat_bucket = (cref.material_id != 0xFFFFFFFFu) ? 0u : (meshlet_descs.meshlets[cref.meshlet_index].material_id & 63u);
				if (mat_bucket < 32u) {
					local_lo = 1u << mat_bucket;
				} else {
					local_hi = 1u << (mat_bucket - 32u);
				}
			}
		}
	}
#if defined(GL_KHR_shader_subgroup_basic) && defined(GL_KHR_shader_subgroup_arithmetic)
	uint sg_lo = subgroupOr(local_lo);
	uint sg_hi = subgroupOr(local_hi);
	if (subgroupElect()) {
		if (sg_lo != 0u) {
			atomicOr(s_mask_lo, sg_lo);
		}
		if (sg_hi != 0u) {
			atomicOr(s_mask_hi, sg_hi);
		}
	}
#else
	if (local_lo != 0u) {
		atomicOr(s_mask_lo, local_lo);
	}
	if (local_hi != 0u) {
		atomicOr(s_mask_hi, local_hi);
	}
#endif
	memoryBarrierShared();
	barrier();

	if (gl_LocalInvocationIndex == 0u) {
		uvec2 tile_coord = gl_WorkGroupID.xy;
		uint tile_idx = tile_coord.y * params.tile_grid_size.x + tile_coord.x;
		tile_masks.masks[tile_idx] = uvec2(s_mask_lo, s_mask_hi);

		uint packed_tile = ((tile_coord.y & 0xFFFFu) << 16u) | (tile_coord.x & 0xFFFFu);
		emit_bucket_tiles(s_mask_lo, 0u, packed_tile);
		emit_bucket_tiles(s_mask_hi, 32u, packed_tile);
	}
}
