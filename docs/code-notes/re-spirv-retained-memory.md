# Engine: re-spirv memory (G-A-R-D-E-N/godot)

## drivers/vulkan/rendering_device_driver_vulkan.h:ShaderInfo::respv_stage_code

Holds the smol-v bytes (or raw SPIR-V when the container is not smol-v packed) of every stage of a shader that has
specialization constants. It used to hold a parsed `respv::Shader`. Measured over a game shader cache, the parsed form is
about 4 MB per stage (17x the SPIR-V, 57x smol-v) and lived as long as the shader, one large cause of
New Game passing 30 GB. Not confirmed in game.

## drivers/vulkan/rendering_device_driver_vulkan.cpp:RenderingDeviceDriverVulkan::render_pipeline_create

Unpacks and parses per pipeline, then drops the result: about 10 ms per stage (worst 92 ms) on whichever thread creates the pipeline.
`smolv::Decode` is not checked because shader creation already decoded the same bytes. A failed parse or optimize falls back
to driver specialization constants. If parse time ever shows up in a profile, cache parsed shaders with a size cap; do not
go back to keeping all of them.
