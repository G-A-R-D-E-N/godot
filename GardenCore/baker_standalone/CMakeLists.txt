cmake_minimum_required(VERSION 3.16)
project(garden_baker LANGUAGES C CXX)

option(GARDEN_BAKER_DOUBLE_PRECISION "Match Godot double-precision real_t builds" ON)
option(GARDEN_BAKER_USE_SYSTEM_ZSTD "Link system libzstd instead of vendored thirdparty/zstd" OFF)
option(GARDEN_BAKER_BUILD_SMOKE "Build standalone C API smoke test executable" OFF)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

# Read Godot major/minor/patch version from version.py when present.
set(GARDEN_GODOT_MAJOR 4)
set(GARDEN_GODOT_MINOR 9)
set(GARDEN_GODOT_PATCH 0)
if(EXISTS "${REPO_ROOT}/version.py")
	file(READ "${REPO_ROOT}/version.py" _version_py)
	if(_version_py MATCHES "major[ \t]*=[ \t]*([0-9]+)")
		set(GARDEN_GODOT_MAJOR "${CMAKE_MATCH_1}")
	endif()
	if(_version_py MATCHES "minor[ \t]*=[ \t]*([0-9]+)")
		set(GARDEN_GODOT_MINOR "${CMAKE_MATCH_1}")
	endif()
	if(_version_py MATCHES "patch[ \t]*=[ \t]*([0-9]+)")
		set(GARDEN_GODOT_PATCH "${CMAKE_MATCH_1}")
	endif()
endif()

find_package(Threads REQUIRED)

if(GARDEN_BAKER_USE_SYSTEM_ZSTD)
	find_package(zstd CONFIG QUIET)
	if(TARGET zstd::libzstd_shared)
		set(GARDEN_ZSTD_TARGET zstd::libzstd_shared)
	elseif(TARGET zstd::libzstd_static)
		set(GARDEN_ZSTD_TARGET zstd::libzstd_static)
	else()
		find_package(PkgConfig REQUIRED)
		pkg_check_modules(LIBZSTD REQUIRED IMPORTED_TARGET libzstd)
		set(GARDEN_ZSTD_TARGET PkgConfig::LIBZSTD)
	endif()
else()
	set(ZSTD_ROOT "${REPO_ROOT}/thirdparty/zstd")
	file(GLOB ZSTD_COMMON_SOURCES "${ZSTD_ROOT}/common/*.c")
	file(GLOB ZSTD_COMPRESS_SOURCES "${ZSTD_ROOT}/compress/*.c")
	file(GLOB ZSTD_DECOMPRESS_SOURCES "${ZSTD_ROOT}/decompress/*.c")
	add_library(garden_zstd STATIC
		${ZSTD_COMMON_SOURCES}
		${ZSTD_COMPRESS_SOURCES}
		${ZSTD_DECOMPRESS_SOURCES}
	)
	target_include_directories(garden_zstd PUBLIC "${ZSTD_ROOT}" "${ZSTD_ROOT}/common")
	target_compile_definitions(garden_zstd PRIVATE ZSTD_DISABLE_ASM=1)
	set_target_properties(garden_zstd PROPERTIES
		POSITION_INDEPENDENT_CODE ON
		C_VISIBILITY_PRESET hidden
	)
	set(GARDEN_ZSTD_TARGET garden_zstd)
endif()

set(GARDEN_BAKER_SOURCES
	"${REPO_ROOT}/GardenCore/baker/baker_audio_codec.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_audio_pcm.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_audio_batch.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_anim_gpak.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_rsrc_variants.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_rsrc_writer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_gpak_writer.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_gpak_writer_emit.cpp"
	"${REPO_ROOT}/GardenCore/baker/baker_radicle_abi.cpp"
	"${REPO_ROOT}/GardenCore/gpak/gpak_writer_core.cpp"
	"${REPO_ROOT}/GardenCore/gpak/gpak_stex_packer.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_sha256.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_compression.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_io.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_os.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_thread_pool.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_string.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_gpak_writer.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_image.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_image_dds.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_image_resample.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_json.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_anim_json.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/garden_baker_c_api.cpp"
)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/world_sources.cmake)

add_library(garden_baker SHARED ${GARDEN_BAKER_SOURCES})

target_compile_features(garden_baker PRIVATE cxx_std_17)
set_target_properties(garden_baker PROPERTIES
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
	POSITION_INDEPENDENT_CODE ON
	CXX_VISIBILITY_PRESET hidden
	VISIBILITY_INLINES_HIDDEN ON
)

# Order matters: compat/ shadows core/* and GardenCore/gpak/gpak_writer.h without Godot runtime.
target_include_directories(garden_baker
	PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/compat"
		"${REPO_ROOT}"
		"${REPO_ROOT}/GardenCore/baker"
	PUBLIC
		"${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(garden_baker
	PRIVATE
		GARDEN_BAKER_STANDALONE=1
		GARDEN_BAKER_BUILD_SHARED=1
		GODOT_VERSION_MAJOR=${GARDEN_GODOT_MAJOR}
		GODOT_VERSION_MINOR=${GARDEN_GODOT_MINOR}
		GODOT_VERSION_PATCH=${GARDEN_GODOT_PATCH}
)

if(GARDEN_BAKER_DOUBLE_PRECISION)
	target_compile_definitions(garden_baker PRIVATE REAL_T_IS_DOUBLE=1)
endif()

if(WIN32)
	target_compile_definitions(garden_baker PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
	set_target_properties(garden_baker PROPERTIES PREFIX "")
endif()

if(MSVC)
	target_compile_options(garden_baker PRIVATE /W4 /EHsc)
else()
	target_compile_options(garden_baker PRIVATE -Wall -Wextra)
endif()

if(MINGW)
	target_link_options(garden_baker PRIVATE -static -static-libgcc -static-libstdc++)
endif()

target_link_libraries(garden_baker PRIVATE ${GARDEN_ZSTD_TARGET} Threads::Threads)
if(UNIX)
	target_link_libraries(garden_baker PRIVATE ${CMAKE_DL_LIBS})
endif()

if(GARDEN_BAKER_BUILD_SMOKE)
	add_executable(garden_baker_smoke
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_image.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_image_dds.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/compat/compat_image_resample.cpp"
	)
	target_compile_features(garden_baker_smoke PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/compat" "${REPO_ROOT}")
	target_compile_definitions(garden_baker_smoke PRIVATE GARDEN_BAKER_STANDALONE=1)
	if(GARDEN_BAKER_DOUBLE_PRECISION)
		target_compile_definitions(garden_baker_smoke PRIVATE REAL_T_IS_DOUBLE=1)
	endif()
	target_link_libraries(garden_baker_smoke PRIVATE garden_baker)
	garden_baker_add_world_smoke()
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/meshes_sources.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/meshes_gaps_sources.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/rigs_hair_sources.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/rigs_hair_gaps_sources.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/world_gaps_sources.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/dds_tail_smoke.cmake)
