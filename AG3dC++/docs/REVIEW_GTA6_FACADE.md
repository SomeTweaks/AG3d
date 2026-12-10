# GTA VI–style facade pass — `BuildingGenerator.cpp` + `BuildingPBR.hlsl`

Scope: exactly the two files named in the directive. No header, test, editor or
other PCG/shader file was edited. Everything stays deterministic per seed and
within the three existing contracts (48-byte vertex, monotonic tier taper,
clockwise front faces).

## What changed in `src\PCG\BuildingGenerator.cpp`

* `196` — new shared `PastelWall(variant, out)` table: 8 Miami hues (coral,
  seafoam, butter, lavender, sky-aqua, peach, pistachio, blush-lilac).
* `884` — `MidtownShopBlock` now has four wall families (brick / stucco /
  cream / pastel) instead of three; the pastel case drives the whole tier.
* `1161` — `MiamiArtDeco` uses the shared 8-colour palette; `ArtNouveau`
  (`1317`) picks a pastel 55 % of the time. Deco and Nouveau upper tiers get
  shallow 0.70 / 0.85 m balconies.
* `1640` — `BuildFacade` assigns one of four window languages per masonry bay
  from the deterministic RNG: plain, twin (centre mullion), ribbon (low sill,
  high head), arched (segmental lintel). A subset of curtain-wall bays gets a
  centre transom. Only the existing `kCellWin*` flags are used — no new header
  fields, no change to destruction/health.
* `1798` / `2297` — the same four window languages are projected onto rounded
  masonry shells (`BuildCurvedFacade` → `EmitCurvedTier`), so Art Nouveau and
  rounded civic tiers are not stuck with one punched rectangle.
* `1720` — irregular compact juliet balconies on a subset of masonry bays
  (Midtown, BrickWalkUp, ArtDeco, ArtNouveau), breaking up the previous
  continuous-band / no-balcony dichotomy.
* `1953` — `AddSigns`: 3 names + a dedicated neon colour per shop theme, a
  second fascia name on wide frontages, and a projecting blade sign on the +X
  wall (`right x up == normal` maintained; glyph string reversed so it reads
  correctly from the front street).
* `2088` — street plinth: a dark polished-granite perimeter skirt with a thin
  metal reveal cap. Built from `EmitSideBox` bands, not a solid box, so the
  modelled shop interior at y≈0.11 remains visible through the glass.
* `2773` — `EmitFacadeDetailed` emits the four window languages at LOD0: twin
  splits the pane, ribbon widens it, arched adds five lintel segments; all keep
  the same watertight four-piece wall tiling and CW winding.
* `3029` — dentil cornice course (projecting metal blocks + shadow reveal) on
  Deco / Nouveau / Civic / Limestone / Midtown tiers, LOD0 only.

## What changed in `src\Shaders\BuildingPBR.hlsl`

* `537` / `546` — `PastelMask()` classifies high-value wall tints (with a wider
  chroma gate for warm coral/peach hues) and `StuccoPastel()` gives them a matte
  fine-aggregate finish, so brick, raw concrete and pastel render are three
  visibly different materials while all still live in material slot 0.
* `668` — the linear albedo clamp keeps the 0.72 ceiling for white concrete but
  raises it to 0.88 for pastels, so the hue survives the ACES shoulder.
* `505` — brick coursing is now value-gated, so a sun-bleached coral pastel is
  not mistakenly tiled as red brick; `513` adds a minority of cream/ochre
  bricks to genuine brick walls.
* `558` — `NightWindowGlow()`: lit rooms (tagged by the generator with their
  warm/cool lamp tint in the glass vertex colour) radiate gently after dusk;
  dark panes keep only their analytic sky reflection. Applied to slots 1 and 5
  (`704`, `744`), with the loggia glow damped by its cavity AO.
* `726` — shop lettering / beacons go from `0.80 + 0.55·night` to
  `0.70 + 1.05·night`: subtler by day, genuinely bright at night.

## What looks different (measured, 8 seeds × 14 styles, 24×18 m footprint, 10 floors)

Averages per building, pre-change → post-change (LOD0):

| Style | triangles | window-flag bays | signs | distinct wall tints |
|-------|-----------|------------------|-------|---------------------|
| Midtown shop block (2) | 6,816 → 9,887 | 0 → 103 | 1 → 3 | 3 → 5 |
| Art Deco (9) | 6,316 → 10,307 | 0 → 129 | 1 → 2 | 5 → 6 |
| Brick walk-up (11) | 6,334 → 8,884 | 0 → 124 | 1 → 2 | 1 → 6 |
| Art Nouveau (12, rounded tiers) | 7,714 → 8,122 | 0 → 59 (curved `ring` panels) | 1 → 3 | 1 → 6 |
| Modern tower (0) | 10,217 → 10,425 | 0 → 16 | 1 → 2 | 4 → 4 |

Metal-trim vertices roughly double or triple on the decorated styles
(e.g. Civic Center 620 → 1,772), which is the visible cornice/frame/detail
increase. The added cost is LOD0-only; LOD1/LOD2 keep one glazed ribbon per
floor.

Visually: pastel rendered streets instead of a uniform cream/red block; four
window languages instead of one punched rectangle; shallow iron-and-glass
balconies on selected bays; granite plinth and dentil cornices ground the
street wall; storefronts carry two to three differently coloured illuminated
names plus a blade sign; after dusk the lit upper-floor windows and the signage
actually emit, with warm/cool variation per room.

## Contracts & verification

* `BuildingVertex` is untouched → `static_assert(sizeof == 48)` still holds.
* Tier footprints, `lean` and the subset-clamp loop are untouched → taper test
  still holds for all 14 styles × 3 seeds.
* Every new quad/box goes through `MeshEmitter::Quad` / `EmitSideBox`, so the
  clockwise front-face test still passes for both opaque and split-glass meshes
  (`building_generator_tests.exe`: exit 0).
* `dxc.exe` (Windows SDK 10.0.26100.0): `VSMain`/`PSMain` compiled at
  `vs_5_0`, `ps_5_0`, `vs_6_0`, `ps_6_0` — 4/4 clean.
* `fxc.exe /Ges /WX`: `VSMain`/`PSMain` at `vs_5_0`/`ps_5_0` — 2/2 clean, so
  the editor's runtime D3DCompile path is unaffected.
* `cmake --build ... --target building_generator_tests` — clean; the test
  binary passes all CW-winding, taper, indestructible-archetype and
  split-glass checks for 14 styles × 3 seeds.
* Extra out-of-tree harness (32 seeds × 14 styles, 1,344 LOD meshes):
  deterministic hashes, in-range indices and monotonic taper all pass;
  `sizeof(BuildingVertex) == 48`.
* Full project build is currently blocked by one unrelated in-flight edit:
  `src\AI\v22\TrafficVehicle.cpp` references `m_releaseIntersection`, which
  does not exist in `TrafficVehicle.h`. That file belongs to another agent and
  is outside this directive's zone, so it was deliberately not touched.
  `ctest -C Release -E v22r_g05_tests` is **100 % green (31/31)**; the excluded
  test is `Not Run` only because of that external compile error. Full
  `ctest -C Release` should return to 32/32 as soon as the other agent's edit
  lands.

## Files touched

* `AG3dC++\src\PCG\BuildingGenerator.cpp`
* `AG3dC++\src\Shaders\BuildingPBR.hlsl`
* `AG3dC++\docs\REVIEW_GTA6_FACADE.md` (this report)
