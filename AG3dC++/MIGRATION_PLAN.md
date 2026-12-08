# Migration Plan

## Modules

- Module #1: World Streaming & 500+ Buildings Support (SpatialOctree, WorldStreamer)
- Module #2: Player Locomotion, Ragdoll & IK (PlayerController, ActiveRagdoll)
- Module #3: 3D Asset Import, Per-Part Materials & Triangle Collision (ModelImporter, MaterialSystem, .agmat sidecar)
- Module #4: Chunked World-Partition Terrain, Coastline & Road Flattening (TerrainSystem, CoastlineBuilder)
- Module #5: Photorealistic Shaders & Weathering (Terrain.hlsl, PhotorealWeathering.hlsl)
- Module #6: Procedural Animation Generator (Humans & Quadrupeds) (ProceduralAnimator)
- Module #7: Two-Stage Prop Destruction & GTA-Style Mission Director (PropDestruction, MissionDirector)
- Module #8: Audio Engine & Acoustic Raycast (SoundManager, miniaudio, .wav/.mp3/.ogg)
- Module #9: Interiors, Live World Map & Trailer Creator (InteractiveWorldMap, TrailerCreator)
- Module #10: Engine Settings, Project Packaging & Hotkeys (EngineSettings, ProjectSerializer)
- Module #11: ENGINE_DOCS.md — Complete API reference manual
- Module #12: Renderer — DirectX 12 viewport, debug line batcher, shader PSO helpers
- Module #13: Rockstar Camera — third-person orbit with velocity lag, collision pull-in, dynamic FOV
- Module #14: ProjectSerializer — .agproj binary archive packaging all project data

## Build Status

- **`hybrid_engine.exe`**: ✅ Compiles successfully with all modules linked
- **All 21 CMake targets**: ✅ Build without errors (20 libs + 1 executable)
- **`ctest --test-dir build -C Release`**: 11/12 test suites pass
  - ragdoll_tests: Known PBD energy accumulation limitation (13/17 assertions fail after ~frame 2-3)
  - All other suites: ✅ Pass
- **New systems compiled**: ModelImporter, Assets, TerrainSystem, PropDestruction, Audio (SoundManager, miniaudio wrapper), ProceduralAnimator, InteractiveWorldMap, HLSL shaders (Terrain.hlsl, PhotorealWeathering.hlsl), EngineSettings, RockstarCamera, ProjectSerializer, Renderer (DX12 device + debug line batcher), TrailerCreator (conceptual stub), TrailerCreator (conceptual stub)