# Pure-C++ Wave 4 gap closure sources (far shadow, impostor, proxy, AO, CPU FFT,
# detail mask, cubemap/sun cookie, exterior cell refs, atomic batch writer,
# scenery geometry, and pure-text navmesh/static-nodes .tscn emitters).
# Included at the end of GardenCore/baker_standalone/CMakeLists.txt after
# world_sources.cmake, meshes_sources.cmake, meshes_gaps_sources.cmake,
# rigs_hair_sources.cmake, and rigs_hair_gaps_sources.cmake.
# Note: baker_cpu_fft*.cpp, baker_hex_fft.cpp, baker_scenery_decimator*.cpp,
# and baker_scenery_mesh.cpp are already linked by meshes_sources.cmake /
# meshes_gaps_sources.cmake; this helper also guards against any future overlap.

function(_garden_baker_add_world_gaps_sources)
	get_target_property(_existing garden_baker SOURCES)
	foreach(_src IN LISTS ARGN)
		if(NOT _src IN_LIST _existing)
			target_sources(garden_baker PRIVATE "${_src}")
			list(APPEND _existing "${_src}")
		endif()
	endforeach()
endfunction()

_garden_baker_add_world_gaps_sources(
	"${REPO_ROOT}/GardenCore/baker/baker_detail_mask.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_detail_mask_columns.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_cubemap_layer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_sun_cookie.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_exterior_cell_refs.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_extras_parse.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_extras_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_ao_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_media_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_batch_io.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_batch_writer.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_scenery_dispatch.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_navmesh_parse.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_navmesh_tscn.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_static_nodes_tscn.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_world_extras_api.cpp"
)

if(GARDEN_BAKER_BUILD_SMOKE)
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
	if(MINGW)
		target_link_options(garden_baker_smoke_world_gaps PRIVATE -static -static-libgcc -static-libstdc++)
	endif()
	add_test(NAME garden_baker_smoke_world_gaps COMMAND garden_baker_smoke_world_gaps)
endif()
