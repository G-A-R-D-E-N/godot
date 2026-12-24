# Wave 2 (meshes + lodnifs) CPU-only standalone baker sources and smoke test.
# Intentionally excluded:
#   - baker_gpu_{arena,backend,pipelines,wave,wave_fft}.cpp and baker_gpu_fft_schedule.cpp (GPU RD/Vulkan paths; routed to BakerCpuBackend)
#   - baker_material_utils.cpp (pulls full garden_texture_baker.h / RenderingDevice graph)
#   - baker_scenery_geometry.cpp (pulls core/object/class_db.h)
#   - baker_resource_batch.cpp (pulls core/io/resource_saver.h / gpak_resource_saver.h)
# ImporterMesh LOD generation and SurfaceTool/xatlas lightmap unwrap use null standalone shims;
# garden_baker_nif_convert_batch_v1 explicitly rejects mesh_lods=true and unwrap_texel_size>0.

set(_GARDEN_MESHES_SOURCES
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_backend.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc_dxt.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc_rgtc.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc7.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft_kernels.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft_slope.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_mip.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_dds_codec.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_dds_batch.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_openpbr_slots.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_openpbr_heights.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_gi_emission.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_mesh_packer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_vertex_occlusion.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scene_spec.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scene_nodes.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scene_emitter.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_nif_skin.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cluster_limits.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cluster_trees.cpp"
	"${REPO_ROOT}/servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.cpp"
	"${REPO_ROOT}/servers/rendering/renderer_rd/vgeo/visbuf_layer_merge.cpp"
	"${REPO_ROOT}/servers/rendering/renderer_rd/vgeo/visbuf_tree_file.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_md5.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_nif_converter.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scenery_decimator.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scenery_decimator_mesh.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scenery_mesh.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_nif_geom_stubs.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_meshes_json.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_meshes_api.cpp"
)

foreach(_mesh_src IN LISTS _GARDEN_MESHES_SOURCES)
	if(NOT _mesh_src IN_LIST GARDEN_BAKER_SOURCES)
		target_sources(garden_baker PRIVATE "${_mesh_src}")
	endif()
endforeach()

if(GARDEN_BAKER_BUILD_SMOKE)
	add_executable(garden_baker_smoke_meshes
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_meshes.cpp"
	)
	target_compile_features(garden_baker_smoke_meshes PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_meshes PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_compile_definitions(garden_baker_smoke_meshes PRIVATE GARDEN_BAKER_STANDALONE=1)
	if(GARDEN_BAKER_DOUBLE_PRECISION)
		target_compile_definitions(garden_baker_smoke_meshes PRIVATE REAL_T_IS_DOUBLE=1)
	endif()
	target_link_libraries(garden_baker_smoke_meshes PRIVATE garden_baker)

	add_executable(garden_baker_smoke_openpbr_bc5
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_openpbr_bc5.cpp"
	)
	target_compile_features(garden_baker_smoke_openpbr_bc5 PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_openpbr_bc5 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_compile_definitions(garden_baker_smoke_openpbr_bc5 PRIVATE GARDEN_BAKER_STANDALONE=1)
	target_link_libraries(garden_baker_smoke_openpbr_bc5 PRIVATE garden_baker ${GARDEN_ZSTD_TARGET})
endif()
