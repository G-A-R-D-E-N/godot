# Pure-C++ Wave 4 (cells + startworld + worldspace + HLOD) baker sources and smoke test.
# Included from GardenCore/baker_standalone/CMakeLists.txt after GARDEN_BAKER_SOURCES is initialized.

set(_GARDEN_WORLD_SOURCES
	"${REPO_ROOT}/GardenCore/baker/baker_air_pockets.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_air_pockets_core.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_air_pockets_fit.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_air_pockets_placed.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_air_pockets_voxel.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_ao_occlusion.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_far_shadow_raster.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_ground_occlusion.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_ground_occlusion_bvh.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_vertex_occlusion.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_land_repair.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_exterior_occluder.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_ao_self.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_ao_self_bvh.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_ao_self_transfer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_atlas_rebake.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_atlas_rebake_overlay.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_atlas_rebake_raster.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_layer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_layers_pack.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_mega_chunks.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_mega_chunks_dag.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_mega_chunks_math.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_mips.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hlod_mips_post.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_impostor_push_pull.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_impostor_trace.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_proxy_bake.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_proxy_bvh.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_proxy_input.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_proxy_surface.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_lod_select.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_placed_transform.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_placement_dedupe.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_room_portal.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_room_portal_bvh.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_terrain_cell.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_terrain_lod_colour.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_terrain_lod_noise.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_terrain_lod_pages.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_terrain_lod_ring.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_terrain_lod_textures.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_worldspace_tscn.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc_dxt.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc_rgtc.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc7.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_mip.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_dds_codec.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_json.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_coerce.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_serialize.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_tscn_json.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_hlod_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_api.cpp"
)

foreach(_world_src IN LISTS _GARDEN_WORLD_SOURCES)
	if(NOT _world_src IN_LIST GARDEN_BAKER_SOURCES)
		list(APPEND GARDEN_BAKER_SOURCES "${_world_src}")
	endif()
endforeach()

function(garden_baker_add_world_smoke)
	if(NOT GARDEN_BAKER_BUILD_SMOKE)
		return()
	endif()
	enable_testing()
	add_executable(garden_baker_smoke_world
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_world.cpp"
	)
	target_compile_features(garden_baker_smoke_world PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_world PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_compile_definitions(garden_baker_smoke_world PRIVATE GARDEN_BAKER_STANDALONE=1)
	if(GARDEN_BAKER_DOUBLE_PRECISION)
		target_compile_definitions(garden_baker_smoke_world PRIVATE REAL_T_IS_DOUBLE=1)
	endif()
	target_link_libraries(garden_baker_smoke_world PRIVATE garden_baker)
	add_test(NAME garden_baker_smoke_world COMMAND garden_baker_smoke_world)
endfunction()
