# Pure-C++ Wave 4 gap closure sources (far shadow, impostor, proxy, AO, CPU FFT,
# detail mask, cubemap/sun cookie, exterior cell refs, atomic batch writer,
# scenery geometry, and pure-text navmesh/static-nodes .tscn emitters).
# Included from GardenCore/baker_standalone/CMakeLists.txt after world_sources.cmake.

set(_GARDEN_WORLD_GAPS_SOURCES
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft_kernels.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cpu_fft_slope.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hex_fft.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_detail_mask.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_detail_mask_columns.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cubemap_layer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_sun_cookie.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_exterior_cell_refs.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scenery_decimator.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scenery_decimator_mesh.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scenery_mesh.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_extras_parse.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_extras_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_ao_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_media_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_batch_writer.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_scenery_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_navmesh_tscn.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_static_nodes_tscn.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_extras_api.cpp"
)

foreach(_gap_src IN LISTS _GARDEN_WORLD_GAPS_SOURCES)
	if(NOT _gap_src IN_LIST GARDEN_BAKER_SOURCES)
		list(APPEND GARDEN_BAKER_SOURCES "${_gap_src}")
	endif()
endforeach()

function(garden_baker_add_world_gaps_smoke)
	if(NOT GARDEN_BAKER_BUILD_SMOKE)
		return()
	endif()
	enable_testing()
	add_executable(garden_baker_smoke_world_gaps
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_world_gaps.cpp"
	)
	target_compile_features(garden_baker_smoke_world_gaps PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_world_gaps PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_compile_definitions(garden_baker_smoke_world_gaps PRIVATE GARDEN_BAKER_STANDALONE=1)
	if(GARDEN_BAKER_DOUBLE_PRECISION)
		target_compile_definitions(garden_baker_smoke_world_gaps PRIVATE REAL_T_IS_DOUBLE=1)
	endif()
	target_link_libraries(garden_baker_smoke_world_gaps PRIVATE garden_baker)
	add_test(NAME garden_baker_smoke_world_gaps COMMAND garden_baker_smoke_world_gaps)
endfunction()
