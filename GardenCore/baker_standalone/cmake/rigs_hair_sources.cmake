# Wave 3 (rigs + hair) standalone C API sources.
# Excluded from standalone target (depend on garden_texture_baker.h / GPU / Object binding headers):
#   - baker_cloth_batch.cpp
#   - baker_hair_scalp_cap.cpp
#   - baker_hair_scalp_cap_grid.cpp
#   - baker_hair_skin.cpp
#   - baker_hair_skin_grid.cpp
#   - baker_skin_mesh.cpp
#   - baker_skin_scatter.cpp
#   - baker_skin_scatter_parse.cpp
#   - baker_skin_weld.cpp
#   - baker_skin_weld_geom.cpp

function(_garden_baker_add_rigs_hair_sources)
	get_target_property(_existing garden_baker SOURCES)
	foreach(_src IN LISTS ARGN)
		if(NOT _src IN_LIST _existing)
			target_sources(garden_baker PRIVATE "${_src}")
			list(APPEND _existing "${_src}")
		endif()
	endforeach()
endfunction()

_garden_baker_add_rigs_hair_sources(
	"${REPO_ROOT}/GardenCore/baker/baker_hair_cards.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hair_grid.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hair_parse.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hair_strands.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_tint.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_tint_math.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_tint_batch.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_dds_codec.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc7.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc_dxt.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_bc_rgtc.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_mip.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft_kernels.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft_slope.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_backend.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_nif_skin.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_mesh_packer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_npc_rig_scene.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_npc_rig_batch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_variant_writer.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_rigs_hair_json.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_rigs_hair_parse.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_rigs_hair_api.cpp"
)

if(WIN32)
	target_compile_definitions(garden_baker PRIVATE WINDOWS_ENABLED)
endif()

if(GARDEN_BAKER_BUILD_SMOKE)
	add_executable(garden_baker_smoke_rigs_hair
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_rigs_hair.cpp"
	)
	target_compile_features(garden_baker_smoke_rigs_hair PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_rigs_hair PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_compile_definitions(garden_baker_smoke_rigs_hair PRIVATE GARDEN_BAKER_STANDALONE=1)
	target_link_libraries(garden_baker_smoke_rigs_hair PRIVATE garden_baker)
	if(MINGW)
		target_link_options(garden_baker_smoke_rigs_hair PRIVATE -static -static-libgcc -static-libstdc++)
	endif()
	enable_testing()
	add_test(NAME garden_baker_smoke_rigs_hair COMMAND garden_baker_smoke_rigs_hair)
endif()
