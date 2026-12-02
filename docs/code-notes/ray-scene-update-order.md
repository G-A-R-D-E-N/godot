# Ray scene: stable instance order, one room-grid read, sized assembly

### `servers/rendering/renderer_rd/environment/ray_scene.cpp`

#### RayScene::update: instance order

- The cull hands `update` its ray scene instances in the order of the scenario's `instance_data` array
  (`renderer_scene_cull.cpp`, the membership test in the cull loop).
- That order is not stable. `RendererSceneCull::_unpair_instance` moves the array's last instance into the freed slot,
  and a re-paired instance is appended at the end. So hiding, showing, adding or removing any instance in the scenario,
  even far outside the ray region, can move an instance that is inside the region.
- `update` hashes its `Instance` records in loop order into the instance signature. It also hands out material offsets,
  BVH primitive indices and emitter order in that same loop order.
- A pure reorder therefore read as a new scene, which meant a full TLAS rebuild, an emitter rebuild and a room-grid
  refresh. Charles at night: 291 of 353 rebuilds had the same instance count and no change on any tracked field.
- `update` now copies the instances into `sorted_instances` and sorts it by the geometry instance pointer before both
  loops. That pointer is already the instance's identity in `GISceneTracker::member_key` and in the dirty feed.
- The same set now gives the same order and the same signature. A real change (add, remove, move, mesh or material)
  still changes the signature.
- `sorted_instances` is a member, so its capacity is kept and the copy does not allocate each frame.

#### RayScene::_refresh_emitter_room_grid: one read per grid

- Every emitter rebuild used to call `TextureStorage::texture_2d_get` on the `ray_room_grid` global. When it works, that
  is a GPU readback. Outdoors, where the game publishes no grid (`RayRoomGrid.Publish`, rooms=0), it fails and logs
  `Parameter "tex" is null` every time.
- The read is now kept by grid RID and `ray_room_grid_origin_size`. It runs again only when either one changes, and the
  grid it found, valid or not, stays until then.
- The game makes a new `ImageTexture` for every publish, so new content always comes with a new RID.
- `RayScene::_poll_room_grid` marks the emitters dirty on an RID change, and now also on an origin-only change.
  `RayRoomGrid.Publish` sets the texture and the origin in two calls. If an update falls between them, the emitters
  rebuild with the new RID and the old origin, and the next poll catches the origin.

#### RayScene::_assemble: sized arrays

- The meshes are deduplicated first, and the node, triangle and UV totals are summed. `blas_nodes`, `triangles` and the
  local `triangle_uvs` are reserved to those totals before the copy.
- `triangle_uvs` used to grow step by step on every assembly (LocalVector grows by 1.5x): a fresh array each time, with
  up to 1.5 times the final size briefly held. That reserve is where nwcharles4 ran out of memory.
- Within one call, mesh order and contents are unchanged. The mesh list now arrives in pointer order, so offsets differ
  from builds made before the sort.
- The pointer order is the same for a set within one run, not between runs. It decides which instances survive the
  hardware instance cap and the emitter cap. The cull's per-thread merge was never ordered either.
