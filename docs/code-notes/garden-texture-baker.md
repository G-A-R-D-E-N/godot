# Garden texture baker code notes

modules/garden_texture_baker/baker_audio_codec.cpp, `encode_brotli_uncompressed`, at `bw.put(0U, 1);`: WBITS = 16.

modules/garden_texture_baker/baker_audio_codec.cpp, `encode_brotli_uncompressed`, at `bw.put(0U, 1);`: ISLAST = 0.

modules/garden_texture_baker/baker_audio_codec.cpp, `encode_brotli_uncompressed`, at `bw.put(1U, 1);`: ISUNCOMPRESSED = 1.

modules/garden_texture_baker/baker_audio_codec.cpp, `encode_brotli_uncompressed`, at `bw.put(1U, 1);`: ISLAST = 1.

modules/garden_texture_baker/baker_audio_codec.cpp, `encode_brotli_uncompressed`, at `bw.put(1U, 1);`: ISLASTEMPTY = 1.

modules/garden_texture_baker/baker_audio_codec.cpp, `encode_pcm_wav_to_gfuz`, at `AudioEncodeResult encode_pcm_wav_to_gfuz(`: Implemented in baker_audio_pcm.cpp.

modules/garden_texture_baker/baker_audio_codec.h, `encode_audio_entry_to_gfuz`, at `AudioEncodeResult encode_audio_entry_to_gfuz(`: Encodes a single Fallout 4 audio entry (.fuz / .xwm / .wav) matching C# ConvertStageMain.EncodeAudioEntry. Decodes XWMA and non-PCM WAV through the injected AudioPcmDecoder and returns AUDIO_ENCODE_ERROR when decoding fails.

modules/garden_texture_baker/baker_audio_codec.h, `encode_brotli_uncompressed`, at `void encode_brotli_uncompressed(AudioByteSpan p_input, std::vector<uint8_t> &r_out);`: Emits a valid RFC 7932 Brotli stream using uncompressed meta-blocks (ISUNCOMPRESSED=1). Decodable identically by both Godot thirdparty/brotli and .NET BrotliStream.

modules/garden_texture_baker/baker_cpu_fft.cpp, `solve_normal_to_height_cpu`, at `for (int y = 0; y < h; y++) {`: Forward 2D FFT -> transposed (kx, ky) in (b_re, b_im).

modules/garden_texture_baker/baker_cpu_fft.cpp, `solve_normal_to_height_cpu`, at `const float residual = static_cast<float>(solve_poisson_spectrum_transposed(w, h, p_job.low_cut_frac`: Solve Poisson spectrum directly in transposed (kx, ky): reads b, writes a.

modules/garden_texture_baker/baker_cpu_fft.cpp, `solve_normal_to_height_cpu`, at `const int half_w = w >> 1;`: Inverse 2D FFT from Hermitian half-plane transposed (kx, ky) in a -> spatial real heights in a_re. F(w - kx, y) = conj(F(kx, y)), so only kx = 0..w/2 need 1D IFFTs along ky.

modules/garden_texture_baker/baker_cpu_fft.cpp, `solve_normal_to_height_cpu`, at `const float inv_n = 1.0f / static_cast<float>(n);`: Pack pairs of Hermitian rows (y, y+1) into one complex 1D IFFT: C = F_y + i * F_{y+1}.

modules/garden_texture_baker/baker_cpu_fft_internal.h, at `constexpr int kMaxFftLog2 = 11;`: Supports up to 2048.

modules/garden_texture_baker/baker_cpu_fft_kernels.cpp, `fft_1d_row_f32`, at `for (int i = 0; i < n; i += 2) {`: Stage len=2 (half=1): twiddle is (1, 0), zero multiplications.

modules/garden_texture_baker/baker_cpu_fft_kernels.cpp, `fft_1d_row_f32`, at `if (n >= 4) {`: Stage len=4 (half=2): twiddles are (1, 0) and (0, +-1), zero multiplications.

modules/garden_texture_baker/baker_cpu_fft_slope.cpp, `build_staggered_slope_pair`, at `r_s.fx_re.resize(static_cast<size_t>(p_w));`: Reuse as p_next during slope pass.

modules/garden_texture_baker/baker_cpu_fft_slope.cpp, `solve_poisson_spectrum_transposed`, at `double solve_poisson_spectrum_transposed(int p_w, int p_h, float p_low_cut_fraction, ThreadFftScratc`: Solves Poisson spectrum directly in transposed (kx, ky) layout exploiting Hermitian symmetry. Reads from (b_re, b_im) and writes H_freq into (a_re, a_im).

modules/garden_texture_baker/baker_gpu_arena.cpp, `GpuArena::trim_to_budget`, at `p_rd->submit();`: Flush deferred resource frees on the local RenderingDevice before going idle.

modules/garden_texture_baker/baker_gpu_wave_fft.cpp, `readback_and_finalize_fft_wave`, at `bool all_ok = true;`: Runs on the GPU thread: pool tasks could starve when every worker is blocked submitting to this thread.

modules/garden_texture_baker/baker_gpu_wave_fft.cpp, `record_fft_wave_dispatches`, at `p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_SLOPE_PACK).pipeline);`: Pass 1: staggered slope pack (rgba8 -> ping).

modules/garden_texture_baker/baker_gpu_wave_fft.cpp, `record_fft_wave_dispatches`, at `p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_FFT_ROW).pipeline);`: Passes 2 & 3: forward 2D FFT (ping -> pong transposed -> ping transposed).

modules/garden_texture_baker/baker_gpu_wave_fft.cpp, `record_fft_wave_dispatches`, at `p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_POISSON_SOLVE).pipeline`: Pass 4: Poisson spectrum solve + workgroup energy reduction (ping -> pong, nlen).

modules/garden_texture_baker/baker_gpu_wave_fft.cpp, `record_fft_wave_dispatches`, at `p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_FFT_ROW).pipeline);`: Passes 5 & 6: inverse 2D FFT (pong -> ping transposed -> bc_out real float).

modules/garden_texture_baker/baker_mesh_packer.h, `MeshCustomChannelSpec`, at `int32_t format = 0;`: RenderingServerEnums::ArrayCustomFormat

modules/garden_texture_baker/baker_mesh_packer.h, `MeshSurfaceSpec`, at `int32_t primitive = 3;`: PRIMITIVE_TRIANGLES

modules/garden_texture_baker/baker_mesh_packer.h, `MeshSurfaceSpec`, at `// Thread-safe and touches zero RenderingServer state.`: Pure CPU ArrayMesh surface packer matching RenderingServer::mesh_create_surface_data_from_arrays.

modules/garden_texture_baker/baker_nif_collision.h, `PlacedCollisionShape`, at `uint32_t kind = 0;`: RadicleCollisionShapeKind

modules/garden_texture_baker/baker_nif_converter.h, `execute_nif_batch_to_gpak`, at `Array execute_nif_batch_to_gpak(`: End-to-end multi-threaded native C++ NIF -> Radicle -> SkinRestPose -> Winding/Tangents -> Wave 2 Vertex Occlusion -> SkyCover -> Collision -> Lane 1 Binary .scn -> Zstd -> GpakWriter. Bound to GardenTextureBaker.bake_nif_batch_to_gpak.

modules/garden_texture_baker/baker_nif_gi.h, `GiAlbedoHint`, at `int32_t opacity_mode = 0;`: 0=Opaque, 1=AlphaClip, 2=AlphaBlend

modules/garden_texture_baker/baker_nif_math.h, at `constexpr uint32_t NIF_DEFAULT_PICK_ONLY_LAYER_BIT = 1u << 9;`: PhysicsLayers.Bit(10)

modules/garden_texture_baker/baker_nif_math.h, `NifXf`, at `struct NifXf {`: Double-precision NIF transform matching OpenCommonwealth.Services.NifXf verbatim.

modules/garden_texture_baker/baker_nif_math.h, `build_plain_tangents`, at `inline bool build_plain_tangents(`: Matches AssetConverterMain.BuildPlainTangents verbatim.

modules/garden_texture_baker/baker_nif_math.h, `fo4_tangent_from_nif`, at `inline void fo4_tangent_from_nif(`: Matches Fo4TangentFrame.FromNif verbatim.

modules/garden_texture_baker/baker_nif_scene_build.h, `build_scene_spec_from_parts`, at `#endif`: GARDEN_NIF_HAS_SCENE_EMITTER

modules/garden_texture_baker/baker_nif_scene_build.h, `make_part_surface`, at `surf.primitive = 3;`: PRIMITIVE_TRIANGLES

modules/garden_texture_baker/baker_nif_scene_build.h, `make_part_surface`, at `surf.custom[1].format = 0;`: ARRAY_CUSTOM_RGBA8_UNORM

modules/garden_texture_baker/baker_nif_skin.h, `apply_skin_rest_pose_for_nif`, at `void apply_skin_rest_pose_for_nif(`: Reads NIF node hierarchy + per-shape bone transforms once via Radicle and poses all skinned parts.

modules/garden_texture_baker/baker_nif_skycover.h, `SkyCoverSurfaceInput`, at `struct SkyCoverSurfaceInput {`: Exact port of OpenCommonwealth.Services.SkyCover.

modules/garden_texture_baker/baker_radicle_abi.h, at `constexpr uint32_t RADICLE_EXPECTED_ABI_MAJOR = 7u;`: Matches Radicle fo4/c_api.h, fo4/c_api_nif.h, fo4/c_api_nif_mesh.h, fo4/c_api_collision_plain.h.

modules/garden_texture_baker/baker_radicle_abi.h, `acquire_radicle_abi`, at `bool acquire_radicle_abi(const String &p_lib_path, const RadicleAbi *&r_abi, String &r_error);`: Returns false with r_error set if library cannot be loaded, ABI major != 7, or any symbol is missing.

modules/garden_texture_baker/baker_radicle_abi.h, `void`, at `template <typename T, void (*RadicleAbi::*DestroyFn)(T *)>`: RAII guards guaranteeing zero leaks on every error/fallback path.

modules/garden_texture_baker/baker_rsrc_writer.cpp, `write_rsrc_header`, at `r_sink.put_u32(0);`: little-endian

modules/garden_texture_baker/baker_rsrc_writer.h, `serialize_rsrc_document`, at `bool serialize_rsrc_document(const RsrcDocument &p_doc, std::vector<uint8_t> &r_out, String &r_error`: Pure off-main-thread Godot binary RSRC v6 serializer. Never touches Object, Resource, RenderingServer, PhysicsServer, or SceneTree.

modules/garden_texture_baker/baker_scene_emitter.cpp, `EmitCtx`, at `constexpr int MAX_EMIT_DEPTH = 256;`: Bounds native stack use on long $mesh/$material/next_pass chains.

modules/garden_texture_baker/baker_scene_emitter.h, at `// Thread-safe; never touches RenderingServer, PhysicsServer, Node, or SceneTree.`: Pure off-main-thread C++ entry point (zero Dictionary/Variant marshaling).

modules/garden_texture_baker/baker_scene_emitter.h, `execute_mesh_scenes_batch`, at `Array execute_mesh_scenes_batch(const Array &p_specs, const Ref<GpakWriter> &p_writer);`: Batch entry point bound to GardenTextureBaker.bake_mesh_scenes_batch_to_gpak.

modules/garden_texture_baker/baker_scene_nodes.cpp, `emit_packed_scene_resource`, at `nodes_blob.push_back(i == 0 ? -1 : 0);`: owner

modules/garden_texture_baker/baker_scene_nodes.cpp, `emit_packed_scene_resource`, at `nodes_blob.push_back(-1);`: instance

modules/garden_texture_baker/shaders/height_fft_row.glsl, `Params`, at `uint src_w;`: unused here

modules/garden_texture_baker/shaders/height_fft_row.glsl, `Params`, at `uint src_h;`: unused here

modules/garden_texture_baker/shaders/height_fft_row.glsl, `Params`, at `uint dst_w;`: cols: 1D FFT length N (power of two in [2, 2048])

modules/garden_texture_baker/shaders/height_fft_row.glsl, `Params`, at `uint dst_h;`: rows: number of 1D rows to transform

modules/garden_texture_baker/shaders/height_fft_row.glsl, `Params`, at `uint flags;`: bit 0: inverse, bit 1: transpose_out, bit 2: real_only_out

modules/garden_texture_baker/shaders/height_fft_row.glsl, `Params`, at `uint factor;`: unused

modules/garden_texture_baker/shaders/height_fft_row.glsl, `Params`, at `shared vec2 s_data[2048];`: 2048 * 8 bytes = 16,384 bytes (fits within Vulkan 1.0 guaranteed minimum maxComputeSharedMemorySize).

modules/garden_texture_baker/shaders/height_fft_row.glsl, `main`, at `for (uint i = tid; i < n; i += 256u) {`: Bit-reversed load into shared memory.

modules/garden_texture_baker/shaders/height_poisson_solve.glsl, `DstEnergy`, at `vec2 wg_energy[];`: x = missed_energy, y = total_energy

modules/garden_texture_baker/shaders/height_poisson_solve.glsl, `Params`, at `uint src_w;`: unused

modules/garden_texture_baker/shaders/height_poisson_solve.glsl, `Params`, at `uint src_h;`: unused

modules/garden_texture_baker/shaders/height_poisson_solve.glsl, `Params`, at `uint dst_w;`: w (kx in 0..w-1)

modules/garden_texture_baker/shaders/height_poisson_solve.glsl, `Params`, at `uint dst_h;`: h (ky in 0..h-1), stored transposed as idx = kx * h + ky

modules/garden_texture_baker/shaders/height_poisson_solve.glsl, `Params`, at `uint flags;`: bit 0: has_low_cut

modules/garden_texture_baker/shaders/height_poisson_solve.glsl, `Params`, at `uint factor;`: unused

modules/garden_texture_baker/shaders/height_slope_pack.glsl, `Params`, at `uint flags;`: bit 0: green_down (1 = DX -ny/nz, 0 = GL +ny/nz)

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `const std::vector<uint8_t> xwm = make_test_xwma(44100U, 2U, { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x`: Byte-for-byte parity for NativeXwm (.xwm, no lip) against C# AudioArchiveCodec.EncodeNativeXwmGfuz.

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `const std::vector<uint8_t> lip = { 'L', 'I', 'P', '0', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };`: FUZ with LIP: verify XWMA verbatim + Brotli lip round-trips via thirdparty/brotli/dec.

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `std::vector<uint8_t> big_in(70000U), big_br;`: Large >64 KiB RFC 7932 uncompressed Brotli (5-nibble MLEN path) round-trip.

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `const std::vector<uint8_t> pcm16 = { 0x00, 0x01, 0x10, 0x02, 0x20, 0x03, 0x30, 0x04 };`: 16-bit WAV with JUNK prefix -> LosslessDeltaBrotli, plus non-PCM fallback.

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `std::vector<uint8_t> dx10;`: Write a minimal DX10 header to verify skip_non_gnrl ignores it cleanly.

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `CHECK(listed[0] == "audio/music/theme_xwm.gfuz");`: Verify deterministic sorted order.

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `const PackedByteArray theme_gfuz = read_mounted_bytes("user://audiobatch/audio/music/theme_xwm.gfuz"`: Verify mod_ba2 overrode base_ba2 for music/theme.xwm (48000Hz stereo).

modules/garden_texture_baker/tests/test_garden_audio_batch.h, `write_synthetic_ba2_gnrl`, at `const PackedByteArray ov_gfuz = read_mounted_bytes("user://audiobatch/audio/sound/voice/override_xwm`: Verify loose override content (44100Hz stereo).

modules/garden_texture_baker/tests/test_garden_nif_converter.h, at `CHECK(nif[0] == doctest::Approx(1.0f * GardenBaker::NIF_DEFAULT_UNITS_PER_METRE));`: Engine (x, y, z) -> NIF (x*s, -z*s, y*s)

modules/garden_texture_baker/tests/test_garden_nif_converter.h, at `const float raw_t[8] = { 1, 0, 0, 1.0f, 1, 0, 0, -1.0f };`: Vertex 0: T=(1,0,0), w=+1 -> B = +1*(N x T) = (0,0,-1); N x B = (-1,0,0), dot T = -1 -> sign=-1. Vertex 1: T=(1,0,0), w=-1 -> B = -1*(N x T) = (0,0,+1); N x B = (+1,0,0), dot T = +1 -> sign=+1.

modules/garden_texture_baker/tests/test_garden_nif_converter.h, at `skin.bone_to_global = { NifXf::from_floats(id_rot, z0, 1.0f), NifXf::from_floats(id_rot, shift, 1.0f`: Bone 0 at bind, Bone 1 shifted +5 along X from bind.

modules/garden_texture_baker/tests/test_garden_openpbr_heights.h, `make_rect_bumpy_normal_rgba`, at `Array specs;`: Verify OpenPBR heights automatically routes FORMAT_BC4 through GPU FFT + GPU JOB_PACK_TEXTURE even when single_pass_bc4=true.

modules/garden_texture_baker/tests/test_garden_scene_emitter.h, `check_collision_tree`, at `GardenBaker::SceneSpec cpp_spec;`: Direct pure-C++ emit_scene_rsrc_bytes entry point (used by Lane 5 without Dictionary marshaling).

modules/garden_texture_baker/baker_ao_occlusion.h, at `constexpr uint32_t AO_SAMPLE_NEEDS_CALLBACK_BIT = 4;`: Set when a ground lookup left the lattice: the caller re-samples that point on its own ground.

modules/garden_texture_baker/baker_far_shadow_raster.cpp, `RasterCanvas`, at `double gate(int p_triangle, int p_cell_x, int p_cell_y, int p_texel, int p_bit) const {`: Dither threshold, identical to FarShadowCanvas.Gate.

modules/garden_texture_baker/baker_far_shadow_raster.cpp, `far_shadow_to_int64`, at `int64_t far_shadow_to_int64(double p_v) {`: Matches the saturating double to long cast of .NET.

modules/garden_texture_baker/baker_far_shadow_raster.h, `far_shadow_raster_region`, at `Dictionary far_shadow_raster_region(`: p_tests keys: uvs, alphas, tri_test, test_mask, test_channel, test_threshold, test_dither, masks, mask_size, mask_channels.

modules/garden_texture_baker/baker_impostor_api.cpp, `GardenImpostorBaker::bake`, at `Dictionary unused_settings;`: The scenery reader validates the shared source layout; the empty mesh and unit settings only satisfy its signature.

modules/garden_texture_baker/baker_impostor_trace.cpp, `Tracer`, at `class Tracer {`: The proxy surface has no card owner filter, so the three picks are traced here; alpha test, overlay and shading come from Surface.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `Attempt`, at `OrderedMap<char> around;`: Insertion order is push order, which breaks ties between equal costs.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `Attempt`, at `return std::isnan(at) || at > 0 ? at : 0;`: Math.Max keeps a NaN.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `Edge`, at `const float sum = normals[c * 3] * normals[vertex * 3] + normals[c * 3 + 1] * normals[vertex * 3 + 1`: Summed in float, as the C# expression is.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `FoldCheck`, at `struct FoldCheck {`: MeshDecimatorFoldCheck.cs.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `Key3Hash`, at `template <class Value>`: A map that is walked in insertion order, like a .NET Dictionary nothing was removed from.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `Mesh`, at `const Key3 key = { static_cast<int64_t>(std::nearbyint((x - min_x) / cell)),`: nearbyint rounds ties to even, as Math.Round does.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `Queue`, at `class Queue {`: .NET PriorityQueue: a four-way heap. Its sift rules decide which of two equal costs leaves first.

modules/garden_texture_baker/baker_scenery_decimator.cpp, `cost_less`, at `bool cost_less(double a, double b) {`: .NET sorts NaN before every number.

modules/garden_texture_baker/baker_scenery_decimator.h, `DecimatorSettings`, at `using DecimatorLevels = std::vector<std::vector<std::vector<int32_t>>>;`: One entry per reached target, each holding one index list per surface.

modules/garden_texture_baker/baker_scenery_decimator.h, `decimate`, at `bool decimate(const std::vector<DecimatorInput> &surfaces, const std::vector<int32_t> &targets, cons`: False for coordinates the C# code has to handle itself.

modules/garden_texture_baker/baker_scenery_geometry.h, `GardenSceneryMesh`, at `class GardenSceneryMesh : public RefCounted {`: One triangle soup with its search tree and roofline: MeshError.cs over plain data.

modules/garden_texture_baker/baker_scenery_mesh.cpp, `ErrorMesh::distance`, at `if (d >= best) {`: Written as two rejections so that a NaN distance is taken, as in the C# query.

modules/garden_texture_baker/baker_scenery_mesh.cpp, `ErrorMesh::surface_error`, at `return std::isnan(there) || there > back ? there : back;`: Math.Max returns NaN when either side is NaN.

modules/garden_texture_baker/baker_scenery_mesh.cpp, `binary_search`, at `int binary_search(const std::vector<double> &values, double value) {`: Array.BinarySearch's probe order, so that equal cumulative areas pick the same triangle.

modules/garden_texture_baker/baker_scenery_mesh.cpp, `percentile_of`, at `double percentile_of(std::vector<double> &values, double percentile) {`: .NET sorts NaN before every number; a degenerate triangle can produce one.

modules/garden_texture_baker/baker_scenery_mesh.h, `DotNetRandom`, at `class DotNetRandom {`: The seeded System.Random sequence of .NET.

modules/garden_texture_baker/baker_scenery_mesh.h, `ErrorMesh`, at `bool build(const double *values, int64_t count, int azimuths, double bin);`: False for anything the C# code has to handle itself: a ragged array, non-finite or absurd coordinates.

modules/garden_texture_baker/baker_scenery_mesh.h, `raster_mask`, at `void raster_mask(const float *triangles, int64_t count, int first_x, int first_y, int columns, int r`: One byte per grid point (column i at (first_x + i) * step, row j at (first_y - j) * step): 1 inside any triangle.

modules/garden_texture_baker/baker_skin_tint.h, `apply_rgb_luts`, at `PackedByteArray apply_rgb_luts(const PackedByteArray &p_pixels, const PackedByteArray &p_luts);`: p_luts is three 256 entry tables (r, g, b); empty result means invalid input.

modules/garden_texture_baker/tests/test_garden_impostor_baker.h, `card_view`, at `static Array card_view(int p_owner) {`: A head-on card twice as wide as the unit quad, so only the two middle columns of a 4x4 atlas hit it.

modules/garden_texture_baker/tests/test_garden_impostor_baker.h, `check_quadrants`, at `const double length = std::sqrt(ny * ny + nz * nz);`: Without the mirror the two sides' depth would cancel in the shared texel.

modules/garden_texture_baker/tests/test_garden_impostor_baker.h, `check_quadrants`, at `CHECK(spec[0] == doctest::Approx(0.5));`: Samples are 4 and 0: clamping each to 2 averages to 1, stored halved.

modules/garden_texture_baker/tests/test_garden_impostor_baker.h, `check_quadrants`, at `CHECK(widened[1] == doctest::Approx(1 - std::sqrt(0.25 + 0.35)).epsilon(1e-4));`: Roughness 0.5 widened by the variance cap 0.35.

modules/garden_texture_baker/tests/test_garden_impostor_baker.h, `mapped_source`, at `static Dictionary mapped_source(const StringName &p_key, const Variant &p_value) {`: UVs equal the quad's x and y, so a ray's model position names the texel it reads.

modules/garden_texture_baker/tests/test_garden_impostor_baker.h, `quad_view`, at `static Dictionary quad_view(int p_x, int p_y, int p_side, int p_rays) {`: A head-on view that exactly covers the unit quad.

modules/garden_texture_baker/tests/test_garden_proxy_core.h, `Scene`, at `void ceiling(double p_z) {`: A quad at height p_z that the floor below it sees from its front.

GardenCore/baker/baker_radicle_abi.h, `RadicleAbi`: BA2 and asset exports (radicle_ba2_open/get_info/close, radicle_assets_open_roots/list/locate_loose/destroy, radicle_asset_list_get/read/destroy) are loaded as one group. Pinned Radicle 4ace0fd7 (ABI 7.781) exports all of them. The minimum ABI minor that added them is UNVERIFIED.

GardenCore/baker/baker_radicle_abi.cpp, `load_asset_syms`: the loader is all-or-nothing. A Radicle library without these exports fails acquire_radicle_abi entirely, so NIF and NPC rig baking fail with it too.

GardenCore/baker/baker_audio_batch.cpp, `build_audio_work_plan`: the audio list comes from radicle_assets_list (winners only, sorted by path, loose roots shadow archives), replacing the BA2 index walk and the DirAccess scan of sound/ and music/. loose_overrides was removed: no GE caller passes it, and Radicle does not take arbitrary absolute paths.

GardenCore/baker/baker_audio_batch.cpp, `process_single_audio_item`: bytes are read with radicle_asset_list_read on the shared radicle_assets handle. Pinned assets.cpp documents read() as const and thread-safe (opens a fresh stream per call).

GardenCore/baker/baker_audio_batch.cpp, `execute_ba2_audio_batch`: each archive is pre-checked with radicle_ba2_open and radicle_ba2_get_info. A TEXTURE (DX10) archive is skipped when skip_non_gnrl is set and is an error otherwise, matching the old reader.

GardenCore/baker/baker_loose_cache.cpp, `locate_single_key`: radicle_assets_locate_loose lowercases the key, so matching is case-insensitive as before. On a case-sensitive filesystem a file stored with uppercase letters only is no longer found. Windows is the target platform.

GardenCore/baker/baker_loose_cache.cpp, `open_loose_cache_session`: takes the Radicle library path first and returns 0 when Radicle cannot be loaded. Session ids start at 1.

GardenCore/baker/baker_dds_codec.cpp, `load_dds_mip_rgba8_from_bytes`, at `if (p_dds_bytes == nullptr || p_dds_size < 128 || p_dds_size > DDS_MAX_FILE_BYTES) {`: Replaces the path overload. Keeps the same 128-byte floor and size cap the removed file reader had, so spec bytes get the same bounds check.

GardenCore/baker/baker_dds_batch.cpp, `load_and_slice_dds_chain`, at `r_item.error = "missing dds_bytes";`: Bytes only. An item with no dds_bytes fails; the baker never opens a path.

GardenCore/baker/baker_openpbr_slots.cpp, `decode_dds_top_rgba8`, at `r_out.error = "missing dds_bytes";`: Bytes only. The read_dds_file_bytes fallback was removed.

GardenCore/baker/baker_openpbr_heights.cpp, `prepare_normal_pixels`, at `return fail_item(r_item, STATUS_FAILED, "missing dds_bytes and normal_rgba8");`: Normal map comes from dds_bytes or normal_rgba8 only. read_raw_dds_bytes and HEIGHT_DDS_MAX_FILE_BYTES were removed with it.

GardenCore/baker/baker_nif_converter.cpp, `load_job_nif_bytes`, at `r_error = vformat("nif_bytes missing for NIF job: %s", p_job.nif_path);`: NIF bytes come from the spec only. The job's nif_path stays as a label for the duplicate check and the root name; it is never opened.

GardenCore/baker/baker_nif_scene_build.h, `resolve_part_material_index`: clones the part's MaterialSpec (or allocates a MaterialSpec when material_index < 0) to emit optional `glow_texture_path`, `emission_color`, `emission_scale`, `env_map_enabled`, `env_map_scale`, and `cube_texture_path` under `metadata/` while leaving omitted parts unchanged.

GardenCore/baker/baker_npc_rig_batch.cpp, `load_nif_bytes`, at `r_error = vformat("part '%s' has no nif_bytes", p_part.name);`: Part NIF bytes come from the spec only. NpcPartSpec no longer parses nif_path.

GardenCore/baker/baker_hex_tiling.cpp, `parse_hex_job_spec`, at `j.normal_dds_bytes = PackedByteArray(p_s.get("normal_dds_bytes", PackedByteArray()));`: Spec keys renamed from normal_dds_path and albedo_dds_path to normal_dds_bytes and albedo_dds_bytes. The GE hex bridge must switch keys before it runs against this build.

GardenCore/baker/baker_skin_tint_batch.cpp, `execute_skin_tint_batch`, at `run_composite_phase(items);`: The path-keyed decode cache (run_decode_cache_phase, register_cache_path) is removed. Sources and masks come from bytes or rgba8 only.

GardenCore/baker/baker_skin_tint_math.h, `FaceLayerSpec`, at `String mask_path; // label only, never opened`: mask_path stays as the spec label that is_lip_mask_name reads. Nothing opens it.

GardenCore/baker/tests/test_garden_openpbr_heights.h, `OpenPBR heights bakes BC5 DDS`, at `spec["dds_bytes"] = bump_dds;`: The BC5 test passes bytes in the spec instead of writing a temp file and passing its path.

GardenCore/baker/tests/test_npc_rig_batch.h, `bake_npc_rigs_batch handles invalid and unbakeable`, at `missing_nif["parts"] = nif_parts;`: The missing-NIF case now has no nif_path key, so the part is still reported as unbakeable without a file read.

GardenCore/baker/baker_room_portal.h, `bake_room_leaks_v1`: Pure in-memory room-portal seen-from leak baker exposed as `GardenTextureBaker::bake_room_leaks_v1(const Dictionary &p_spec)` using `PackedFloat32Array`/`PackedInt32Array` inputs, a 16-bin SAH `TriangleBvh`, and `WorkerThreadPool` dispatch (no `FileAccess`/`DirAccess` reads).

GardenCore/baker/baker_room_portal_bvh.cpp, `TriangleBvh::hit_tri`, at `return { t, det < 0.0f, true };`: Matches `RoomLeakBake` / Godot CW front-face winding (`det < 0.0f` when `dot(dir, cross(e1, e2)) > 0`).

GardenCore/baker/baker_room_portal.cpp, `parse_surfaces_and_objects`: Uses CSR `object_room_offsets` (`O + 1` offsets) into `object_rooms` to encode jagged per-object room memberships in flat `PackedInt32Array` form.

GardenCore/baker/baker_gpak_writer.cpp, `execute_gpak_batch_v1`: Pure in-memory batch packer emitting byte-exact `.gpak` v1 archives matching `GpakWriter` (FNV-1a 64-bit path hash, SHA-256 + uncompressed-size dedup, CRC-32 checksums, 8-byte blob/TOC alignment, vendored Zstd single-shot compression with raw fallback under 65 bytes or non-shrinking output). Compresses across `WorkerThreadPool` with deterministic input-order layout, rejects duplicate/invalid paths, and either returns `bytes` or writes atomically to caller-supplied `output_path`.

GardenCore/baker/baker_ground_occlusion.cpp, `bake_ground_occlusion_v1`: Pure in-memory ground ambient occlusion baker matching `GroundOcclusion.cs` / `GroundOcclusionBaker.cs` v3 (`Quads=32`, `SamplesPerQuad=4`, `Radius=10`, `Rays=24`, round-half-to-even quantization, border `(quads+2)^2` and clamped `(quads+1)^2` height grids). Uses a 32-byte-node 16-bin SAH BVH (`baker_ground_occlusion_bvh.cpp`, SSE2 slab traversal, alpha/transmission layers) and dispatches rows via `WorkerThreadPool::add_native_group_task` with serial fallback. Zero `FileAccess`/`DirAccess`/`OS::` calls.

GardenCore/baker/baker_hair_scalp_cap.h, `build_scalp_cap_v1`: Pure in-memory hair scalp cap generator exposed as `GardenTextureBaker::build_scalp_cap_v1(const Dictionary &p_spec)` matching C# `ScalpRootCap` / `BuildScalpCap` math with deterministic `WorkerThreadPool` dispatch (serial fallback when single-threaded or nested), capped `k_max_shell_cells = 4096` spatial grids, root fade smoothstep, and skin triangle/barycentric binding.

GardenCore/baker/baker_hair_strands.h, `bake_hair_strands_v1`: Pure in-memory card-UV hair strand conversion, root snapping, and TriGrid binding kernel (split across `baker_hair_grid.cpp`, `baker_hair_cards.cpp`, `baker_hair_parse.cpp`, and `baker_hair_strands.cpp`). Uses deterministic per-strand `SplitMix64` RNG seeded from `(seed, card_index, k)` so single-threaded and `WorkerThreadPool` runs produce bit-for-bit identical output. `roots` is emitted as packed 36-byte little-endian records matching `HairBakeFile.cs` `StrandRecordBytes`. `TriGrid::nearest` and `SkinSurface::nearest` cap visited cells at `k_max_shell_cells = 4096` and fall back to full triangle scan on large reach or overflowed triangles. Zero `FileAccess`/`DirAccess`/`OS::` calls.

GardenCore/baker/baker_hlod_mega_chunks.h, `build_hlod_mega_chunks_v1`: Pure in-memory HLOD mega-chunking, Morton sorting, normal-cone classification, octahedral/axis-angle vertex quantization, and two-level cluster DAG builder matching `HlodMegaChunker`, `HlodMegaQuantizer`, and `HlodClusterDagBuilder` bit-exactly across `WorkerThreadPool` (zero `FileAccess`/`DirAccess`/`OS::` calls). Split across `baker_hlod_mega_chunks.cpp`, `baker_hlod_mega_chunks_dag.cpp`, and `baker_hlod_mega_chunks_math.cpp`.

GardenCore/baker/baker_hlod_atlas_rebake.h, `rebake_hlod_atlas_v1`: Pure in-memory HLOD atlas rebaker matching `AtlasRebake.cs` (`Raster`, `FillGutters`, `OverlayBake.Bake`, `BakeRaw`, `BakePalette`), bound to `GardenTextureBaker::rebake_hlod_atlas_v1`. Uses row-band triangle binning for bit-exact deterministic `WorkerThreadPool` rasterization, double-buffered gutter dilation passes, and per-row partial sums for exact overlay mean reduction, with serial fallback when single-threaded or nested inside a pool task.

GardenCore/baker/baker_hlod_ao_self.h, `bake_hlod_ao_self_v1`: Pure in-memory HLOD AO self-occlusion, transfer lookup, and `match_exponent` baker exposed as `GardenTextureBaker::bake_hlod_ao_self_v1(const Dictionary &p_spec)`. Builds a 16-bin SAH `GardenScenery::Bvh` with outward-rounded float bounds, reuses `GardenScenery::Occlusion` with `objects` set to 0 so `ignore_own_alpha` matches C# `SelfOcclusion`, dispatches chunks of 256 across `WorkerThreadPool` with serial fallback, uses `e2 x e1` normal sign in transfer `NormalPenalty` to match C# `HlodAoBake.TransferSource.Build`, and runs log-space bisection in `match_exponent` matching `HlodAoBake.MatchExponent`.

GardenCore/baker/baker_palette_atlas.h, `pack_palette_atlas_v1`: Pure in-memory palette atlas chart flood-fill, shelf packer, and level rasterizer matching `PaletteAtlas.cs` / `PaletteRaster.cs`. Split across `baker_palette_atlas.cpp` (validation, outside filtering, orchestration), `baker_palette_atlas_pack.cpp` (chart adjacency, overlap-checked flood fill, power-of-two shelf packing, affine tables, vertex deduplication), and `baker_palette_atlas_raster.cpp` (scanline fill, edge outline pass, 8-neighbor BFS spread). Uses `WorkerThreadPool` for UV scaling, output vertex packing, disjoint level-0 chart rasterization (`pad >= 2`), and multi-level rasterization with deterministic serial fallback and zero filesystem calls.

GardenCore/baker/baker_hlod_mips.h, `bake_hlod_mips_v1`: Pure in-memory HLOD float mip pyramid, alpha-coverage preservation, and specular-AA kernel exposed as `GardenTextureBaker::bake_hlod_mips_v1(const Dictionary &p_spec)`. Matches C# `HlodTextureMips.cs`, `HlodAlphaCoverage.cs`, and `PackedMipChain.cs` with deterministic row-parallel `WorkerThreadPool` dispatch and checked `Vector::resize` / `int64_t` bounds (no `FileAccess`/`DirAccess`/`OS::`).

GardenCore/baker/baker_hlod_mips_post.cpp, `preserve_and_snap` / `apply_specular_aa`: Keeps Gauss-Seidel region-scale solving serial per level for exact parity while dispatching bilinear scale application, BC3 4x4 block snapping, 2-pass double-precision SAT prefix sums, and specular-AA row updates across `WorkerThreadPool`.

GardenCore/baker/baker_material_utils.h, `bake_skin_scatter_v1` / `bake_palette_row_v1` / `compute_cube_tint_v1`: Pure in-memory material utility kernels exposed on `GardenTextureBaker` using `WorkerThreadPool::add_native_group_task` with deterministic fixed-order reduction and serial fallback (zero `FileAccess`/`DirAccess`/`OS::` calls). Split across `baker_material_utils.cpp`, `baker_skin_scatter_parse.cpp`, `baker_skin_scatter.cpp`, `baker_skin_weld_geom.cpp`, and `baker_skin_weld.cpp`.

GardenCore/baker/baker_material_utils.cpp, `round_to_byte_even`: Uses `std::nearbyint` to match C# `Math.Round` round-half-to-even semantics for `PaletteDecoder.BakeRow`.

GardenCore/baker/baker_material_utils.cpp, `reduce_cube_rows`: Sums per-row solid-angle accumulators in strict fixed `(face, row)` order so multithreaded and single-threaded `compute_cube_tint_v1` results match bit-for-bit.

GardenCore/baker/baker_skin_scatter_parse.cpp, `parse_scatter_header`: Uses caller-supplied `source_texels_per_mm` (defaulting to neutral `0.55 * width / 1024.0`); `albedo_path` is label-only and never inspected for path-name density heuristics.

GardenCore/baker/baker_hlod_layers_pack.cpp, `bake_hlod_layers_v1`: Pure in-memory HLOD layer mip-chain packer and BC compressor reusing `encode_mip_rgba8` and `baker_cpu_mip` (zero filesystem calls, no duplicated BC codecs). Dispatches mip levels and 4-row-aligned block strips (when `rdo_lambda == 0`) across `WorkerThreadPool` with a race-free per-task `std::vector<uint8_t>` status table and deterministic serial fallback. Validates dimensions, mip counts, overflow-safe byte sizes, finite floats, and `resize` results; returns `ok`, `error`, and per-layer `data`, `mip_dims`, `mip_offsets`, `mip_sizes`, `mip_count`, `block_count`, and `byte_size`.

GardenCore/baker/baker_anim_gpak.cpp, `execute_animation_batch_to_gpak_v1`: Pure in-memory animation batch packer bound as `GardenTextureBaker::pack_animation_batch_to_gpak_v1`. Compiles clip specs directly to Godot binary `RSRC` v6 `Animation` payloads via `baker_rsrc_writer` in parallel across `WorkerThreadPool` (zero `Ref<Animation>` / `ResourceSaver` / wave flush loop, zero game-data `FileAccess`/`DirAccess` reads), passes pre-built `bytes` entries straight through, validates empty/malformed/duplicate inputs strictly before writing, and delegates `.gpak` v1 emission directly to `execute_gpak_batch_v1`.

GardenCore/baker/baker_detail_mask.h, `bake_detail_mask_v1`: Pure in-memory terrain detail footprint column builder and binned mask rasterizer exposed as `GardenTextureBaker::bake_detail_mask_v1(const Dictionary &p_spec)`. Matches `FootprintColumns` Sutherland-Hodgman triangle clipping with `round_down_f32`/`round_up_f32` and `DetailMask.Rasterise` CSR binning, smoothstep falloff, and banker's rounding across `WorkerThreadPool` mesh and row-band tasks (zero `FileAccess`/`DirAccess`/`OS` calls). `compute_reach_bounds` expands local bounds by `(margin + falloff) / scale` before transforming through the inverse basis (plus a `1.0` world pad) so reach bounds stay conservative for any positive `scale` and invertible affine transform (avoiding the fixed world-space pad underestimate when `scale < 1` or under anisotropic/sheared transforms).

GardenCore/baker/baker_terrain_lod_pages.cpp, `bake_terrain_lod_pages_v1`: Pure in-memory, multithreaded terrain LOD page baker matching `TerrainPageBaker.Bake` (dense and horizon-ring sparse height pages with 2-texel apron, bounds, geometric error, and 16-hex SHA-256 content hashes), `TerrainColourBaker.Bake` (sRGB/angle and FarSurface 33x33 RGBA8 pages with separable `(1, 2, 1)` tent mip filtering), and `WorldspaceTerrainLod.BakeLodNoise` (matching square BC1/BC3 DDS validation and parallel per-mip noise mean computation). Zero filesystem calls; dispatches via `WorkerThreadPool::add_native_group_task` with serial fallback when unavailable or nested.

GardenCore/baker/baker_hex_fft.cpp, `hex_fft2`, at `const double scale = 1.0 / static_cast<double>(total);`: Ports OpenCw NormalToHeight.Fft2Core (C# reference). The inverse divides by width*height once at the end, as the C# does. The old lattice path (baker_hex_tiling.cpp fft_2d) divided by n per axis, which rounds differently by ulps.

GardenCore/baker/baker_hex_fft.cpp, `fft_1d`, at `const double wr = cos_t[k * step]`: Twiddles come from a cos/sin table built as 2*pi*k/n, not from a running product. The running product drifts by ulps and breaks bit parity with the C# reference.

GardenCore/baker/baker_hex_fields.cpp, `shrink_dims`, at `factor = std::min(factor, std::min(p_w, p_h));`: Ports Fo4HexTiling.Shrink. It differs from the old compute_pow2_downsample_factor only when max_side is not a power of two. A factor that does not divide both sides is rejected with ERR_INVALID_PARAMETER: the C# reference then indexes past its grid (row = (r / factor) * w reaches the grid size), and the C++ port would write out of bounds instead.

GardenCore/baker/baker_hex_fields.cpp, `hex_slope_field`, at `if (nz <= HEX_MIN_NZ) {`: Ports Fo4HexTiling.SlopeField. Pixels with nz at or below NormalToHeight.MinNz (0.05) are skipped, as in C#.

GardenCore/baker/baker_hex_fields.cpp, `hex_albedo_field`, at `(0.2126 * px[o + 0] + 0.7152 * px[o + 1] + 0.0722 * px[o + 2]) / 255.0`: Ports Fo4HexTiling.AlbedoField luminance weights. The sum order matches C#.

GardenCore/baker/baker_hex_fields.cpp, `hex_normal_field`, at `r_out.grid = measure_hex_joints(`: Joints run on the normal map after the slope field, only when the field is not flat and slab_grids is on. measure_hex_joints reads RGBA at a 4-byte stride, so bpp != 4 input is repacked with R and G only; B and A are not read.

GardenCore/baker/baker_hex_fields.cpp, `correlate_fields`, at `re[i] /= r0;`: Ports Fo4HexTiling.Correlate. There is no r0 guard because the C# has none; r0 is above zero whenever a channel passes the variance gate.

GardenCore/baker/baker_hex_fields.cpp, `wrap_ratio`, at `if (!p_differenced) {`: Ports Fo4HexTiling.WrapRatio. Undifferenced fields compare the wrap-around edge with the next sample; differenced fields use the raw values.

GardenCore/baker/baker_hex_fields.h, `HexChannel::at`: Bilinear wrap sample, moved unchanged from baker_hex_tiling.cpp.

GardenCore/baker/baker_hex_fields.h, `HexChannel::far_max`: Moved unchanged from baker_hex_tiling.cpp.

GardenCore/baker/baker_hex_tiling.cpp, `parse_hex_job_spec` (max_side line): max_side is rounded down to a power of two with `floor_pow2`. A non-power-of-two value gave no lattice (PR 210 review finding A-F1). Production always passes 256, so only direct baker callers were affected.

GardenCore/baker/baker_gi_emission.cpp, `emission_whole_moments`, at `bool emission_whole_moments(const uint8_t *p_rgba8, int64_t p_rgba8_size, int p_width, int p_height, double r_moments[6]) {`: Mirrors the C# EmissionFootprint.Whole loop. Each texel is converted to float first and summed in double, in the same order, so the output is bit-identical to C# (checked on 500 random images).

GardenCore/baker/baker_gi_emission.cpp, `linear_byte_table`, at `const float *linear_byte_table() {`: Table built in double and narrowed to float, the same as C# BuildLinear. Srgb.ToLinear uses std::pow here and Math.Pow in C#; the 256 values matched in the check.

GardenCore/baker/garden_texture_baker_emission.cpp, `GardenTextureBaker::emission_whole_moments`, at `PackedFloat64Array GardenTextureBaker::emission_whole_moments(const PackedByteArray &p_rgba, int p_width, int p_height) {`: Thin binding. Returns an empty array when the core rejects the input, so the C# caller can fall back to its own path.

GardenCore/baker/baker_gi_tone.cpp, `tone_from_rgba8`, at `bool tone_from_rgba8(const ToneRequest &p_request, ToneDownsample &r_out) {`: Mirrors C# HlodToneTexture.FromRgba8. Inputs are grouped in ToneRequest (baker_gi_tone.h) to keep the parameter count under the spaghetti guard limit. Not the same as baker_nif_gi.h accumulate_tone_mean, which samples a mesh triangle by triangle, so it could not be reused. The alpha threshold is computed in float first, as in C#. Bit-identical to C# on 300 random images (checked in a standalone harness).

GardenCore/baker/baker_gi_tone.cpp, `tone_opacity_remap_rgba8`, at `void tone_opacity_remap_rgba8(uint8_t *p_rgba8, int64_t p_rgba8_size, float p_low, float p_high) {`: Mirrors C# GiAlbedo.Opacity. Math.Round ties-to-even is kept with std::nearbyint. Bit-identical to C# on 300 random buffers.

GardenCore/baker/baker_gi_tone.cpp, `srgb_to_linear_float`, at `float srgb_to_linear_float(float p_c) {`: Float sRGB formula used by the HLOD byte table (PackedMipChain.SrgbToLinear), which differs from the double table used by emission.

GardenCore/baker/garden_texture_baker_gi_tone.cpp, `GardenTextureBaker::tone_from_rgba8`, at `Dictionary GardenTextureBaker::tone_from_rgba8(` and `GardenTextureBaker::tone_opacity_remap_rgba8`, at `PackedByteArray GardenTextureBaker::tone_opacity_remap_rgba8(const PackedByteArray &p_rgba, float p_low, float p_high) {`: Thin bindings. Return an empty Dictionary or the input copy only through the core functions above.

GardenCore/baker/baker_spec_tint.h, `bake_spec_tint_group`: Port of OpenCw.World/Materials/Baking/SpecularTintCompositor.cs Compose and EncodeSpecular, used by Build/MaterialsBuild/CubemapBake.cs ComputeGroup. The C# path stays in place until the GE bridge switch lands.

GardenCore/baker/baker_spec_tint.h, `spec_full_layer`: Port of CubemapBake.cs FullLayer: each smoothness value times one diffuse weight per channel, stored w * h * 3.

GardenCore/baker/baker_spec_tint.cpp, `bake_spec_tint_group`: Compose stays single-threaded per group so the float summation order matches C#. Parallelism comes from the caller running groups concurrently.

GardenCore/baker/baker_spec_tint.cpp, `rasterise`: Rasterises every part into the tile in part order. Each texel's owned/tint sums accumulate in that same order, so the output is byte-identical to SpecularTintCompositor.Compose.

GardenCore/baker/garden_texture_baker_spec_tint.cpp, `spec_tint_parts_from`: Reads the part Dictionaries. A missing or wrong-length uv_scale, uv_offset, tint or diffuse_weight falls back to the struct default (diffuse_weight missing means no diffuse weight, like a null C# array).

GardenCore/baker/garden_texture_baker_spec_tint.cpp, `GardenTextureBaker::spec_tint_group`: Returns {ok, spec, smoothness, diffuse_layers, guard}. ok is false on a bad size or when the core reports a mismatch; the other keys are then absent.

GardenCore/baker/tests/test_garden_spec_tint.h, `TEST_CASE`: Checks the smoothness divide, a uniform-tile output, and the full-layer multiply. Byte-identical proof against the C# path is not in this suite: it was run as a standalone harness over 3000 seeded cases (UNVERIFIED in CI; kept outside the repo).

## PR 207 review fixes (spec tint)

GardenCore/baker/garden_texture_baker_spec_tint.cpp, `GardenTextureBaker::spec_tint_group`: Checks every packed-array resize result before copying (CodeRabbit F8, the blocking finding), and sizes buffers as int64_t (F7). The RGBA shape check compares pixel counts so width * height * 4 cannot overflow int64 (F6).

GardenCore/baker/baker_spec_tint.cpp, `strip`: Picks the sliver texel from the strip centre instead of always taking the last row (F1).

GardenCore/baker/baker_spec_tint.cpp, `touch_edges`: Strip reach follows the triangle's own largest coordinate, so finite out-of-range UVs keep their clamp coverage. The fixed BIG = 1e9 reach dropped coverage beyond 1e9 (F2).

GardenCore/baker/baker_spec_tint.cpp, `rasterise`: Clamps the bounding box to the window in double before converting to int, so huge finite bounds cannot overflow the int conversion (F3).

GardenCore/baker/baker_spec_tint.cpp, `strip` and `rasterise`: Coverage writes use int64_t offsets, so large images cannot overflow the int index (F4).

GardenCore/baker/baker_spec_tint.cpp, `bake_spec_tint_group`: Rejects a peak that is not finite or not positive, because it cannot scale the spec encoding (F5).

## PR 207 review fix F5 (spec encode)

GardenCore/baker/baker_spec_tint.cpp, `finish_spec`: Returns false when a computed RGB value is not finite, so the byte encode never sees NaN or infinity. `bake_spec_tint_group` returns false in that case (CodeRabbit F5).

GardenCore/doc_classes/GardenTextureBaker.xml, `GardenTextureBaker`: Adds class reference entries for bake_hlod_layers_batch, bake_npc_rigs_batch, bake_worldspace_cells_batch, select_hlod_nodes_batch, select_quadtree_lod_batch and step_cloth_chains_batch (sonnet F1). These were bound on main without docs. Descriptions are written from the wrappers and signatures only.

## Air pocket finder port (#4242)

GardenCore/baker/baker_air_pockets_core.cpp, `find_air_pockets`: Port of AirPocketFinder.Find in opencw/OpenCw.World/Lighting/ProbePlanning/AirPockets.cs, kept free of engine headers so it can be compiled and diffed outside the engine. Float and double math follow the C# order; the voxel hash and the pocket numbers were diffed against the C# output on nine fixed scenes (rooms, yawed room, sloped ground, glass wall, random soup) with the voxel hash identical and pocket values within 1e-7 relative.

GardenCore/baker/baker_air_pockets_core.cpp, `voxelize`: Parallel by z slab, each slab scans every triangle box. Workers never write the same cell, so the result equals the serial pass. The C# parallel loop wrote the same byte from several threads.

GardenCore/baker/baker_air_pockets_core.cpp, `GroundGrid::height_at`: Reproduces GroundOcclusion.Surface(heights, ...).Point.Y for the (quads + 1)^2 grid, first index major, so ExteriorPockets can pass its height grid instead of a delegate.

GardenCore/baker/baker_air_pockets_core.cpp, `fit_wall`: Reuses the ground occlusion flat BVH built without SAH splits, matching the OcclusionBvh default the pocket finder used. `BvhTri::transmissive` was added to that BVH so `blocked` can tell glass from alpha-tested geometry.

GardenCore/baker/baker_air_pockets.cpp, `make_parallel`: Returns an empty ParallelFor (serial) when called from inside a WorkerThreadPool task, the same guard bake_ground_occlusion_v1 uses, so worldspace compile workers do not nest groups.
