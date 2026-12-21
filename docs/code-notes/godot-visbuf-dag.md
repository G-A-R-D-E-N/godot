# VisBuf Cluster-DAG Continuous LOD

## `servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h` (`RendererRD::VisbufClusterDag`)
- `VisbufClusterDag` is intentionally separate from `servers/rendering/vgeo/meshlet_dag_builder.h`: it operates directly on runtime `VisbufResidentVertexGpu` vertex buffers to emit 64-vertex / 124-triangle clusters with 96-byte `VisbufMeshletDescGpu` shared parent group bounds/errors consumed by `vgeo_classify.glsl` during live VisBuf rendering, whereas `meshlet_dag_builder` targets the offline asset DAG format.
