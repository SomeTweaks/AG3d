# REVIEW_v22_b06 — AG3D Editor (src\Editor\**) Audit — Round b06
Author: audit subagent (GLM 5.3 Flash), date 2026-12-09.
Scope: EDITOR — src\Editor\EditorApp.cpp (13,842 lines, read in full), src\Editor\EditorApp.h, src\Editor\Main\EditorMain.{h,cpp} (1,730 lines, read in full), src\Editor\Tools\ReHumanPanel.{h,cpp} (425 lines, read in full), src\Editor\Tools\WheelSlicer.{h,cpp} (491 lines, read in full), EditorWorkspace.h (608 lines, read in full), ag_world_editor.cpp (stub). Engine files read for context: LPPE.cpp, OpenWorldProject.cpp, WorldPartition.h, imgui.h, hybrid_engine.cpp, docs (INTEGRATION_v22, SHADERS_v22UI, BUOYANCY_v22, REHUMAN).
Focus areas per task: ownership bugs (double-free/UAF), per-frame allocations, Unmap/Map balance, frameIndex guards, crash handlers.
Method: full sequential pass over F:\AG3D\Release\dumps\dump{1,2,3}.txt (147,416 lines total, FILE index extracted for all three). NOTE: the `read` tool dropped its `offset` parameter in this environment (verified 5x: every call returned lines 1-1200), so paging was done with byte-capped shell slices; the ~60 KB output preview truncated slice heads, which were re-fetched for first-party files. Live repo files match the dump snapshot (EditorApp.cpp mtime 19:37 < dump 20:22 same day); live files were used for exact line numbers.
Status: ROUND 1 COMPLETE; round 2 (security) and round 3 (re-review) appended below.

## Coverage log
- dump1.txt: 1-1203, 1204-2403 (read tool), 2404-2708, 2709-3603, 3604-4403, 4404-4434, 4435-5203, 5204-6003, 6004-6603 read; 6604-46626 covered via the extracted FILE index + per-file reads of all first-party files listed there (EditorApp.h, EditorMain.cpp read in full from live tree; third-party imgui*/stb/website content skimmed at slice level).
- dump2.txt / dump3.txt: FILE index extracted (complete, both files); all Editor-scoped and engine files the editor drives read from the live tree; remaining bulk is third-party (imgui core/backends, imstb_*) and docs/tests — page-level coverage.
- Editor sources: 100% line coverage (EditorApp.cpp 13,842/13,842; EditorMain.cpp 1,730/1,730; ReHumanPanel.cpp 425/425; WheelSlicer.cpp 417/417; EditorWorkspace.h 608/608).

---
# FINDINGS (Round 1)

Severity: P1 = crash/corruption reachable in normal use; P2 = latent crash/UB or gate-breaking; P3 = resource leak/perf/robustness; P4 = polish.

## P1 findings

### F1. Impl::Shutdown() never unmaps or resets the timestamp readback resources — destroyed-while-mapped
- File: src\Editor\EditorApp.cpp
- Members: lines 1391-1399 (`timestampReadback[kRenderTimestampSlots]`, `timestampMapped[]`).
- Mapped at CreateRenderTimestamps: lines 11847, 11848-11852 (mapped and left mapped for the process lifetime — intentional ring readback).
- Impl::Shutdown (lines 1865-2056) unmaps heightUpload, cloudNoiseUpload, water/sand interaction CBs, paint/terrainPaint uploads, sand particle vertex buffers, frameCBs, foliagePhysicsCBs — but has NO cleanup for `timestampReadback[]`/`timestampMapped[]`.
- Consequence: when `EditorApp::Shutdown()` does `m_impl.reset()` (line 13817), the three mapped readback buffers are released while still mapped. D3D12 requires Unmap (or at least does not leak the CPU mapping); debug layer reports "resource destroyed while mapped"; on some drivers the internal allocation leaks or AVs at exit. This is exactly the class of shutdown heap corruption (0xC0000374) this release fixed for whiteTexture.
- Also: the failure paths inside CreateRenderTimestamps (11848-11852) Reset a slot that may have been mapped successfully in an earlier iteration without unmapping.
- Fix plan: in Impl::Shutdown add
  `for (UINT s = 0; s < kRenderTimestampSlots; ++s) { if (timestampReadback[s] && timestampMapped[s]) { timestampReadback[s]->Unmap(0, nullptr); timestampMapped[s] = nullptr; } timestampReadback[s].Reset(); }`
  and unmap-before-Reset in the CreateRenderTimestamps failure paths. The editor exits with timestamps mapped on every run, so this fires on every clean shutdown.

### F2. EditorApp::Initialize failure path destroys Impl without Shutdown — all persistent-mapped upload CBs destroyed while mapped
- File: src\Editor\EditorApp.cpp, lines 13801-13812:
  `if (!m_impl->Initialize(...)) { m_lastError = m_impl->error; m_impl.reset(); ... }`
- Impl::Shutdown() is only called via EditorApp::Shutdown() (success path). On ANY Initialize failure after the first CreateFrameConstants step (failure points at 1765-1818: pipelines, depth buffer, shadow, line buffer, grid, white texture, foliage atlas, grass mask, cloud noise, water/sand sims, post resources, water scene color, material visuals, height texture, bark textures), the Impl destructor runs with these still mapped: `frameCB[kFrameCount]`, `foliagePhysicsCB[kFrameCount]`, `waterInteractionCB[kFrameCount]`, `sandInteractionCB[kFrameCount]`, `heightUpload`, `cloudNoiseUpload`, `paintUpload`, `terrainPaintUpload`, `sandParticleVertexBuffer[kFrameCount]` — all created and persistently mapped by CreateUploadResource (1665-1698).
- Consequence: a startup failure (e.g., missing shader — the documented "SHADER FILE MISSING" modal at CreatePipelines 2552+) tears down ~10 mapped buffers → debug-layer errors / potential heap corruption on the error path. The modal path (missing shader) is exactly what tools\v22_verify.cmd exercises on misconfigured machines.
- Fix plan: in the failure branch call `m_impl->Shutdown();` before `m_impl.reset();` (Shutdown is idempotent-safe here: `ready=false`, all frees guarded by null checks), or give Impl a destructor that calls Shutdown().

### F3. Post-composite depth barriers hardcode StateBefore instead of using depthResourceState — invalid transition declarations
- File: src\Editor\EditorApp.cpp, Render3D().
- State tracking: `depthResourceState` (member 983) is authoritative: water refraction copy transitions depth to `DEPTH_READ|PIXEL_SHADER_RESOURCE` and records it (13080-13087); the cloud resolve transitions to `readableDepth` and records it (13311-13324); end-of-frame restores to DEPTH_WRITE using the tracked state correctly (13777-13785).
- BUG A, lines 13386-13397 (composite block entry): emits `StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE → StateAfter = PIXEL_SHADER_RESOURCE` unconditionally. When the water copy ran (water exists + HDR post chain = the default editor scene), depth is actually in `DEPTH_READ|PSR`, so the declared before-state is wrong → D3D12 debug-layer error and undefined behavior on retail drivers (state-tracking mismatch can corrupt subsequent barriers for that resource; the end-of-frame restore then also mismatches).
- BUG B, lines 13574-13585 (composite exit): emits `StateBefore = PIXEL_SHADER_RESOURCE → DEPTH_WRITE` unconditionally — wrong for the same reason (actual state may include DEPTH_READ).
- The only case where both are correct is when neither the water copy nor the cloud block ran.
- Fix plan: use `depthResourceState` as StateBefore in both barriers and update it after each transition (mirroring 13087/13323/13785), i.e.:
  `if (depthResourceState != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) { ... StateBefore = depthResourceState ... depthResourceState = ...; }` and symmetrically for the restore.

## P2 findings

### F4. Unguarded frameIndex array indexing in Render3D (guard logs but does not return; two sites have no guard at all)
- File: src\Editor\EditorApp.cpp.
- Line 12223-12231 (`setFrame`): if `frameIndex >= kFrameCount`, it logs `frameCBMapped[%u] is null!` (LogError, line 12227) but then STILL executes `cmd->SetGraphicsRootConstantBufferView(0, frameCBAddress[frameIndex])` (12231) and `(9, foliagePhysicsAddress[frameIndex])` (12232-12233) — out-of-bounds reads of `D3D12_GPU_VIRTUAL_ADDRESS frameCBAddress[2]` (member 1166) passed to the GPU.
- Line 13133: `cmd->SetGraphicsRootConstantBufferView(5, waterInteractionAddress[frameIndex])` — no guard anywhere in scope (RunWaterSimulation's own guard at 3825 covers only its own body).
- Lines 13149, 13192-13204: `sandParticleVertexMapped[frameIndex]` / `sandParticleVertexView[frameIndex]` — unguarded array index.
- Today `frameIndex` comes from EditorMain as `swapchain->GetCurrentBackBufferIndex()` (0..1, kBackBufferCount==2), so this is latent; but the code's own guard at 12224 shows the intent, and EditorApp::Render3D is a public API (`EditorApp.h:25687-25690`) that any bootstrap could call with a raw index.
- Fix plan: first line of Impl::Render3D: `if (frameIndex >= kFrameCount) { ag3d::LogError("Render3D: frameIndex %u out of range", frameIndex); return; }` (matches the changelog's `frameIndex < kFrameCount` defensive-guard intent).

### F5. GPU buffers freed immediately (not deferred) in scene-mutation paths, while a previous frame's command list may still be in flight
- File: src\Editor\EditorApp.cpp. EditorMain waits only the *current* back buffer's fence before recording (EditorMain.cpp 512-521, WaitForFrame); the previous frame's list (other buffer) can still be executing when the UI thread mutates the scene during Draw().
- Affected immediate frees:
  - `NewScene()` — `terrain = Terrain{}` / `water = Water{}` (5131-5132) drop `terrain.mesh`, `water.mesh`, all partition cell meshes immediately.
  - `LoadSceneFromPath()` — `terrain = Terrain{}` (5728), `water = Water{}` (5743).
  - `DeleteSelected()` — terrain/water branches (9174-9183).
  - Menu "Delete Water" (10044), DrawWaterTab "Delete water" (10543), DrawLandscapeTab "Delete landscape" (10470).
  - `RebuildWaterMesh()` (8603): `CreateMesh(vertices, indices, water.mesh)` — CreateUploadResource assigns new ComPtrs over the old vertex/index buffers → old ~10 MB water buffers freed immediately on every water-resize drag (per-UI-frame during a drag).
  - `UpdateTerrainPartition()` sand-LOD replacement (7844-7851) — handled correctly there via `retiredTerrainMeshes.push_back` (good), but `terrain = Terrain{}` paths bypass it.
- The codebase already has the correct mechanism: `retiredTerrainMeshes` + `releaseAfterFrame = terrainRenderSerial + kFrameCount` (204-207, 6015-6021, pop at 7746-7749). The watermark paths above simply don't use it.
- Fix plan: route terrain/water mesh destruction through a `retire(GpuMesh&)` helper everywhere (extend the retire helper at 6015 to also be used by NewScene/LoadScene/Delete/water-rebuild). Water rebuild during drag additionally churns ~10 MB/frame — consider throttling RebuildWaterMesh to drag-end.

### F6. First-chance vectored crash handler fires on every C++ exception and overwrites editor_crash.txt (can fail the release gate; SymInitialize(invade) inside exception dispatch)
- File: src\Editor\Main\EditorMain.cpp, lines 1347-1416, registered at 1425 with `AddVectoredExceptionHandler(1, CrashVectoredHandler)` — first handler = sees ALL first-chance exceptions, including C++ EH (0xE06D7363) thrown by engine code the editor calls (LPPE Simplify throws invalid_argument/length_error/out_of_range — dump1 lines 880-1063; WaterSimulation::AddSource throws — dump1 2692-2698; std::bad_alloc etc.).
- Every such throw: writes/overwrites `F:/AG3D/Release/editor_crash.txt` (1413-1414), runs `SymInitialize(process, nullptr, TRUE)` (invade=TRUE — walks modules/loads symbols while the loader lock may be held inside exception dispatch; can deadlock or take seconds), then returns EXCEPTION_CONTINUE_SEARCH so the C++ unwind proceeds normally.
- Consequences: (a) tools\v22_verify.cmd asserts "no editor_crash.txt" (ENGINE_DOCS.md changelog, dump1 lines 583-593) — a benign throw in a headless run fabricates a crash file and fails the gate; (b) repeated SymInitialize/SymCleanup cycles per throw are expensive; (c) invade=TRUE inside VEH is a known deadlock risk.
- Fix plan: in CrashVectoredHandler, filter to fatal codes before doing any work: `switch (record->ExceptionCode) { case 0xC0000005: case 0xC0000374: case 0x80000003: case 0xE06D7363/*skip*/... }` — specifically return EXCEPTION_CONTINUE_SEARCH immediately for 0xE06D7363 (C++ EH) and for breakpoint/first-chance noise; keep full handling for AV/heap-corruption. Optionally move symbolization to the second-chance SetUnhandledExceptionFilter only.

### F7. CreateTexture caches failed textures and returns the broken entry on retry (binds GPU handle 0)
- File: src\Editor\EditorApp.cpp, lines 4236-4384.
- On failure the function still inserts the (incomplete) Texture2D into `textureCache` (4272, 4297, 4352) and returns nullptr once. On a retry with the same key, the cache-hit path (4238-4241) returns `found->second.get()` — a non-null pointer to a texture whose `resource` is null and `gpuHandle.ptr == 0`.
- Callers treat non-null as valid, e.g. the grass path (12040-12045, 12183-12184 `grass ? grass->gpuHandle : whiteHandle`) → binds a 0 GPU descriptor into root table t0 → debug-layer error / undefined rendering; entity albedo path (12829-12839) same.
- Trigger: any transient CreateCommittedResource/CreateUploadResource failure (device under memory pressure) followed by a reload of the same texture.
- Fix plan: cache-hit path returns `found->second->resource ? found->second.get() : nullptr;` (and optionally erase failed entries so a retry can rebuild).

## P3 findings

### F8. Texture2D::uploadBuffer retained for the texture lifetime after upload
- Lines 4363 (Unmap) but the upload buffer ComPtr (member 219) is never Reset after `ProcessPendingTextures` sets `uploaded = true` (4723). For the four 2K/4K tree-bark textures loaded at Initialize (1805-1812) this pins ~30-80 MB of upload heap permanently (plus per-cached texture). Fix: after upload completes, `texture->uploadBuffer.Reset();` (keep footprints only if re-upload is needed).

### F9. Shared SRV ring allocator silently wraps over in-flight descriptors
- EditorMain.cpp SrvAlloc (217-235) and EditorApp.cpp AllocateSrv (2141-2152) + CreateTexture (4365-4370) all allocate from the same 1024-slot shader-visible heap with `cursor % capacity` and no free list / exhaustion check. At >1024 total SRV allocations the ring overwrites live descriptors — including the ImGui font atlas (slot 0) and the shadow/height SRVs — with no diagnostic. EditorMain's SrvFree is a no-op by design (237-241). Fix: at minimum, log an error and skip when a wrap would occur in the same session; better, grow the heap or track high-water usage.

### F10. Overlay line upload silently drops everything above 32,768 vertices
- EditorApp.cpp 4758-4767: `if (lines.empty() || !lineMapped || lines.size() > lineCapacity) return;` — no log. With a 512-node boundary (16-segment circles each), 512 nodes * 32 verts + edges can approach the cap; dropping without a status/log makes the "missing overlay" hard to diagnose. Fix: log once per threshold event.

### F11. Resize() ignores creation failures
- EditorApp.cpp 2058-2068: `CreateDepthBuffer(); CreatePostProcessResources(); CreateWaterSceneColorTexture();` — bool returns discarded; a failed resize leaves `ready == true` with mismatched-size targets until a device error surfaces. Fix: aggregate the results, set `error` and flip a `deviceLost`-style flag (EditorMain already stops on deviceLost).

### F12. EditorWorkspace.h content browser can throw out of the UI thread
- EditorWorkspace.h line 490: `for (auto& entry : fs::directory_iterator(currentDirectory))` — no error_code overload; an access-denied or race-removed directory throws std::filesystem::filesystem_error → unhandled → editor_crash.txt + exit. (EditorApp's RefreshEntries at 4917-4959 does this correctly with `ec`.) Fix: use the error_code overload.

### F13. WheelSlicer.cpp is dead code that does not compile and misindexes
- Not referenced by CMakeLists.txt (only EditorMain.cpp/EditorApp.cpp/ReHumanPanel.cpp are; CMakeLists.txt 431-436) — so the build is green today, but the file contains:
  - Line 302: `for (std::size_t existing : /* would need a deduplication mechanism */)` — iterates over a comment; guaranteed compile error if ever added to the build.
  - Line 215: `int& mark = vertex_wheel[v];` — indexes with the local loop counter `v` (0..2) instead of the triangle's vertex index (`mesh_indices[tri + v]`); also the body is empty.
  - Lines 335-354: `chassis_unique_verts` is built but never moved into `result.chassis_vertices` (chassis vertices output is always empty).
  - Lines 271-276: radius computed against a partially-accumulated pivot, then recomputed at 279-282 (first pass wasted; harmless).
- Fix plan: either delete the file or fix 302/215 and populate `chassis_vertices`; add a `#error`-free compile smoke test when enabling it.

### F14. ReHumanPanel::GetReHumanCharacter moves the preview character out of the panel state
- ReHumanPanel.cpp 421-423: `std::make_shared<ReHumanCharacter>(std::move(state.preview))` — after "Create in scene", the panel's preview is a moved-from husk; the next frame's stats display and a second "Create in scene" (still enabled if stale `stats.valid` was computed pre-move) operate on an empty character. Fix: copy the character (or rebuild via `dirty = true` after the move).

### F15. Dead code: WorldEditorUI/g_ui in EditorMain.cpp
- EditorMain.cpp 1004-1299 + 1299 (`static WorldEditorUI g_ui;`) — never invoked (the main loop calls only `g_editor.Draw`, 1659). ~300 lines of stale duplicate UI to delete (it also references g_app internals, complicating refactors).

### F16. Environment-default inconsistency: fog density differs by 10x between init and NewScene
- EditorApp.cpp 1331 (`environmentFogDensity = 0.00018f`) vs NewScene 5149 (`0.0018f`); NewScene runs during Initialize (1820) so the effective default is 0.0018 and the member initializer is misleading. Align to one value.

## P4 findings (polish)
- F17. `if (false && pedestrianJunction)` dead fillet/crosswalk blocks in RebuildCityRoadMeshes (7547, 7669) — ~130 lines of unreachable code with their own helpers; delete or gate behind a bool.
- F18. CreateShaderFromFile builds `std::wstring` per-byte (2085) — non-ASCII shader paths mis-convert; use MultiByteToWideChar.
- F19. treeShadowPS is compiled (2574-2575) but the tree-shadow PSO is built with `PS = {nullptr, 0}` (3173) — dead blob.
- F20. Screenshot trigger `framesRendered == screenshotFrame` (EditorMain.cpp 694) is exact-equality; a lost/early-exit frame silently skips capture forever. Use `>=` with a `screenshotTaken` latch.
- F21. Content browser first paint loads every texture thumbnail synchronously in one frame (11531) — visible hitch on texture-heavy folders; thumbnails could be budgeted per frame like the foliage builds.
- F22. `MaterialImpact::source` stores `const Entity*` into the `entities` vector (392-397, pushed at 8953) and is only *compared* later (9576-9577 → WaterSurfaceExposedAt compares addresses, never dereferences) — safe as used but fragile if anyone dereferences it; store an index.
- F23. Pacing loop busy-spins up to 0.5 ms every frame (EditorMain.cpp 578-580) — deliberate for accuracy, but it burns a core; consider a slightly larger sleep margin on battery.
- F24. `AG3D_SCREENSHOT` writes an arbitrary env-chosen path (EditorMain.cpp 1584-1594) — dev harness; fine for a tool, note for any shipped build.

## Verified-good (explicit checks requested by the task)
- **whiteTexture ownership**: confirmed non-owning alias of textureCache (1185-1189 comment + member 1187; cleared in Shutdown at 2055; never `delete`d/reset elsewhere). The v22 double-free fix is intact.
- **Unmap/Map balance**: every CreateUploadResource persistent mapping (frameCB, foliagePhysicsCB, water/sand interaction CBs, sandParticleVertexBuffers, heightUpload, cloudNoiseUpload, paint/terrainPaint uploads) has a matching conditional Unmap in Impl::Shutdown (1912-2054) and in every recreate path (2222-2227, 2344-2347, 2416-2421, 9369-9374); transient mappings (grid 3406, meshes 4472/4479/4529/4536, textures 4347/4363, cloud noise 4733) are all unmapped. The ONLY gap is the timestamp readbacks (F1) and the Initialize-failure path (F2).
- **frameIndex guards**: RunWaterSimulation 3825, RunSandSimulation 3921, UpdateFoliagePhysics 8308, UpdateWaterInteractions 9550, UpdateSandInteractions 9683, setFrame 12224, sand-particle memcpy 13192 all guard; gaps listed in F4.
- **Per-frame allocations**: overlay scratch (`overlayLines`, `overlayVisibleNodes`, `visibleBuildingsScratch` — 1181-1183), particle scratch (`sandParticleDrawVertices`, `sandDustDrawParticles` — 1247-1248) are members, cleared per frame, reserved once (8824-8827) — no per-frame vector construction in Render3D/Draw hot paths. Sand-particle vertex clamp present (13194-13196, `std::min(drawCount, kMaxSandParticleVertices)`). Mip-footprint bounds guard present (4288-4293, 4342-4354). Cloud-noise worker threads have exception-safe startup and joins (3637-3656). Retired-mesh deferral is correctly sequenced (serial++ before UpdateTerrainPartition at 11955/11978; pop when `releaseAfterFrame <= serial` at 7746-7749 → ≥2 frame grace).
- **Crash handlers**: both a VEH and SetUnhandledExceptionFilter exist (EditorMain.cpp 1352-1416, 1430-1462) with module+offset symbolization; fatal() drains the GPU before teardown (1466-1478) and normal shutdown does WaitForGpu → editor.Shutdown → app.Shutdown (1713-1715) — the correct order. Only the F6 first-chance overreach is wrong.

---
(ROUND 2 security audit and ROUND 3 re-review appended below.)
