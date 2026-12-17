# `G-A-R-D-E-N/godot` Upstream Patches & Rebase Ledger

**Last Updated:** 2026-12-17  
**Engine Base:** Godot `4.9.0-dev` (upstream merge-base `f2547cfeeaad81e43a4537c58ee5b27f2eaa19d7`)

All self-contained Garden subsystems now live under top-level `GardenCore/` (consolidated across PRs #169, #171, #172, #173, and the `gi_stack` consolidation):

- `GardenCore/gpak/` — `.gpak` v1 archive reader/writer/pack-source + unit tests
- `GardenCore/baker/` — GPU/CPU texture baking, native asset converters (BA2/DDS/Hex/OpenPBR/NIF/Audio/Anim/Scene/RSRC/Radicle ABI), scenery/HLOD/proxy/impostor/AO/skin-tint baking + shaders + tests
- `GardenCore/fx/` — GPU particle/FX simulation server & instances
- `GardenCore/media/` — Participating volumetric media renderer & server
- `GardenCore/rendering/` — `gnmp2/`, `pt_denoiser/`, `post_fx/` (CAS + Local Exposure), `gi_stack/` (`ray_scene*`, `ray_accel*`, `ray_omm*`, `ddgi*`, `rtgi*`, `gi_compositor*`; `sharc_cache*`, `surfel_gi*`, and `direct_*` follow in PR 4c), `gi_restir/`, `gi_restir_di/`, `garden_render_hooks.h`, and `tests/`
- `GardenCore/doc_classes/` — XML class documentation for Garden-owned classes

Everything remaining outside `GardenCore/` is either an **upstreamable bugfix/perf patch** or **thin engine API / shader / editor glue** that directly touches upstream Godot classes.

---

## 1. Upstreamable Bugfixes & Performance Patches

When rebasing onto a newer `godotengine/godot` commit, check whether upstream has landed an equivalent fix — if so, drop the local patch cleanly.

| Area | Files | Summary |
|---|---|---|
| **Mono / C# Shutdown & Finalizer Safety** | `modules/mono/csharp_script.{h,cpp}`, `modules/mono/glue/runtime_interop.cpp`, `modules/mono/glue/GodotSharp/.../{DisposablesTracker,GodotObject.base,ScriptManagerBridge,Array,Dictionary,NodePath,StringName,Variant}.cs`, `tests/mono_shutdown_tracker/` | Thread-safe `SafeFlag inited`, `mono_object_finalizing()`, `DisposablesTracker.ShuttingDown` gate, `_disposeOwner`/`_disposeCompleted` synchronization, and zombie-binding prevention during shutdown. |
| **ResourceLoader & Cache Lifetime Hardening** | `core/io/resource_loader.{h,cpp}`, `core/io/resource.cpp`, `core/io/resource_format_binary.cpp`, `servers/debugger/servers_debugger.cpp`, `editor/dependency_editor.cpp`, `tests/core/io/test_resource_loader_lifetime.cpp` | `ThreadLoadTask` child-task lifetime tracking, load-task mutex safety, `ResourceCache::get_ref()` race fixes, RSCC Zstd 256 KiB block size. |
| **Core Concurrency & Micro-Fixes** | `core/object/{object.{h,cpp},message_queue.cpp,worker_thread_pool.cpp}`, `core/templates/{command_queue_mt.h,hashfuncs.{h,cpp}}`, `core/string/ustring.cpp`, `core/variant/variant.cpp`, `core/io/file_access_pack.{h,cpp}`, `servers/audio/audio_server.cpp` | Lock-order fix in `command_queue_mt.h`, `WorkerThreadPool` wake on `RUNLEVEL_PRE_EXIT_LANGUAGES`, `size_t` Murmur3 buffer length (overflow fix), `int64_t` recursive hash array lengths, backslash-to-slash drive path normalization, audio `FADE_OUT_TO_DELETION` retirement on shutdown. |
| **Windows Atomic Rename** | `drivers/windows/dir_access_windows.cpp` | `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING)` fallback to avoid rename races on Windows. |
| **Lazy ShaderRD Compilation** | `servers/rendering/renderer_rd/shader_rd.{h,cpp}`, `servers/rendering/renderer_rd/shader_rd_lazy.cpp`, `tests/servers/rendering/test_shader_rd_group_failure.cpp` | Per-variant lazy ShaderRD compilation, async background precompile, lock-ordering fix, and `creation_group_failed` tracking. |
| **RenderingDevice / RDG Fast-Paths & Caps** | `servers/rendering/rendering_device*.{h,cpp}`, `servers/rendering/rendering_device_graph*.{h,cpp}`, `servers/rendering/pipeline_cache_temps.h`, `servers/rendering/device_memory_budget.h`, `core/config/project_settings.cpp` | `VK_EXT_opacity_micromap` / Hardware SER / AS compaction & size query / `DRAW_INDIRECT_COUNT`, draw-list fast-paths, secondary command buffer graph integration, pipeline cache max-size cap & temp cleanup. |
| **Vulkan / D3D12 / Metal Drivers** | `drivers/vulkan/{rendering_device_driver_vulkan.{h,cpp},rendering_device_driver_vulkan_omm.cpp,vulkan_omm_types.h,vulkan_ser_types.h,vulkan_vma_reserve.{h,cpp},rendering_context_driver_vulkan.cpp}`, `drivers/{d3d12,metal}/rendering_device_driver_*.{h,cpp}` | Vulkan OMM, Hardware SER, VMA startup memory reservation, AS compaction, descriptor/VB bind fast-paths, `re-spirv` retained memory fix; virtual stubs on D3D12/Metal. |
| **Texture Streaming Non-Blocking** | `modules/texture_streaming/texture_streaming.{h,cpp}` | Removes blocking completion waits from `texture_configure_streaming` / `texture_update`. |
| **Thirdparty Patches & Libraries** | `thirdparty/{amd-cas,cortao}/`, `thirdparty/cvtt/patches/0002-bc7-unevaluated-rgb-endpoints.patch`, `thirdparty/misc/patches/r128-0001-uint32-overflow.patch`, `thirdparty/re-spirv/patches/0001-dynamic-vector-ops.patch`, `thirdparty/README.md`, `COPYRIGHT.txt` | AMD FidelityFX CAS, CORTAO LUTs, CVTT BC7 endpoint fix, `r128` overflow fix, `re-spirv` dynamic vector ops fix. |

---

## 2. Thin Upstream Engine API, Shader & Editor Glue

These files expose Garden features through Godot's built-in classes, shader language, Forward+ pipeline, and editor UI. Keep diffs minimal and guard all `GardenCore` symbol calls with `#ifdef MODULE_GARDENCORE_ENABLED`.

| Area | Key Files | Rebase Notes |
|---|---|---|
| **Scene & Resource API** | `scene/resources/{environment,camera_attributes,sky,streamed_texture,surface_tool,packed_scene}.*`, `scene/3d/{light_3d,lightmap_gi,collision_shape_3d,node_3d}.*`, `scene/main/viewport.*`, `scene/gui/tree.*`, `doc/classes/*.xml` | Adds Environment/CameraAttributes/Sky/DirectionalLight3D properties, GSTF v2 Zstd streamed textures, `SurfaceTool::simplify_with_attributes`, 24 `DEBUG_DRAW_*` modes, and fast-path `PackedScene::_instantiate()`. |
| **RenderingServer & Shader Language** | `servers/rendering/{rendering_server*,rendering_method.h,renderer_scene_cull.*,renderer_scene_render.*,renderer_viewport.*,gi_light_query.*,directional_shadow_static_cache.h,shader_compiler.*,shader_language.*,shader_preprocessor.cpp,shader_types.cpp}` | New `RenderingServer` methods, static directional shadow cache, `FLAG_NO_RASTER_SHADOW` / `FLAG_RAY_SCENE_*`, `GiLightQuery`, and spatial shader built-ins (`TEMPORAL_FRAME`, `SSS_RADIUS`, `INDIRECT_*`, `DISPLAY_EXPOSURE`, `DECAL_COVERAGE`, `hint_back_depth_texture`). |
| **RendererRD Wiring Hotspots** | `servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.{h,cpp}`, `renderer_scene_render_rd.{h,cpp}`, `renderer_compositor_rd.{h,cpp}`, `environment/{gi,fog,sky}.{h,cpp}`, `storage_rd/{light,mesh,material,texture,render_data_rd,render_scene_buffers_rd,render_scene_data_rd}.*`, `effects/{ss_effects,luminance,tone_mapper,taa,fsr2,debug_effects,bokeh_dof}.*` | All `GardenCore/rendering/` calls (`gnmp2`, `pt_denoiser`, `post_fx`, `gi_stack`, `gi_restir`, `gi_restir_di`, `media`) are guarded with `#ifdef MODULE_GARDENCORE_ENABLED`. Keep `environment/{gi_epochs.*,gi_provider.h,fog_ddgi.h,fog_precision.h}` thin as the shared interface boundary. |
| **Forward+ & Effects Shaders** | `servers/rendering/renderer_rd/shaders/forward_clustered/scene_forward_clustered*.glsl`, `shaders/environment/{gi,volumetric_fog*,sky,sky_sh}.glsl`, `shaders/effects/{gtao,cortao_*,screen_space_gi,screen_space_reflection*,tonemap*,taa_resolve,luminance_histogram,xegtao_inc}.glsl` | `scene_forward_clustered.glsl`, `gi.glsl`, `volumetric_fog_process.glsl`, and `screen_space_gi.glsl` include `GardenCore/rendering/gi_stack/shaders/*_inc.glsl` via relative paths (declared in each folder's `SCsub`). |
| **GLES3 & Dummy Backends** | `drivers/gles3/*`, `servers/rendering/dummy/*` | Virtual method stubs and AO/shader-builtin parity for non-RD backends. |
| **Editor & CI** | `editor/{node_3d_editor_viewport.*,resource_importer_shader_file.*,editor_file_system.cpp,shader_text_editor.cpp,theme_modern.cpp,scene_tree_*}`, `.github/workflows/garden-ci.yml`, `.github/CODEOWNERS` | Debug draw menu entries, `.glsl` `#include` MD5 reimport tracking, and Garden CI/CODEOWNERS rules. |

---

## 3. Rebase Verification Checklist

After syncing with upstream `godotengine/godot`, verify:

1. **Both module configurations build cleanly:**
   - Default (GardenCore enabled): `scons tests=yes`
   - GardenCore disabled (link-safety check): `scons module_GardenCore_enabled=no`
2. **Shader codegen & dependencies resolve:**
   - `scons -n tests=yes` (confirm `GardenCore/rendering/gi_stack/shaders/*.glsl.gen.h`, `gi_restir`, `gi_restir_di`, `media`, `post_fx`, `pt_denoiser`, and `servers/rendering/renderer_rd/shaders/` all resolve cleanly).
3. **Formatting & Python build scripts:**
   - `clang-format --dry-run --Werror` on all touched `.h`/`.cpp` files.
   - `python -m py_compile` on all touched `SCsub` / `config.py` / `*.py` files.
