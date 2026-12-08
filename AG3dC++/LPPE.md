# LPPE

LPPE (Less Pixels Per Edge) is AG3D's CPU-side clustered mesh LOD prototype.
It builds progressively coarser levels using deterministic vertex clustering.
Position, UV, and normal buckets are kept separate to reduce texture and hard
normal seam damage; collapsed and degenerate triangles are removed. Each level
is split into bounded triangle clusters with local bounds and edge lengths.

`LPPEMesh::SelectLevel` chooses the coarsest level whose measured vertex
displacement estimate stays within the requested screen-space pixel error.
The error estimate also accounts for the longest edge of triangles removed by
collapsing. It is an approximation, not a formal Hausdorff-distance guarantee.

Build an LPPE mesh from CPU geometry in a loaded `ModelHierarchy` with
`LPPEBuilder::BuildFromModelHierarchy`. `LPPEBuildSettings` controls cluster
size, number of levels, and simplification scale. On Windows, CMake exposes
the `ag3d_lppe` static library and `lppe_tests` test target.

`LPPEGpuMesh::Upload` creates D3D12 upload-heap vertex/index buffers, and
`DrawLevel` records indexed draws for the clusters in a selected LOD. Bind the
engine's graphics root signature and pipeline state before calling it; use its
optional per-cluster callback to bind material constants. Upload-heap geometry
is an initial compatibility path, not the final high-throughput default-heap/
async-copy streaming design.

The prototype does not yet provide GPU/occlusion culling, mesh shaders, or a
production streaming pipeline.
