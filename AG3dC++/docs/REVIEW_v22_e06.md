# REVIEW_v22_e06.md - Editor Round 5 Audit Report
# Based on dump1/2/3 analysis and B06 F1/F2 mapped-buffer findings

# Round 1: P1 Findings
## F1. Impl::Shutdown() never unmaps timestamp readback resources
- File: src\Editor\EditorApp.cpp
- Members: timestampReadback[kRenderTimestampSlots], timestampMapped[]
- Mapped at CreateRenderTimestamps (lines 11847-11852) and left mapped for process lifetime
- Shutdown unmaps many CBs but has NO cleanup for timestampReadback[]/timestampMapped[]
- Consequence: EditorApp::Shutdown() releases while still mapped -> debug-layer errors / potential heap corruption on exit (0xC0000374 class corruption)
- Fix: Add Unmap loop in Impl::Shutdown before Reset

## F2. EditorApp::Initialize failure path destroys Impl without Shutdown
- File: src\Editor\EditorApp.cpp, lines 13801-13812
- Failure after first CreateFrameConstants step destroys Impl with persistently mapped CBs still active
- Consequence: Startup failure tears down ~10 mapped buffers -> debug-layer errors / potential heap corruption
- Fix: Call m_impl->Shutdown() before m_impl.reset() in failure branch

# P2 Findings
## F4. Unguarded frameIndex array indexing in Render3D
- Lines 12223-12233, 13133, 13149 - no guard before array access
- Fix: Early return if frameIndex >= kFrameCount

## F5. GPU buffers freed immediately (not deferred) in scene-mutation paths
- NewScene(), LoadSceneFromPath(), DeleteSelected(), water rebuild paths
- Bypass the retiredTerrainMeshes deferral mechanism
- Fix: Route all mesh frees through retire(GpuMesh&) helper

## F6. First-chance VEH writes editor_crash.txt on every C++ exception
- CrashVectoredHandler at EditorMain.cpp 1347-1416
- SymInitialize(invade=TRUE) inside exception dispatch - deadlock risk
- Every C++ throw fabricates a crash file, failing tools\v22_verify.cmd gate
- Fix: Filter to fatal exception codes only in handler

## F7. CreateTexture caches failed textures and returns broken entry on retry
- Cache-hit returns pointer to texture with null resource and gpuHandle.ptr == 0
- Callers bind GPU handle 0 -> debug-layer error / undefined rendering
- Fix: Cache-hit returns resource ? found->second.get() : nullptr

# P3 Findings
## F8. Texture2D::uploadBuffer retained for texture lifetime after upload
- uploadBuffer ComPtr never Reset after upload completes
- Pins ~30-80 MB of upload heap permanently

## F9. Shared SRV ring allocator silently wraps over in-flight descriptors
- 1024-slot heap with cursor % capacity, no free list/exhaustion check
- At >1024 allocations, overwrites live descriptors including ImGui font atlas

## F12. EditorWorkspace.h content browser can throw out of the UI thread
- fs::directory_iterator without error_code overload
- Access-denied or race-removed directory throws filesystem_error

# P4 Findings (polish)
- F17. Dead code if (false && pedestrianJunction) in RebuildCityRoadMeshes
- F18. CreateShaderFromFile builds wstring per-byte (non-ASCII path issue)
- F19. treeShadowPS compiled but PSO built with PS = {nullptr, 0} (dead blob)
- F20. Screenshot trigger exact-equality (framesRendered == screenshotFrame) - use >= with latch
- F21. Content browser first paint loads every texture thumbnail synchronously

---
This report is for ROUND 5 EDITOR audit only. See REVIEW_v22_b06.md for full b06 audit coverage.
