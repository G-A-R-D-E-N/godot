if(GARDEN_BAKER_BUILD_SMOKE)
	add_executable(garden_baker_smoke_dds_tail
		"${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_dds_tail.cpp"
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
	)
	target_compile_features(garden_baker_smoke_dds_tail PRIVATE cxx_std_17)
	target_include_directories(garden_baker_smoke_dds_tail PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/compat"
		"${REPO_ROOT}"
		"${REPO_ROOT}/GardenCore/baker"
	)
	target_compile_definitions(garden_baker_smoke_dds_tail PRIVATE
		GARDEN_BAKER_STANDALONE=1
		GODOT_VERSION_MAJOR=${GARDEN_GODOT_MAJOR}
		GODOT_VERSION_MINOR=${GARDEN_GODOT_MINOR}
		GODOT_VERSION_PATCH=${GARDEN_GODOT_PATCH}
	)
	if(GARDEN_BAKER_DOUBLE_PRECISION)
		target_compile_definitions(garden_baker_smoke_dds_tail PRIVATE REAL_T_IS_DOUBLE=1)
	endif()
	target_link_libraries(garden_baker_smoke_dds_tail PRIVATE ${GARDEN_ZSTD_TARGET} Threads::Threads ${CMAKE_DL_LIBS})
endif()
