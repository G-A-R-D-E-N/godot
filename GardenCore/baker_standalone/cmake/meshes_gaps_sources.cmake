# Wave 2 (meshes + lodnifs) standalone gap closures:
#   - thirdparty/meshoptimizer (allocator.cpp, simplifier.cpp) for real ImporterMesh LOD generation
#   - thirdparty/xatlas (xatlas.cpp) for real SurfaceTool lightmap UV unwrap
#   - baker_hex_{fft,fields,joints,tiling}.cpp for periodic hex-lattice detection
#   - baker_scenery_geometry.cpp via compat/core/object/class_db.h
# Intentionally still excluded:
#   - baker_material_utils.cpp (requires GardenCore/baker/garden_texture_baker.h / RenderingDevice
#     plus baker_skin_scatter*.cpp which belong to Wave 3 rigs_hair gaps; shadowing
#     garden_texture_baker.h partially would collide with Wave 3 and Wave 4)

add_library(garden_meshopt STATIC
	"${REPO_ROOT}/thirdparty/meshoptimizer/allocator.cpp"
	"${REPO_ROOT}/thirdparty/meshoptimizer/clusterizer.cpp"
	"${REPO_ROOT}/thirdparty/meshoptimizer/indexgenerator.cpp"
	"${REPO_ROOT}/thirdparty/meshoptimizer/meshletutils.cpp"
	"${REPO_ROOT}/thirdparty/meshoptimizer/partition.cpp"
	"${REPO_ROOT}/thirdparty/meshoptimizer/simplifier.cpp"
	"${REPO_ROOT}/thirdparty/meshoptimizer/spatialorder.cpp"
)
target_compile_features(garden_meshopt PRIVATE cxx_std_17)
target_include_directories(garden_meshopt PUBLIC "${REPO_ROOT}/thirdparty/meshoptimizer")
set_target_properties(garden_meshopt PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	CXX_VISIBILITY_PRESET hidden
)

add_library(garden_xatlas STATIC
	"${REPO_ROOT}/thirdparty/xatlas/xatlas.cpp"
)
target_compile_features(garden_xatlas PRIVATE cxx_std_17)
target_include_directories(garden_xatlas PUBLIC "${REPO_ROOT}/thirdparty/xatlas")
target_link_libraries(garden_xatlas PUBLIC Threads::Threads)
set_target_properties(garden_xatlas PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	CXX_VISIBILITY_PRESET hidden
)

target_sources(garden_baker PRIVATE
	"${REPO_ROOT}/GardenCore/baker/baker_hex_fft.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hex_fields.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hex_joints.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_hex_tiling.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_scenery_geometry.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_nif_geom_lods.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_nif_geom_unwrap.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_meshes_gaps_arrays.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_meshes_gaps_coerce.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_meshes_gaps.cpp"
)

target_link_libraries(garden_baker PRIVATE garden_meshopt garden_xatlas)

if(GARDEN_BAKER_BUILD_SMOKE)
	add_executable(garden_baker_smoke_meshes_gaps
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_meshes_gaps.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_nif_geom_stubs.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_nif_geom_lods.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_nif_geom_unwrap.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_string.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_md5.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_io.cpp"
		"${REPO_ROOT}/GardenCore/baker/baker_cluster_limits.cpp"
		"${REPO_ROOT}/GardenCore/baker/baker_cluster_trees.cpp"
		"${REPO_ROOT}/servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.cpp"
		"${REPO_ROOT}/servers/rendering/renderer_rd/vgeo/visbuf_layer_merge.cpp"
		"${REPO_ROOT}/servers/rendering/renderer_rd/vgeo/visbuf_tree_file.cpp"
	)
	target_compile_features(garden_baker_smoke_meshes_gaps PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_meshes_gaps PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat"
		"${REPO_ROOT}"
	)
	target_compile_definitions(garden_baker_smoke_meshes_gaps PRIVATE GARDEN_BAKER_STANDALONE=1)
	if(GARDEN_BAKER_DOUBLE_PRECISION)
		target_compile_definitions(garden_baker_smoke_meshes_gaps PRIVATE REAL_T_IS_DOUBLE=1)
	endif()
	target_link_libraries(garden_baker_smoke_meshes_gaps PRIVATE garden_baker garden_meshopt garden_xatlas Threads::Threads)
endif()
