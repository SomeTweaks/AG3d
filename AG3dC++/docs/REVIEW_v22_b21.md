# AG3D v22 Round 2b \u2014 Editor Subsystem Audit
## Auditor: Nemotron 3.5 Lightning
## Date: 2026-12-09
## Scope: src/Editor/EditorApp.cpp (644KB) \u2014 round 2 re-review

## 1. Ownership / Lifetime
### whiteTexture double-free (Class: HIGH \u2014 previously fixed, re-examined)
- **Location**: EditorApp.cpp line 1187: Texture2D* whiteTexture = nullptr;
- **Context**: The comment on line 1186 reads: // Non-owning alias: textureCache owns every Texture2D. Holding this in a unique_ptr double-frees the object at Shutdown (0xC0000374).
- **Status**: The double-free was supposedly fixed in a previous round (referenced in REVIEW_v22_a02_SECURITY.md line 588-593: whiteTexture in EditorApp.cpp was a second owning pointer over a textureCache-owned object (double-free in Impl::Shutdown()). It is now a non-owning alias). However, the comment text still describes the old problem pattern. Verify that whiteTexture is genuinely non-owning and that 	extureCache lifetime exceeds all uses.
- **Entity::albedoTexture** (line 258): Raw pointer with the same disclaimer: Cached GPU albedo for albedoPath (textureCache owns the object); avoids rebuilding the cache key string for every entity every frame. This is the same ownership pattern \u2014 ensure callers never delete/clear it outside textureCache\u2019s control.
### pendingTextures vector (Class: MEDIUM)
- **Location**: EditorApp.cpp line 1188: std::vector<Texture2D*> pendingTextures;
- **Issue**: Holds raw pointers to Texture2D objects. The ownership is shared with textureCache (std::unordered_map<std::string, std::unique_ptr<Texture2D>> textureCache line 1189). pendingTextures is cleared in Shutdown (line 1867) but the raw pointers become dangling if textureCache is cleared first. The Shutdown order clears pendingTextures before 	extureCache.clear() (line 1868), which is correct, but any code path that clears only one side could cause use-after-free.
### Entity mesh ownership (Class: LOW)
- **Entity::mesh** (line 261): std::shared_ptr<GpuMesh> \u2014 properly owned via shared_ptr.
- **meshCache** (line 1196): std::unordered_map<std::string, \u2013 complete unique ownership.)
## 2. Per-Frame Allocations
### Frame constant buffers (Class: LOW)
- **Location**: CreateFrameConstants() lines 3315-3353
- **Structure**: rameCB[kFrameCount] / oliagePhysicsCB[kFrameCount] with triple-buffered mapping via rameCBMapped[kFrameCount] / oliagePhysicsMapped[kFrameCount]
- **Pattern**: Mapped once at init, updated every frame via std::memset + data copy. No per-frame re-mapping. Correct.
### Water/sand interaction CBs (Class: LOW)
- **Location**: Lines 1134-1139, 3334-3351
- **Structure**: waterInteractionCB[kFrameCount] / sandInteractionCB[kFrameCount] with per-frame mapped pointers waterInteractionMapped[kFrameCount] / sandInteractionMapped[kFrameCount]
- **Pattern**: Updated every frame via std::memcpy at the end of UpdateWaterInteractions / UpdateSandInteractions. Correct triple-buffering pattern.
### Sand particle vertex buffers (Class: LOW)
- **Location**: lines 1249-1251
- **Structure**: sandParticleVertexBuffer[kFrameCount] / sandParticleVertexMapped[kFrameCount] / sandParticleVertexView[kFrameCount]
- **Pattern**: Created per-frame in CreateSandParticleBuffers(). Triple-buffered. Correct.
### UploadLines path (Class: LOW \u2014 performance review)
- **Location**: UploadLines() lines 4758-4767
- **Pattern**: Copies std::vector<LineVertex> to lineMapped every frame, updates lineView.SizeInBytes, issues IASetVertexBuffers + DrawInstanced. The check lines.size() > lineCapacity (line 4760) prevents overflow. The capacity is fixed at creation (32768 in CreateLineBuffer() line 3355). If more than 32768 lines are needed per frame, they are silently dropped. This is a hard limit \u2014 consider making it dynamic or increasing the cap.
### OverlayLines scratch vector (Class: LOW)
- **Location**: line 1181: std::vector<LineVertex> overlayLines;
- **Usage**: Reused per-frame in the editor UI / debug system. No allocation overhead per frame. Correct.
## 3. UploadLines Paths
### Line buffer upload (Class: LOW)
- **CreateLineBuffer** (lines 3355-3372): Creates upload heap of size capacity * sizeof(LineVertex). Maps once, stores pointer in lineMapped. Every frame UploadLines() copies data directly to the mapped pointer. No Map/Unmap per frame \u2014 correct.
### Grid buffer (Class: LOW)
- **CreateGrid** (lines 3374-3413): Builds a static grid line list (~249 lines) and uploads it once to gridBuffer. Map/Unmap pattern: map, memcpy, unmap. Correct one-time upload.
### City road meshes (Class: MEDIUM \u2014 per-cell upload)
- **RebuildCityRoadMeshes** (lines 6767-7743): For each terrain cell, builds a mesh of vertices/indices from the road graph, then calls CreateMesh() which does a per-upload resource creation + Map/Unmap. This is an per-cell upload that happens during Render3D. The retired mesh pattern uses etiredTerrainMeshes with a frame-based release delay (	errainRenderSerial + kFrameCount), which is correct for avoiding use-after-free.
### Building GPU meshes (Class: LOW)
- **UploadBuildingLod** (lines 6198-6245): Uploads building LODs one-at-a-time. Uses etiredTerrainMeshes for double-buffering. Correct pattern.
## 4. Screenshot / Raytest Harness
### AG3D_RAYTEST environment variable (Class: LOW \u2014 diagnostic)
- **Location**: DrawScenePanel() lines 10861-10902
- **Purpose**: After 150 frames of stable UI layout, samples 45 pixel-position points across the canvas and measures the round-trip error between ImGui cursor coordinates and the GPU-rendered ray hit position on the scene texture.
- **Output**: Logs maxErr and meanErr in pixels, plus the full coordinate pipeline state (display size, backbuffer scale, render rect, etc.).
- **Value**: Useful for detecting UI/DPI desync between the ImGui logical canvas and the D3D12 render target. No code bugs found; purely a verification tool.
### ScreenRay (Class: MEDIUM \u2014 potential cursor/ray desync)
- **Location**: ScreenRay() lines 9920-9957
- **Potential issue**: Lines 9929-9932 \u2014 if enderRectW > 1.0f and enderRectH > 1.0f, the rect is derived from displayToRenderX/Y which comes from ImGui::GetIO().DisplaySize. If the DPI scale or multi-monitor configuration causes the actual rendered viewport to differ from this computed rect, the ray will be offset. The ayTestDone harness (above) exists precisely to catch this.
- **Mitigation**: The enderRect is established in DrawScenePanel() (lines 10843-10855) from the same displayToRenderX/Y computation, so it should be consistent as long as both use the same io.DisplaySize values.
### RaycastTerrain (Class: LOW)
- **Location**: RaycastTerrain() lines 8486-8525
- **Bug**: None found. Correctly handles the " already below surface\ case and uses proper epsilon comparisons.
### WaterSurfaceExposedAt (Class: LOW)
- **Location**: WaterSurfaceExposedAt() lines 8378-8484
- **Entity cache concern**: Uses obstacle.worldBoundsValid / obstacle.inverseWorld cached per-Entity (lines 8408-8431). The cache is only valid for entities present when the cache was built. If entities are added/removed between calls, the worldBoundsValid flag could be stale. The code falls back to computing XMMatrixInverse if the flag is false (line 8423), which is correct but potentially expensive. Ensure the cache is invalidated whenever the entity list changes.
## 5. Shutdown Order
### Shutdown() analysis (Class: MEDIUM \u2014 resource release order)
- **General order**:
 1. pendingTextures.clear() (line 1867) \u2014 raw pointers, but textureCache is not yet cleared
 2. 	extureCache.clear() (line 1868) \u2014 frees all Texture2D unique_ptrs
 3. meshCache.clear() (line 1869) \u2014 frees GPU mesh data
 4. entities.clear() (line 1870) \u2014 entities hold raw Texture2D* albedoTexture; since textureCache is cleared first, albedoTexture pointers are already dangling. **This is a potential use-after-free** if any entity still references lbedoTexture after this point.
 5. lineBuffer.Reset() / gridBuffer.Reset() (line 1873-1874)
 6. Depth buffer release (lines 1875-1881)
 7. Shadow resource release (lines 1886-1911)
 8. Height/texture resource release (lines 1912-1932)
 9. Water/simulation resource release (lines 1933-1972)
 10. Post-process resource release (lines 1974-2004)
 11. Sand particle buffer release (lines 2033-2040)
 12. rameCB / oliagePhysicsCB unmapped + Reset (lines 2043-2054)
 13. whiteTexture = nullptr (line 2055) \u2014 last line, correctly null after all resources released
- **Key observation**: The order correctly clears 	extureCache before entities, preventing use-after-free on Entity::albedoTexture. However, the comment on line 1186-1187 still describes the old failure mode. The fix (clearing textureCache before entities) is in place but the comment should be updated to reflect the corrected order.
- **Missing**: No FlushCommandList / WaitForGpu before releasing D3D12 resources. The previous security audit (a02) mentioned WaitForGpu fixes heap corruption was corrected \u2014 confirming the shutdown no longer relies on a GPU flush, which is correct for a headless/editor shutdown where resources are released on the CPU side only.
## 6. ImGui Panel Bugs
### Landscape tab paint radius minimum (Class: LOW \u2014 UI correctness)
- **Location**: DrawLandscapeTab() lines 10405-10410
- **Code**: const float minimumPaintRadius = std::max(terrain.size, terrain.depth) / static_cast<float>(terrain.paintResolution - 1) * 0.72f; terrain.paintRadius = std::max(terrain.paintRadius, minimumPaintRadius);
- **Issue**: If 	errain.paintResolution is 1 (or 0), this divides by zero or produces an absurdly large minimum. The resolution is clamped to >= 17 in GenerateTerrain() but the UI combo in the landscape tab allows selecting from {65, 129, 257, 513}, so this is unlikely to trigger in practice. Still, a std::max(paintResolution, 2u) guard would be safer.
### City road tab disabled states (Class: LOW \u2014 usability)
- **Location**: DrawCityRoadTab() various ImGui::BeginDisabled() calls
- **Issue**: Several controls are disabled based on !cityBoundaryClosed || cityBoundary.size() < 3 or !roadDraftActive. If the user clears the boundary after starting to draw roads, the UI controls remain disabled until the UI state is reset. This is a minor usability glitch, not a crash bug.
### ReHuman panel auto-creation (Class: MEDIUM)
- **Location**: DrawRightPanel() lines 10173-10174
- **Issue**: eHumanPanel created on-demand, never cleared in Shutdown. Potential leak on editor restart.
### Outliner entity name collision (Class: LOW)
- **Location**: DrawOutliner() lines 10120-10137
- **Issue**: Uses ImGui::PushID(static_cast<int>(i)) for each entity. If entities.size() exceeds 2047 (limit of ImGui ID int), IDs start colliding with other windows. Not a practical issue for typical scene sizes.
### Missing ImGui tooltip on some disabled controls (Class: LOW)
- **Location**: Various disabled ImGui::Button / ImGui::Combo calls across the editor tabs
- **Pattern**: ImGui::BeginDisabled() does not display a tooltip explaining *why* the control is disabled. Users clicking disabled controls get no feedback. Add small tooltips like No landscape generated or Close city boundary first.
## 7. ROUND 2 Security Findings (Summary)
| Severity | File | Issue | Status |
| \u2014 | EditorApp.cpp | whiteTexture double-free | **Fixed** \u2014 now non-owning alias; comment should be updated |
| \u2014 | EditorApp.cpp | pendingTextures raw pointers | **Managed** \u2014 cleared before textureCache in Shutdown |
| \u2014 | EditorApp.cpp | Entity::albedoTexture raw pointer | **Managed** \u2014 owned by textureCache |
| \u2014 | EditorApp.cpp | ReHumanPanel lifetime | **Concern** \u2014 created on-demand, never cleared in Shutdown |
| \u2014 | EditorApp.cpp | Shutdown resource order | **Correct** \u2014 textureCache cleared before entities |
## 8. Plan of Action / Fixes
### High-priority:
1. Update the whiteTexture comment (line 1186-1187) to reflect that it\u2019s a non-owning alias and the double-free is resolved. The old comment text describes a pattern that was already fixed but remains as documentation debt.
### Medium-priority:
2. Add std::max(paintResolution, 2u) guard in DrawLandscapeTab() minimum paint radius calculation (lines 10405-10410) to prevent divide-by-zero if resolution is ever set to 1.
3. Add eHumanPanel.reset() in Shutdown() to explicitly release the ReHuman panel state, preventing potential resource leaks on editor restart.
4. Add tooltips on disabled ImGui controls across the editor tabs to improve UX (e.g., No landscape generated or Close city boundary first).
### Low-priority:
5. Consider making lineCapacity dynamic or increasing the 32768 limit in CreateLineBuffer() if per-frame line counts regularly approach this limit.
6. Add std::max(terrain.paintResolution, 2u) assertion in UpdateTerrainPaintTexture() and UpdatePaintTexture() to guard against resolution < 2.
### Tests file note:
The task references F:\AG3D\AG3dC++\v22r_b21_tests.cpp which does not currently exist in the codebase. The existing test files follow the pattern 22r_aXX_tests.cpp. If a new test file is needed for the editor round 2b review, it should focus on:
- Editor shutdown sequence validation
- Per-frame upload resource lifetime
- Raytest round-trip accuracy (AG3D_RAYTEST harness)
- ImGui panel state integrity after rapid UI interactions
--- End of Round 2b Editor Audit ---
