# DDGI specular fill along the reflected lobe

#### servers/rendering/renderer_rd/shaders/environment/gi.glsl:process_gi

- The DDGI fill of indirect specular (`reflection_light`, read by the forward pass as `buffer_reflection` and mixed in
  with `gi_fill_alpha`) used to be the irradiance along the surface normal, the same value as the diffuse term. On a
  rough floor that is the light from the ceiling, whatever the camera looks at.
- With `rendering/global_illumination/ddgi/specular_fill_lobe` on (default), pixels rougher than 0.5 read
  `ddgi_sample_radiance` along `normalize(mix(reflect(-view, N), N, roughness * roughness))`, the bend the forward sky
  lookup uses, and clamp the result at 0 (the 0.25 sharpen can go negative). Alpha stays coverage times
  `smoothstep(0.5, 1.0, roughness)`; coverage does not depend on the lookup direction, so the alpha is unchanged and
  there is no seam at 0.5.
- Reason: game floors are mostly rough (median 0.683, 44 % of floor maps at or above 0.7). Stochastic SSR fades out from
  0.7 to 0.8 and the ray-traced fill stops at 0.7 (High) or 0.8 (Reference), so above that the fill is the only
  view-dependent term left besides reflection probes.
- Cost: one more probe-grid walk for pixels rougher than 0.5.
- Not covered: a back-facing pixel seen exactly along -N at roughness 0.7071 normalizes a zero vector.

#### servers/rendering/renderer_rd/environment/ddgi.h:DDGI::UBO

- `specular_lobe` takes the first float of the old `pad[3]` (std140 offset 324, after `change_threshold`), so the UBO
  stays 336 bytes and no earlier offset moves. `fill_ubo` runs every frame, so the setting applies at runtime.
