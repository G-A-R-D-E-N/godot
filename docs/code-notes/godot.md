# Godot code notes

### `servers/rendering/renderer_rd/shader_rd.cpp:ShaderRD::version_free`

The separately allocated mutex stays locked through version destruction. Save its pointer before freeing the RID so unlocking and deleting it never reads the destroyed version.

### `servers/rendering/renderer_rd/environment/sky.cpp:SkyRD::setup_sky` and `SkyRD::update_res_buffers`

Both light arrays start zeroed. After each upload, the swap leaves the uploaded lights in `last_frame_directional_lights`. Unchanged frames keep that array in place. Half-resolution rendering compares it with the previous draw stored in `half_res_temporal`.

### `drivers/vulkan/vulkan_dxgi_present.cpp:VulkanDxgiPresent::~VulkanDxgiPresent`

Failed initialization and normal shutdown both destroy the presenter. Destroying `Data` releases its COM references before the presenter unloads D3D11 and DXGI.

### `modules/mono/glue/GodotSharp/GodotSharp/Core/DisposablesTracker.cs:OnGodotShuttingDownImpl`

Shutdown closes native-finalizer admission after the initial drain, retains tracked wrappers through the sweep, and waits for admitted native calls before teardown. Replacements created synchronously by an admitted finalizer remain pending until that call returns. Registrations made by unrelated threads after the final tracker snapshot are not covered; the previous snapshot-based sweep had the same limitation. A permanently stalled disposal owner or admitted native call can prevent shutdown from finishing because returning while it can still touch native state would be unsafe.

### `modules/mono/glue/GodotSharp/GodotSharp/Core/GodotObject.base.cs:DisposeOwned`

When a finalizer has already entered an override but reaches base disposal after admission closes, the shutdown owner completes the deferred native release without invoking that override a second time. This follows finalizer semantics: an override's `disposing == true` branch is not called for an object already being finalized. The finalizer override can observe a nonzero native pointer after its deferred base call returns; the native owner remains held until the shutdown sweep completes the release.

### `servers/rendering/renderer_rd/environment/ray_scene.cpp:RayScene::_alpha_entry`

For inverted opacity ranges, a cutoff below zero discards every texel, while a cutoff at or above one retains every texel. Forward ranges use the opposite boundaries; a cutoff exactly at one can still retain the maximum-alpha texel.

### `servers/rendering/renderer_rd/environment/ray_scene_alpha.cpp:RayAlphaStore::update`

Alpha-layer source changes are detected by comparing the RD texture, dimensions, and CPU-update version separately. Each change receives a fresh revision so its coverage and far mip are refilled without relying on overlapping packed fields. Externally writable sources receive a new observation revision when requested by a view.

### `servers/rendering/renderer_rd/storage_rd/texture_storage.cpp:TextureStorage::_texture_2d_update`

CPU uploads advance the backing texture's content version even when the upload is made through a proxy. Version reads follow proxy chains so sibling aliases observe the same update. GPU-written content is not covered by this CPU-upload counter.

### `servers/rendering/renderer_rd/storage_rd/texture_storage.cpp:TextureStorage::texture_drawable_blit_rect`

Drawable blits advance the backing textures' content versions after the draw is submitted, so later ray-alpha cache updates refill changed targets. Render targets and externally written RD textures need separate invalidation.

### `servers/rendering/renderer_rd/storage_rd/texture_storage.cpp:TextureStorage::texture_has_external_writes`

A rendering-device texture supplied by a caller, a render target, or a texture whose mutable device handle was exported may change without a `TextureStorage` upload. Internal texture lookups do not mark a texture externally writable. Proxy queries follow the backing texture. The alpha cache must refresh these sources at each sampling point; externally submitted writes must be synchronized with rendering.

### `servers/rendering/renderer_rd/environment/ray_scene_alpha.cpp:RayAlphaStore::update`

Externally writable alpha sources receive a new observation revision at each ray-scene update, including repeated views in one frame. A rotating fill plan reserves near and required far work together, while retaining the per-frame texel budget across views. Only dynamic sources requested by the current view when alpha testing is enabled consume that budget. The first requested job can exceed the budget to ensure progress; later views may remain pending when the shared budget is exhausted. Sources that cannot be refreshed remain pending rather than publishing an old mask. `ray_scene_alpha.cpp:RayAlphaStore::update` pauses fill scheduling without advancing its cursor if primary texture allocation fails; fallback allocation is attempted and table synchronization continues.

### `servers/rendering/renderer_rd/environment/ray_scene.cpp:RayScene::update`

`RayScene::update` incorporates the alpha table into the scene tracker after refresh scheduling, so far-state and density changes are reflected in the same update that publishes them to rendering. Ready alpha layers also contribute their fill revision, including when far mode is off; pending layers contribute no revision. Externally writable sources can therefore advance the scene epoch on every serviced view even if their pixels happen to be unchanged.

### `servers/rendering/renderer_rd/storage_rd/texture_storage.cpp:TextureStorage::texture_replace_compatible`

`texture_storage.cpp:TextureStorage::texture_replace` and `TextureStorage::texture_replace_compatible` advance the target texture content version after adopting a replacement, even if the device texture identity happens to match. Successful 3D uploads also advance the backing content version.

### `servers/rendering/renderer_rd/environment/direct_shadows.cpp:DirectShadows::get_history`

Quarter resolve produces a full-resolution history guide in addition to its block guides. Each resolved pixel records its own depth and normal, including coherent blocks whose lighting is broadcast, so the direct resampler can safely reuse Quarter output when switching modes. Empty, sky and out-of-region pixels have an invalid guide. This adds eight bytes per pixel and one guide write per resolved pixel; the current change still needs GPU validation for odd sizes, both resolve settings, resize and disocclusion.

## GardenCore/terrain/terrain_lod.cpp — GardenTerrainLod::prepare_v1 and visible_v1

A cover belongs to one instance. Preparation uses the complete ordered cover for edge tests, including tiles outside the current frustum. External cells must be clipped to the tree by the caller. Between selections only plane coefficients cross the input boundary. The methods use double precision in source world units.

## `GardenCore/baker/baker_cloth_batch.cpp:run_chain_job`

The actor supplies a frame step count and a per-step delta. The batch repeats the existing chain-level clamp and substep schedule for each frame step. Chains run independently and return results in input order.

### `GardenCore/baker/baker_cloth_batch.cpp:step_substep`

When a job has wind time, the solver uses positional wind from the managed `ClothCollisionMath.EvaluateWindAt` formula. Capsule resolution follows the managed finite-input checks, centerline fallback normal, and tangential friction. The capsule friction array is optional and defaults to zero per capsule.

Non-finite blend weights use the animation fallback and skip capsule correction.

### `GardenCore/baker/baker_cloth_batch.cpp:parse_chain_job`

Non-finite positional wind settings use the same defaults as omitted settings.

### `GardenCore/baker/garden_texture_baker.cpp:GardenTextureBaker::_bind_methods`

The versioned method gives the actor a capability check for positional wind, capsule friction and repeated steps. Older callers can use the original method name.

### `GardenCore/baker/tests/test_cloth_and_lod_select.h`

The repeated-step fixture uses managed `ClothChainState.Step` as its reference, with two steps of 21 ms at the same wind time. It checks the final positions within one micrometre and velocities within 0.1 mm/s, and checks exact agreement between serial and parallel batch dispatch.

### `baker_lod_select.cpp:view_cone_sees`

Below 90 degrees the forward projection is compared against the tangent distance, as the managed HLOD view cone does, so the native and managed selectors pick the same tiles.

### `directional_shadow_static_cache.h:DirectionalCascadeCache::covers_light_shape`

A cached cascade's extents include the soft-shadow expansion for one angular size. While the cache is active the angle is rounded up to `SOFT_ANGLE_STEP`, so a slowly growing sun redraws once per step instead of every frame. A larger footprint stays usable for a smaller angle. A pancake size change always redraws.

### `render_forward_clustered.cpp:RenderForwardClustered::_render_scene` sky motion for TAA

Without a motion pass the sky draw writes no velocity. Before the TAA resolve, `MotionVectorsStore` fills only the pixels at cleared depth, using camera rotation and projection without translation. It runs after the MSAA velocity resolve, which would otherwise overwrite it.

### `render_forward_clustered.cpp:RenderForwardClustered::_update_volumetric_fog` partial allocation

The fog buffers are stored on the render buffers only when every texture was created. A failed allocation leaves volumetric fog off for that frame and it is tried again on the next one.
