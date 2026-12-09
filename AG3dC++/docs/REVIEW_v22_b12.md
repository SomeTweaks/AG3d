# REVIEW_v22_b12 — AG3D engine audit (agent B12)

**Scope:** full read of `Release\dumps\dump1.txt` (46,626 lines), `dump2.txt` (49,059), `dump3.txt` (51,731) — every `===== FILE:` section, one file per step. Round 1 = performance (`src\` + editor, 33.3 ms budget), Round 2 = security, Round 3+ = determinism/robustness until exhausted. Exact paths:lines verified against the dump line map (`file line = dump line − section start + 1`).

**Deliverable 2:** `AG3dC++\v22r_b12_tests.cpp` (new, compiles standalone with `cl /std:c++20`, prints `RESULT: ALL TESTS PASSED`).

---

## 0. Coverage manifest

- **Read line-by-line (full):** all engine-root C++ (FoliageSystem, LPPE*, ModelHierarchy, OpenWorldProject, TerrainSystem-root, WaterSimulation, hybrid_engine, WorldPartition.h/.cpp, EditorMain.cpp, SpatialSpline, EditorApp.cpp **13,842 lines complete**), all of `src\AI`, `src\Assets`, `src\Audio` (SoundManager, AudioV22 complete), `src\Camera` (headers + CameraMath), `src\Characters\ReHuman` (Character/Groom/Physics/Serializer/Skeleton complete; Animator/Mesh/Types/Lod/Materials partially — file tails + structure), `src\Core` (AGMath.h complete, SceneSerializer.h, QualityPresets tail, RockstarCamera), `src\Editor` (EditorApp.h, EditorMain.cpp), `src\Environment` (TimeCycle.cpp, WeatherSystem.cpp complete), `src\Gameplay` (PlayerController, Projectile, Weapon, BallisticsV22.h, WeaponTuningV22.cpp, PickupSpawner, ProceduralAnimator complete), `src\PCG` (BuildingGenerator.cpp complete 4,208 lines, CityStyleProfile, DistrictTheming.h, PropLibrary.h, CityRoadGridGenerator.cpp core 1,400 lines), `src\Physics` (ActiveRagdoll.cpp, PropDestruction, BuoyancyV22.h), `src\World` (ProceduralTreeGenerator complete, SpatialOctree.h, WorldStreamer.cpp complete, WorldMath.h, LandscapeWorldPartition.h, TerrainSystem.cpp complete, ProceduralFoliageSystem.cpp tail), shaders (AG3DCommon.hlsli, BuildingPBR, ProceduralWater, PropPBR, ReHumanSkin, SkyShaderSource.h, TerrainSandSimulation, TreeFoliage, WaterSimulation, AtmosphereSkyV2, WaterV2, EyeV2, SkinV2), docs (ENGINE_DOCS, INTEGRATION_v22, REHUMAN, SHADERS_v22UI, AUDIT_v22, SHADERS_v22FX tail, roadmap/features html), SceneSerializer tests.
- **Fingerprint-scanned (vendored, no local modifications found):** Dear ImGui **v1.93.0 WIP** (imgui.h/.cpp/internal/widgets/tables/draw, impl_dx12, impl_win32, imconfig) and stb (stb_image, imstb_rectpack/textedit/truetype) — upstream stock, only the standard `[DEAR IMGUI] slightly modified` banners.
- **Not individually re-audited in this pass** (covered by the dxc shader matrix 72/72 and dedicated suites per docs): remaining `src\Shaders` variants (PostV2/BuildingV2/HairV2/ClothV2/PostProcess/RoadPBR/Terrain/Overlay/CloudComposite/v22fx), `src\Editor\Tools`, tools\*.py/cmd, all `*_tests.cpp`. Carry-over findings from `docs\AUDIT_v22.md` are marked **[AUDIT carry-over]** below.

---

## 1. ROUND 1 — PERFORMANCE (vs 33.3 ms / 30 FPS Series S)

Severity: **C**ritical (blows budget at realistic scale), **H**igh (ms-class), **M**edium (sub-ms but recurring), **L**ow.

### C-1. RoadNetwork per-vehicle projection is O(samples × lanes) every frame
`src\AI\Population\RoadNetwork.cpp`
- `FindLane()` is a **linear scan** over all lanes, called by every `EvaluateLane()` — `:653-660`, used at `:720-721, :751-752, :775, :834`.
- `LaneLength()` **re-samples** `max(32, segments*16)` `EvaluateLane` calls **every call** (no cache) — `:751-768`.
- `ProjectOntoLane()` does a coarse pass of `max(48, (n-1)*24)` samples **plus** a 12-iteration ternary search ×2 evaluations — `:784-814`; `FollowLane()` invokes it per vehicle per frame and then `LightForLane()` which again scans lanes + intersections (and a fallback O(intersections×incomingLanes)) — `:830-901, :695-718`.
- **Cost:** V vehicles × ~(len+coarse+24) evaluations × L lanes linear scans. 100 vehicles / 500 lanes ⇒ **≈22 M multiply-adds + 22 M branch-heavy scans per frame** — alone exceeds the 33.3 ms budget.
- **Fix:** index lanes/nodes/intersections by id (`unordered_map` or dense vector), cache `LaneLength` (and an arc-length LUT + tangents) per lane at `AddLane` time, keep a per-vehicle previous-`t` and search only `[t−Δ, t+Δ]`, cache `lane→endIntersection` (the field already exists: `RoadLane::endIntersectionId`, `:960` — the fallback loop only fires when it is unset).

### C-2. BuildingGenerator destruction: O(city cells) per impact + full LOD rebuild per hit
`src\PCG\BuildingGenerator.cpp`
- `BuildingGenerator::ApplyImpactDamage()` loops **all** buildings and calls `ApplyImpactInternal`, which scans **every structural cell** (panel/slab/balcony/column × 4 sides + ring) with a `LocalToWorld` per cell — `:4187-4204` and `:3853-3994`. A 200-building city with ~10 k cells each ⇒ ~2 M transforms per bullet impact; allocates a debris vector per building per impact (`:4195`).
- On any cell death, `RebuildMeshes()` re-emits **all three LOD meshes from scratch** (full facade detail: per-bay quads, reveals, mullions, signs — thousands of `push_back`s) and `SplitStorefrontGlass` — `:3835-3843, :3780-3823`; up to 200 buildings per impact (`:4191`).
- `Building::Integrity()` is O(all cells) per call — if the HUD polls it per frame, that is O(2 M)/frame — `:4054-4076`.
- **Fix:** precompute per-building world-space cell AABBs (or a uniform grid), do sphere-vs-AABB rejection before the per-cell transform, dirty-flag `Integrity()`, and re-emit only the changed tier/side (or defer the mesh rebuild to a budgeted queue like `UploadBuildingLod`).

### C-3. City generation is O(n²) on the boundary polygon (multi-second hitches)
`src\PCG\CityRoadGridGenerator.cpp` — **[AUDIT carry-over, confirmed in this pass]**
- `ContainsPointOrBoundary()` is called per marking/prop candidate and is O(boundary points) — `:800, :822, :842, :862, :894, :970` and throughout `AddStreetProps` (`:1301`). With a 4096-point boundary and thousands of candidates ⇒ tens of millions of edge tests.
- `AddRoadSegmentMarkings`/`AddTrafficLanes`/`AddStreetProps` each re-project **every** intersection onto **every** road — O(roads × intersections) per pass — `:758-766, :1139-1150, :1340-1350`.
- **[AUDIT]** `IsSimplePolygon` O(n²) edge-pair intersection and the erase-restart collinear cleanup (`CityRoadGridGenerator.cpp:155-168, :1200-1217`) remain.
- **Fix:** build one pass of road→intersection cuts (sorted, shared by all three passes), replace point-in-polygon with a uniform grid over the boundary polygon (bucket edges by cell), and use a sweep test for simplicity.

### H-1. EditorApp.cpp — per-frame work still on the hot path (post-v22-fixes residual)
`src\Editor\EditorApp.cpp` (file lines; the v22 changelog fixes for P2/P3/P8 **are verified present**, see §4)
- **ReHuman simulation result discarded every frame:** `Impl::Draw()` steps the animator + hair Verlet + two secondary-motion springs for every ReHuman entity every frame and throws the pose away (`(void)pose;` — the comment admits "just tick the simulation") — `:44724-44747`. A Hero-LOD character costs ~2.4 ms CPU per the module's own budget table; N characters ⇒ N× that for zero visual output (no skinned path is wired).
- **Mid-frame building LOD upload:** `Render3D()` calls `UploadBuildingLod(i, lod)` when a building first draws at a new LOD — full procedural re-emit + `CreateCommittedResource` + upload memcpy **inside the render loop**, unbounded count on first approach — `:46030-46036` (one-time per building+LOD, but a hitch storm when flying toward the city). Budget N uploads/frame or pre-warm.
- **Per-frame particle vertex rebuild + comparator-distance sort:** `:46150-46223` — `AppendParticleOctahedron` per particle into `sandParticleDrawVertices`, then `std::sort` of dust pointers with the squared distance **recomputed in the comparator** (O(n log n) recomputes) — `:43174-43184`. Capped by `kMaxSandParticleVertices`, but the sort-key precompute is free (pinned by test T1).
- **O(entities²) water-exposure checks:** `UpdateWaterInteractions()` calls `WaterSurfaceExposedAt()` per entity per frame; each call scans all entities again (AABB early-out helps, still quadratic) — `:41755-41820, :41255-41300`. Cache a per-frame "exposed" bitset once per frame.
- **Foliage collider loop `continue` instead of `break`** after `kMaxFoliageColliders` — wasted scans (no overflow) — `:41532-41541`.
- **Overlay emission per frame:** `PushCircleLines` computes `sin/cos` per segment per frame (48-seg brushes, 16-seg node handles) and the city boundary calls `SampleTerrainHeight` twice per edge per frame — `:46596-46603 (PushCircleLines at :5085-5118), :46637-46676`. Cache unit-circle LUTs and per-node heights (only redraw on move/drag).
- **`buildingFrameParams` recomputed per visible building ×2 passes** (opaque + glass) — O(tiers) each — `:45935-45990, :46090-46115`. Hoist into `VisibleBuilding`.
- Minor: shadow map hard-coded 4096 (`CreateShadowResources`, `:41556`); `LoadObjFile` string-keyed dedup (import-time only) — `:33720-33810`.

### H-2. EditorMain.cpp — 2× GetDeviceRemovedReason per frame + SUBMIT stat double-count
`src\Editor\Main\EditorMain.cpp`
- `device->GetDeviceRemovedReason()` is called **twice per frame** (after `Render3D` and after `ExecuteCommandLists`) — a kernel round-trip each — `:679-687, :780-787`. Gate the post-execute check behind `deviceLost`-once logic or every-N-frames.
- SUBMIT stats: `recordMs += presentEnd − waitEnd` double-counts present (should be `recordEnd − waitEnd`) — `:802-807`.
- Note: the 64 KB-buffered log + 60-frame flush and the startup-cached `AG3D_QUIT_AFTER` are **verified fixed** (`:61-72, :1603-1610`).

### H-3. WorldStreamer per-frame O(n) scan + 3× full sort
`src\World\Streaming\WorldStreamer.cpp`
- `Update()` scans **all** registered entities to append `AlwaysLoaded` ids every frame — `:1098-1102`; then sorts+uniques the scratch (`:1108-1111`); `ApplyTier` erases from tier lists with `std::remove` O(list) — `:1001-1018`; and `SortActiveLists()` re-sorts **all three** tier lists **every frame** — `:1064-1068, :1128`. With 10 k+ entities this is O(n log n) × 3 per frame for nearly-sorted data.
- **Fix:** keep a dedicated `AlwaysLoaded` id vector, sort tier lists only when dirty (insert in place), and swap-remove from tier lists.

### H-4. WorldPartition stub render loop is fine but double-updates; TerrainSystem-root renders 49 LOD grids unculled
- `WorldPartition::RenderVisibleCells` calls `UpdateActiveCells` again after `Update()` already did (same-frame duplicate), and computes discarded values — `WorldPartition.cpp:1356-1389`. Harmless today (stub), keep one entry point.
- Root `TerrainSystem.cpp` `Render()` draws all 49 `TerrainLOD`s with **no distance/frustum culling** — `TerrainSystem.cpp (root):141-147`. The real landscape path (`LandscapeWorldPartition` + per-cell meshes) is properly culled; delete or gate the stub.

### M-1. WaterSimulation / TrafficVehicle / spawners — bounded but notable
- `PickupSpawner::IsFarEnough` O(pickups) per attempt → `Build()` O(lots×attempts×pickups) worst case (1024 attempts/lot, 8192 max) — `src\Gameplay\v22\PickupSpawner.cpp:150-162, :197-212`; `TryCollect`/`CollectWithin` are O(pickups) per collector per frame and `CollectWithin` allocates a candidates vector per call — `:303-385`. Spatial-hash the pickups.
- `PopulationSpawner::IsValidSpawnPosition` O(entities) per attempt — fine at 64/32 caps (`src\AI\Population\PopulationSpawner.cpp`).
- `Perception::FindMemory` O(memories) per target per NPC — fine at crowd scale (`src\AI\Core\Perception.cpp:196-212`).
- `WeaponSim::Step()` allocates `std::vector<WeaponSimShot> frameShots` every call and discards `m_result.shots` capacity per frame — `src\Gameplay\Weapons\v22\WeaponTuningV22.cpp:490, :508`. Reuse a member scratch.

### M-2. Shaders — GPU budget map (all 72 entry points dxc-verified per docs)
- **ProceduralWater.hlsl PSMain is the heaviest material pass:** VS 8 sim taps; PS 2× `ProceduralBumpD` (5-oct analytic FBM), up to 64-interaction `[loop]`, 10-step SSR (depth fetch + 2 mat-muls per step), 2× FBM caustics + 2× FBM foam, 1-3× `SkyRadiance`, Beer-Lambert — `ProceduralWater.hlsl:268-318, :459-496`. `WaterV2.hlsl` is the same shape with 6-step SSR. First candidates for the Series S budget: SSR steps, caustics/foam FBM octaves.
- **Viewport-rect assumption:** both water shaders compute refraction/SSR UVs as `input.sv.xy / Misc.yz` (full-target); `ProceduralWater` fixed only the depth-reconstruction path (`:386-404`) — the refraction sample and `WaterV2` (`:1047, :1168-1172`) still use the unfixed mapping. Wrong sampling if viewport ≠ full RT.
- Sky PSMain is full-res with ~15 `pow()` lobe terms (`AtmosphereSkyV2.hlsl:558-647`); clouds are 48-step @ half-res + 3-step light march (acceptable).
- `AG3DCommon.hlsli` is already optimized (analytic-gradient noise, expanded pow, `FogSkyRadiance` sqrt variant); the legacy 3×-FBM `ProceduralBump` (`:669-676`) still exists — verify no live caller then delete.
- `PropPBR.hlsl:659-703` — stale comment says "four-tap"; kernel is 8 taps (documentation only).

### L — noise-level
- `LPPE.cpp` cluster build is `std::function`-recursive (heap per split) — offline only (`LPPE.cpp:1099-1139`).
- Root `FoliageSystem.cpp` (dead code, likely not in CMake): per-frame full copy + O(n log n) sort with sqrt in comparator (`:663-681`), 25 duplicate foliage types (`:636-660`), `erase(begin())` O(n) (`:693-696`), `clearAll()` vs `ClearAll()` name mismatch (`:716`). Delete the file or fix; it cannot compile as-is.

---

## 2. ROUND 2 — SECURITY (this repo's `src\` + editor attack surface)

Trust model: `.obj/.agmat/.gltf/.AGSC/.AGPAK/.rehuman` are semi-trusted (mod/UGC); env vars and editor-picked paths are local-trust; remote surfaces are out of scope here (the rage/network audit lives in `docs\AUDIT_v22.md`).

| # | Sev | Finding | Where |
|---|-----|---------|-------|
| S-1 | **HIGH** | **OBJ face indices unvalidated** in the per-part material importer: `mesh.indices.push_back(vi[i] - 1)` with `vi[i]` straight from `sscanf_s` — index 0 wraps to `0xFFFFFFFF`, huge indices → OOB in buffer build/GPU; `v/vt(/vn)` triple grammar silently dropped (textured faces vanish, ragged triples possible) | `src\Assets\ModelImporter.cpp:48-54` (**confirmed in current tree**, matches AUDIT F-05) |
| S-2 | **HIGH** | **AGMAT loader `resize` from untrusted int**: `int count; f >> count; outCtx.subMaterials.resize(static_cast<std::size_t>(count));` — negative count → huge `size_t` → `bad_alloc`/`length_error` crash; no cap, no per-field validation of the following reads | `src\Assets\ModelImporter.cpp:147-159` (AUDIT F-05.3, confirmed) |
| S-3 | **HIGH** | **GLB/glTF loader**: uncaught `json::parse`, unchecked `bufferViews[...]` indices, unbounded `reserve(count)`, unvalidated componentType/offsets | `vendor\tinygltf\tiny_gltf.cpp` via `src\Assets\ModelImporter.cpp:105-116` (AUDIT F-04, carry-over — vendor file) |
| S-4 | **MEDIUM** | **EngineSettings raw POD memcpy** in the `.agproj` payload: padding-dependent, not endian/word-size stable, silently tolerates struct drift; no per-field range validation on load (contrast: `SceneSerializer.cpp` does this right — use it as the template) | `src\Core\ProjectSerializer\ProjectSerializer.cpp` (SerializeEngineSettingsPayload) — **[AUDIT carry-over F-15, not re-verified line-by-line here]** |
| S-5 | **MEDIUM** | **resolveAsset cache path keyed by `std::hash<std::string>`** — two packaged assets whose names collide in `std::hash` (64-bit, but adversarially constructible) overwrite each other in `%TEMP%\AG3DSceneAssets`; path is temp-dir confined (impact low). Prefer a per-archive entry index. | `src\Editor\EditorApp.cpp:5562-5593` |
| S-6 | **LOW** | **Env-var surface** (local trust): `AG3D_SCREENSHOT` (arbitrary write path, `EditorMain.cpp:1585-1595`), `AG3D_SHADER_DIR` (shader load root, `EditorApp.cpp ShaderDirectory ~:1604`), `AG3D_NO_POST`, `AG3D_NO_WATER_COPY`, `AG3D_QUIT_AFTER`, `AG3D_DEMO_CITY`, `AG3D_RAYTEST`. Document them; never use for anything privilege-bearing. | EditorMain.cpp / EditorApp.cpp |
| S-7 | **INFO** | **Good patterns verified** (keep as reference): `ModelHierarchy.cpp` OBJ parser validates `pi/ti/ni` against counts (`:565-569`); `EditorApp LoadObjFile` validates `vi` and bounds-checks `ti/ni` at use (`:690-712`); `SceneSerializer` strict sizes/finite checks (AUDIT: "use as the reference pattern"); `OpenWorldProject` loader caps counts (100k models/10k foliage/4096 water/1025² terrain) and rejects trailing data (`:1641-1821`); `LoadSceneFromPath` rejects absolute/subpath AGPAK names (`:5543-5549`); `WeaponTuningV22` parsers are line-scoped with `strtol` end-checks; `ReHumanSerializer` sanitizes after parse; vendored ImGui 1.93.0-WIP is unmodified upstream. | cited |

**Round-2 remediation order:** S-1/S-2 (mechanical, one file) → S-3 (vendor guard: try/catch + index/count caps at the `ImportModel` boundary) → S-4 (serialize settings field-by-field like SceneSerializer) → S-5 (entry-index cache names) → S-6 (docs).

---

## 3. ROUND 3+ — DETERMINISM / ROBUSTNESS (exhausted pass)

- **D-1 (V1 carry-over, confirmed):** PCG uses a private xorshift `Rng` that maps seed 0 → `0x9e3779b9u` while `ag3d::DeterministicRng` maps 0 → `0x6D2B79F5u` — same seed, different streams in PCG vs gameplay; also `<random>` include unused. `src\PCG\BuildingGenerator.cpp:112-139` + `src\Core\Math\AGMath.h` (RNG at ~:2299-2334). Consolidate on `DeterministicRng` (pinned by test T8 so the divergence cannot silently change).
- **D-2 (V3 carry-over):** four duplicate `DeterministicRng` implementations (AGMath / AIMath `:143-167` / AtmosphereMath / GameplayMath) with different helper sets. Union them in AGMath.h.
- **D-3:** `SpatialSpline::AddEvent` sorts with a `return false` comparator and `SplineEvent` has **no time field** — events are unordered and unattachable to t; `GetSegment` only serves `i < m_segments/2` while `m_segments = 2*(n-1)` (upper half returns zero vectors); `QueryRadius` tests distance to the **midpoint**, not the segment. `src\Core\Spline\SpatialSpline.cpp:146-156, :126-144, :105-123`. `MissionRunner` works around 2-point splines (docs §7) — fix the container instead.
- **D-4:** `ProceduralAnimator`: gait timer advanced **twice** per `Advance()` (in `Advance` `:64` **and** `AdvanceBiped:78`/`AdvanceQuadruped:200`) → 2× gait speed; `fmod(m_gait.timer * m_isBiped ? ... : ...)` precedence bug (`:65`); quadruped quaternions non-normalized; "tail hack" negates the Head quat w. `src\Gameplay\Animation\ProceduralAnimator.cpp`.
- **D-5:** `ActiveRagdoll` residual instability: per-iteration caps (`maxCorrection 0.1 m`, `kMaxSolverDisplacement 0.08 m`) are applied **per solver iteration** (12×) so up to ~0.96 m/frame of teleport → velocity spike `(pos−prev)/dt ≈ 57 m/s` at 60 fps. Cap displacement **per frame**, not per iteration; the energy-pump fix itself is verified present (`src\Physics\Ragdoll\ActiveRagdoll.cpp:238-244, :343-360`).
- **D-6:** legacy `TerrainSystem::FlattenRoad` walks sample positions with `i * segLen` (segment index × one segment length) instead of accumulated arc length — multi-segment splines flatten far outside the road; also `SampleWorldHeight` uses a function-local static. `src\World\Terrain\TerrainSystem.cpp:1806-1858, :1891-1894`. (The editor's real grading path is `CityRoadGridGenerator::GradeTerrain` — verify nothing calls the legacy one, then fix or delete.)
- **D-7:** `VehicleHandling.cpp:11` hard-coded `dt = 0.016f` (≈4% off 1/60) **[AUDIT carry-over V5 — tiny file, not re-read]**.
- **D-8 (verified good):** no `rand()/time()` anywhere in `src\` (echoes AUDIT §5); all PCG `Hash01` uses documented salts; traffic sim is fixed-timestep with ascending-id iteration; water/sand sims are revision-gated double buffers; `AudioV22` is bit-deterministic DSP with clamped state.

---

## 4. v22 changelog cross-check (what is actually fixed)

| Claim | Verdict |
|---|---|
| "hoisted overlay scratch vectors to reusable members" | ✅ `overlayLines`/`overlayVisibleNodes`/`visibleBuildingsScratch` are Impl members (EditorApp.cpp `:1182-1184`) |
| "cached grass texture path and per-entity albedo handles" | ✅ `grassTexturePath` member (`:1162-1163`); `entity.albedoTexturePath` gate (`:46032-46038`); height/paint uploads revision- and dirty-gated (`:42213-4331, :45233-4688`); water refraction copy is viewport-boxed (`:46066-46122`) |
| "`AG3D_QUIT_AFTER` parsed once" | ✅ (`EditorMain.cpp:1603-1610`) |
| "whiteTexture non-owning alias" | ✅ (`EditorApp.cpp:1186-1188` with the double-free comment) |
| Editor per-frame perf **complete** | ❌ see H-1 (ReHuman tick discard, mid-frame LOD upload, dust-sort, O(entities²) water checks, overlay trig) |

---

## 5. Fix plan (priority order, each independently shippable)

1. **C-1 RoadNetwork:** id-indexed lookups + cached lane lengths/LUT + incremental projection window + lane→intersection map. Highest CPU payoff; tests T3 guards the LUT.
2. **S-1/S-2 ModelImporter:** validate face indices, accept `v/vt(/vn)`, cap AGMAT count. Smallest diff, crash-class.
3. **C-2 BuildingGenerator:** world-space cell AABBs + sphere rejection, dirty-flag Integrity, budgeted/deferred LOD re-emit (reuse the retired-mesh queue already in EditorApp).
4. **H-1 EditorApp:** stop the discarded ReHuman tick (or wire the pose through); budget `UploadBuildingLod`; precompute dust sort keys (T1); cache the per-frame water-exposure pass; `break` in the collider loop; cache overlay circle LUTs + boundary heights.
5. **C-3 CityRoadGrid:** shared sorted road→intersection cuts, grid-accelerated point-in-polygon, sweep-line simplicity check.
6. **H-2/H-3:** EditorMain device-removed check + SUBMIT math; WorldStreamer always-loaded list + sort-on-dirty.
7. **M/L:** pickup spatial hash, WeaponSim scratch reuse, water-shader viewport-rect unification, delete root FoliageSystem/legacy TerrainSystem paths, S-4 settings serializer.

*Report ends. Tests: `AG3dC++\v22r_b12_tests.cpp` (10 tests, all green, `cl /std:c++20 /EHsc /O2`).*
