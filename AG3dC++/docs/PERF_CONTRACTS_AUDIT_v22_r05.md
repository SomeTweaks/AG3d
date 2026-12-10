# AG3D v22 Performance & Contracts Audit — Round 3

**Scope:** `F:\AG3D\AG3dC++\src` — per-frame allocation hotspots, contract compliance, budget risks.  
**Date:** 2026-12-10

---

## Per-Frame Allocation Hotspots (from AUDIT_v22.md §4 + verification)

| # | File:Line | Issue | Risk |
|---|-----------|-------|------|
| 1 | `EditorApp.cpp:11844-11882` | Rebuild world/inverseWorld/AABB per entity per frame | High — O(n) mat4 + 8 corners × entity count |
| 2 | `EditorApp.cpp:11897` | `LoadTexture("grass.bmp")` allocates path+string per entity per frame | High — heap alloc in render loop |
| 3 | `EditorApp.cpp:12686-12688` | Same `LoadTexture` per entity for albedo | High |
| 4 | `EditorApp.cpp:13445-13446` | `std::vector<LineVertex> lines; reserve(512)` per frame | Medium — 3 heap allocs/frame |
| 5 | `EditorApp.cpp:12784-12785` | `visibleBuildings.reserve(...)` per frame | Medium |
| 6 | `EditorApp.cpp:13509-13510` | `visibleNodes.reserve(...)` per frame | Medium |
| 7 | `EditorApp.cpp:13008-13055` | ~15k `MeshVertex` push_back + 735 KB memcpy + sort per frame | High — particle system |
| 8 | `EditorApp.cpp:12822-12828` | `UploadBuildingLod()` called **inside render loop** on LOD change | Critical — D3D12 CreateCommittedResource mid-frame |
| 9 | `EditorApp.cpp:7614-7638` | Camera-grid crossing rebuilds 129×129 sand patch (83k height samples) + GPU buffers | High — frame hitch |
| 10 | `EditorApp.cpp:11582-11605` | ReHuman `Update()` per character, result discarded | Medium — wasted CPU |
| 11 | `EditorMain.cpp:1684-1689` | `std::getenv("AG3D_QUIT_AFTER")` + `std::atol` every frame | Low — syscall overhead |
| 12 | `CityRoadGridGenerator.cpp:1200-1217` | O(n²) collinear cleanup with restart-after-erase | Generation-time hitch (not per-frame) |

**Fix Pattern:** Hoist scratch vectors to `Impl` members with `clear()`, cache `Texture2D*` handles, pre-warm LODs, dirty-flag static entity transforms.

---

## Contract Compliance (ENGINE_DOCS.md:179-181)

| Contract | Status | Evidence |
|----------|--------|----------|
| Y-up | ✅ | `BuildingGenerator.h:8` Y=0 street level; `EditorApp.cpp:9832` up=(0,1,0,0) |
| Left-handed | ✅ | `XMMatrixPerspectiveFovLH`, `XMMatrixLookAtLH` throughout |
| CW winding | ✅ Code / ⚠️ Doc | `EditorApp.cpp:2790,3132` set `FrontCounterClockwise=FALSE`; `EditorMain.cpp:5-8` has stale v16 stamp |
| BuildingVertex == 48B | ✅ | `BuildingGenerator.h:52-58` `static_assert` |
| Monotonic tier taper | ✅ Code / ⚠️ Guard | Clamping unconditional; final `assert` disabled in Release |
| C++20 | ✅ | `CMakeLists.txt:4-5` |
| D3D12 | ✅ | Renderer is D3D12-only |
| Shader Model 5.0 | ✅ Build / ❌ Website | All `vs_5_0`/`ps_5_0`; `Website/index.html:200` claims "SM 6.0+" |
| 33.3ms/30FPS Series S | ⚠️ Not demonstrated | No automated gate; `ReHumanLod.h:31` hardcodes 16.667ms budget |

**Action:** Fix website SM claim; add Series S capture asserting `frameMs <= 33.3`; parameterize ReHuman budget per platform.

---

## Budget Risks

- **No automated 33.3ms gate exists** — only CPU logs in `EditorMain.cpp:1659-1673` and `EditorApp.cpp:11560-11578`
- **ReHuman budget mismatch:** `ReHumanLod.h:31` = 16.667ms (60 FPS) vs Series S target 33.3ms (30 FPS) — over-restrictive but not a breach
- **Particle system** (`EditorApp.cpp:13008-13055`) does 15k vertex pushes + sort per frame — profile on Series S
- **Sand simulation** grid rebuild on camera crossing — amortize across frames

---

## Quick Wins (≤1 hour each)

1. Hoist `lines`, `visibleBuildings`, `visibleNodes` to `Impl` members (`EditorApp.cpp`)
2. Cache `Texture2D*` for grass/albedo at entity load time (`EditorApp.cpp`)
3. Move `UploadBuildingLod()` to background thread or budget N uploads/frame
4. Cache `AG3D_QUIT_AFTER` at startup (`EditorMain.cpp`)
5. Add `static_cast<uint64_t>` to size multiplications in serializers

---

*End of Round 3.*