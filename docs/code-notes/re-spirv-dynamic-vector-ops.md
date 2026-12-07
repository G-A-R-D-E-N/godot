# re-spirv: dynamic vector ops

Anchors: `thirdparty/re-spirv/re-spirv.cpp:respv::SpvIsSupported`, `thirdparty/re-spirv/re-spirv.cpp:respv::SpvHasOperands`, `thirdparty/re-spirv/re-spirv.cpp:respv::Shader::process`.

- `respv::SpvIsSupported` accepts `OpVectorExtractDynamic` and `OpVectorInsertDynamic`. Before this, any shader that indexed a vector with a runtime index was refused, so `RenderingDeviceDriverVulkan` skipped the specialization-constant optimization and the driver compiled the full unspecialized SPIR-V. Garden boots printed `OpVectorExtractDynamic is not supported yet.` once per shader module (about 100 lines per boot).
- `respv::SpvHasOperands`: extract is `(vector, index)` (start 3, count 2); insert is `(vector, component, index)` (start 3, count 3). Neither op has side effects, and `optimizerEvaluateResult` already treats ops it cannot fold as variables, so no evaluator case is needed.
- `respv::Shader::process` reports each still-unsupported opcode (the ray query family) once per process through a 64K-bit atomic bitset, instead of once per shader; the shader is still refused and Godot falls back to the unoptimized module.
- Test: a standalone harness builds a compute shader with both ops plus a spec constant; it parses, the spec constant folds, and both ops and their stores survive optimization. The unpatched file refuses the same shader with the old message.
