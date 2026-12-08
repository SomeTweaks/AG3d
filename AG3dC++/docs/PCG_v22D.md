# PCG_v22D: District Theming / City Style Profile Module (v22b)

**Module:** `src/PCG/v22b/` — `DistrictTheming.h/.cpp`, `CityStyleProfile.h/.cpp`
**Tests:** `v22pcgd_tests.cpp` (plain `main()`, `cl /std:c++20`, standalone)
**Namespace:** `ag3d::pcg::v22b`
**Dependencies:** only `src/Core/Math/AGMath.h` (DeterministicRng, HashCombine, Lerp,
Saturate) plus `src/PCG/CityRoadGridGenerator.h` (for `CityDistrictType`). No
renderer, platform, or third-party headers. Pure C++20.

## Overview

This module adds deterministic district theming and named city style profiles on
top of the existing city generators. It does **not** generate geometry itself;
it produces pure data that `CityRoadGridGenerator` lots and `BuildingGenerator`
`BuildingParams` consume.

Given a district type + seed it produces a `DistrictTheme`:
- building archetype weights (sum to 1.0) over the 14 `BuildingArchetype`
  values that mirror `ag3d::DistrictStyle` (ModernBalconyHighRise … Brutalist,
  including MiamiArtDeco, ModernGlassTower, BrickWalkUp, ArtNouveau, Brutalist
  and the downtown archetypes),
- a palette (Concrete / ArtDeco / PastelMiami) with wall/glass/trim/roof/accent
  tints plus an alternate palette and alternate-chance,
- height range (min/max floors, min/max floor height in metres),
- window density, signage probability, street prop density, palm vs oak ratio,
  roof prop density, lit fraction — all in [0,1] or positive.

Given a named profile ("MiamiVice", "GTA6Leonida", "NightCity") it produces a
parameter bundle that can be blended between two profiles by a weight in [0,1]
(for transition zones) and applied to a base district theme deterministically.

## Files

| File | Contents |
|------|----------|
| `src/PCG/v22b/DistrictTheming.h` | `DistrictType`, `BuildingArchetype`, `PaletteId`, `Color3`, `BuildingPalette`, `DistrictTheme`; mapping, theme lookup, archetype/palette selection, height helpers, validation. |
| `src/PCG/v22b/DistrictTheming.cpp` | Const deterministic theme tables (all weights sum to 1.0), selectors, `ValidateThemingTables`. |
| `src/PCG/v22b/CityStyleProfile.h` | `StyleProfileId`, `StyleProfile`; lookup, blend, apply-to-district, validation. |
| `src/PCG/v22b/CityStyleProfile.cpp` | Profile tables (MiamiVice / GTA6Leonida / NightCity), `BlendProfiles`, `ApplyProfileToDistrict`, `ValidateProfiles`. |
| `v22pcgd_tests.cpp` | Plain `main()` regression suite (860 checks). |

## API reference

### DistrictTheming

```cpp
enum class DistrictType : std::uint8_t {
    DowntownHighRise = 0, MidtownShops = 1, Industrial = 2, Suburban = 3,
    Residential = 4, Beachfront = 5, Marina = 6, Historic = 7
};

DistrictType DistrictForCityDistrict(CityDistrictType cityDistrict);
DistrictType DistrictByName(std::string_view name);   // case-insensitive
std::string_view DistrictName(DistrictType district);

const DistrictTheme& ThemeForDistrict(DistrictType district);
BuildingArchetype SelectArchetype(const DistrictTheme&, DeterministicRng& rng);
const BuildingPalette& SelectPalette(const DistrictTheme&, DeterministicRng& rng);
float DistrictHeightMinMeters(DistrictType district);
float DistrictHeightMaxMeters(DistrictType district);
bool ValidateThemingTables(std::string& outError);
```

`ThemeForDistrict` returns a const reference to a static table — identical input
always returns identical output (bit-deterministic).

### DistrictTheme (key fields)

```cpp
struct DistrictTheme {
    DistrictType district;
    std::array<float, kArchetypeCount> archetypeWeights;  // sums to 1.0
    BuildingPalette primaryPalette, alternatePalette;
    float alternateChance;            // [0,1]
    int minFloors, maxFloors;         // >= 1, max >= min
    float minFloorHeight, maxFloorHeight;  // metres, > 0
    float windowDensity;              // [0,1]
    float signageProbability;         // [0,1]
    float streetPropDensity;          // [0,1] props per sidewalk metre
    float palmOakRatio;               // [0,1] 1 = all palm
    float roofPropDensity;            // [0,1]
    float litFraction;                // [0,1] upper-floor rooms lit
};
```

### CityStyleProfile

```cpp
enum class StyleProfileId : std::uint8_t { MiamiVice = 0, GTA6Leonida = 1, NightCity = 2 };

struct StyleProfile {
    StyleProfileId id;
    std::string name;
    std::array<float, kArchetypeCount> archetypeSkew{};   // added to theme weights
    BuildingPalette palette;
    float paletteBlendWeight;         // [0,1]
    int minFloors, maxFloors;
    float minFloorHeight, maxFloorHeight;
    float windowDensity, signageProbability, streetPropDensity, palmOakRatio;
    float roofPropDensity, litFraction, variationStrength;  // [0,1]
};

const StyleProfile& ProfileById(StyleProfileId id);
const StyleProfile& ProfileByName(std::string_view name);
StyleProfile BlendProfiles(const StyleProfile& a, const StyleProfile& b, float weight);
DistrictTheme ApplyProfileToDistrict(const DistrictTheme& baseTheme,
                                     const StyleProfile& profile,
                                     std::uint32_t seed,
                                     DistrictType district);
bool ValidateProfiles(std::string& outError);
```

`BlendProfiles` clamps `weight` to [0,1], lerps all floats and palette colours,
and takes the palette id from the dominant contributor. `ApplyProfileToDistrict`
adds `archetypeSkew * variationStrength` to the base weights and re-normalizes,
lers palette colours toward the profile palette, clamps the profile's floor
range to sane bounds, and applies deterministic per-seed jitter to the density
parameters.

## Default theming (district -> profile)

| District | Primary palette | Height (floors) | Window | Signage | Street props | Palm:oak | Notes |
|----------|-----------------|-----------------|--------|---------|--------------|----------|-------|
| DowntownHighRise | Concrete | 18–60 | 0.85 | 0.30 | 0.55 | 0.15 | glass towers |
| MidtownShops | Concrete | 3–9 | 0.60 | 0.70 | 0.85 | 0.25 | dense shop signs |
| Industrial | Concrete | 1–4 | 0.15 | 0.10 | 0.15 | 0.05 | warehouses |
| Suburban | Concrete | 1–3 | 0.55 | 0.15 | 0.40 | 0.35 | low-rise |
| Residential | Concrete (+PastelMiami alt 20%) | 2–16 | 0.65 | 0.10 | 0.50 | 0.55 | mixed |
| Beachfront | PastelMiami | 6–24 | 0.75 | 0.55 | 0.80 | 0.90 | Miami colors |
| Marina | Concrete (+PastelMiami alt 20%) | 1–8 | 0.50 | 0.35 | 0.55 | 0.70 | port |
| Historic | Concrete | 2–6 | 0.50 | 0.20 | 0.65 | 0.20 | low-rise masonry |

Named profiles:
- **MiamiVice** — PastelMiami, skews MiamiArtDeco + ModernGlassTower, 6–30
  floors, palm-oak 0.90, neon signage 0.65.
- **GTA6Leonida** — PastelMiami/Concrete blend, skews mid-rise + warehouse +
  art-deco, 2–22 floors, palm-oak 0.80, signage 0.55.
- **NightCity** — Concrete, skews high-rise + glass + brutalist, 12–80 floors,
  window/signage density ~0.9/0.85, palm-oak 0.05 (dark neon city).

## Integration checklist

### CityRoadGridGenerator (`ag3d::pcg`)

Each `CityLot` already carries `district` (`CityDistrictType`) and a
`buildingStyleHint` (`uint8_t` holding an `ag3d::DistrictStyle`). To consume
v22b theming:

1. Include `PCG/v22b/DistrictTheming.h` (renderer-free).
2. In `Generate`, after computing each lot's district:
   ```cpp
   ag3d::pcg::v22b::DistrictType v22bDistrict =
       ag3d::pcg::v22b::DistrictForCityDistrict(lot.district);
   const auto& theme = ag3d::pcg::v22b::ThemeForDistrict(v22bDistrict);
   ```
3. Derive per-lot placement hints deterministically from the theme + a lot salt:
   ```cpp
   ag3d::DeterministicRng lotRng(
       ag3d::HashCombine(settings.seed, static_cast<uint32_t>(lotIndex)));
   lot.buildingStyleHint = static_cast<uint8_t>(
       ag3d::pcg::v22b::SelectArchetype(theme, lotRng));
   lot.buildingFootprintX / Z  // from theme height range if desired
   ```
4. Street props: use `theme.streetPropDensity` and `theme.palmOakRatio` to bias
   `CityStreetPropType::PalmTree` vs other trees along sidewalks/promenades.
5. Keep `buildingStyleHint` within the serialized `DistrictStyle` range
   (0–13) so old saves remain readable; v22b archetypes match those IDs exactly.

### BuildingGenerator (`ag3d`)

`BuildingGenerator` does not include v22b (decoupled). The editor / city builder
glue layer translates a `DistrictTheme` into `BuildingParams`:

```cpp
ag3d::BuildingParams p;
p.style = static_cast<ag3d::DistrictStyle>(SelectArchetype(theme, rng));
p.seed = lotSeed;
p.floors = theme.minFloors + rng.NextInt(0, theme.maxFloors - theme.minFloors + 1);
// ground + upper floor height from theme.minFloorHeight/maxFloorHeight
p.litFraction = theme.litFraction;
Building b = ag3d::Building::Generate(p);   // LOD0–LOD2, static, non-destructible
```

Notes:
- All v22b archetypes (incl. MiamiArtDeco, ModernGlassTower, BrickWalkUp,
  ArtNouveau, Brutalist) are **static / non-destructible** in BuildingGenerator,
  matching `IsNonDestructibleDowntownStyle`.
- BuildingGenerator enforces monotonic tier tapering (`upper <= lower` footprint)
  and emits LOD0–LOD2 meshes of `BuildingVertex` (48 bytes), Y-up, left-handed,
  clockwise front-face winding (`FrontCounterCounterClockwise = FALSE`).

### Determinism & validation

Call `ValidateThemingTables(outError)` and `ValidateProfiles(outError)` at
startup; they assert finite values, weights summing to 1, positive heights, and
densities in [0,1]. The standalone test suite (`v22pcgd_tests.cpp`) covers:
- theme/profile determinism (same seed → identical output),
- archetype weights sum to 1,
- district → palette mapping stable,
- no NaN anywhere,
- blend weights clamp to [0,1].

## Build & run (standalone)

From the `AG3dC++` root:

```cmd
:: Build
cmd /c vcvars64 + cl /std:c++20 /EHsc /I src v22pcgd_tests.cpp src\PCG\v22b\*.cpp /Fe:F:\WinTemp\v22pcgd_tests.exe

:: Run (twice to confirm deterministic, identical output)
F:\WinTemp\v22pcgd_tests.exe
F:\WinTemp\v22pcgd_tests.exe
```

Expected: `860 / 860 checks passed` then `ALL TESTS PASSED`, exit code 0,
byte-identical output across runs.

## What was verified

- `ValidateThemingTables` and `ValidateProfiles` return true (all tables finite,
  weights sum to 1, heights positive, densities in [0,1], no NaN).
- Theme determinism: every district's theme is identical across repeated calls.
- Archetype selection determinism: same seed RNG → same picks, all within
  nonzero-weight archetypes.
- Profile lookup by id and case-insensitive name is stable.
- NightCity signature (tall 12–80 floors, window/signage ≥0.8, palm-oak ≤0.1)
  and MiamiVice signature (palm-oak ≥0.8, PastelMiami palette) hold.
- `ApplyProfileToDistrict` is deterministic and produces valid themes (weights
  sum to 1, positive heights, max ≥ min floors).
- `BlendProfiles` clamps out-of-range weights to 0/1 and matches the extremes;
  the 0.5 blend lies between inputs; output is deterministic.
- Full NaN scan across all districts, profiles, and a 0.333 blend is clean.
