# Wave 3 (rigs + hair) standalone gap-closure sources.
# Wires all 10 CPU-only modules previously excluded from cmake/rigs_hair_sources.cmake
# via minimal compat/ stubs (Object, RID, BinaryMutex, VARIANT_ENUM_CAST, SNAME, WARN_PRINT,
# and Vector<T>::begin/end) without editing GardenCore/baker/*.cpp.

function(_garden_baker_add_rigs_hair_gaps_sources)
	get_target_property(_existing garden_baker SOURCES)
	foreach(_src IN LISTS ARGN)
		if(NOT _src IN_LIST _existing)
			target_sources(garden_baker PRIVATE "${_src}")
			list(APPEND _existing "${_src}")
		endif()
	endforeach()
endfunction()

_garden_baker_add_rigs_hair_gaps_sources(
	"${REPO_ROOT}/GardenCore/baker/baker_cloth_batch.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hair_scalp_cap.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hair_scalp_cap_grid.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hair_skin.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hair_skin_grid.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_mesh.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_scatter.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_scatter_parse.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_weld.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_skin_weld_geom.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_rigs_hair_gaps_pack.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_rigs_hair_gaps.cpp"
)

if(GARDEN_BAKER_BUILD_SMOKE)
	add_executable(garden_baker_smoke_rigs_hair_gaps
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_rigs_hair_gaps.cpp"
	)
	target_compile_features(garden_baker_smoke_rigs_hair_gaps PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_rigs_hair_gaps PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_compile_definitions(garden_baker_smoke_rigs_hair_gaps PRIVATE GARDEN_BAKER_STANDALONE=1)
	target_link_libraries(garden_baker_smoke_rigs_hair_gaps PRIVATE garden_baker)
	if(MINGW)
		target_link_options(garden_baker_smoke_rigs_hair_gaps PRIVATE -static -static-libgcc -static-libstdc++)
	endif()
	enable_testing()
	add_test(NAME garden_baker_smoke_rigs_hair_gaps COMMAND garden_baker_smoke_rigs_hair_gaps)
endif()
