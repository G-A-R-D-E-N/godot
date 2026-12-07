# RayScene: idle skip and skinned refit cadence

Anchors: `servers/rendering/renderer_rd/environment/ray_scene.cpp:RayScene::update`, `servers/rendering/renderer_rd/environment/ray_accel.cpp:RayAccel::update_skinned`, `servers/rendering/rendering_server.cpp`.

- `RayScene::update`: returns early after `_backend_tick` when neither `_settings_need()`, `rtgi/enabled`, nor the dirty feed is active. Previously, enabling DDGI or direct shadows once latched `RayScene::needed` for the rest of the process and kept rebuilding BLAS/TLAS even after switching back to a non-ray tier.
- `RayScene::update`: sets `skinned_cap = 0` when no pass that traces dynamic hits is enabled (`rtgi/enabled`, `direct/enabled`, traced `ssgi/backend == 1`, or stochastic `ssr/backend == 2`). DDGI probe/surfel rays pass through skinned instances.
- `RayAccel::update_skinned` + `rendering/global_illumination/ray_scene/skinned_refit_interval` (default `2`): refits an already-built skinned BLAS at most once every `skinned_refit_interval` frames when a surface deformed since `last_refit_frame`, instead of triggering a full 1000+ instance `tlas_build` on every idle animation frame.
