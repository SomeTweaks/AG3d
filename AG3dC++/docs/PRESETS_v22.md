# PRESETS_v22 — Named Quality Presets (Low / Medium / High / SeriesS / SeriesX)

Deterministic, self-contained quality-preset module for v22. It bundles the
performance-critical graphics scalars behind one user-facing knob and exposes a
**serialize-to-string INI API** for the lead to wire into the existing settings
INI (`default_settings.ini` / `EngineSettings` save path). No file I/O, no
D3D12, no platform headers, no `rand()`, no `time()`, no static mutable state.

## Files

| File | Purpose |
|---|---|
| `src/Core/EngineSettings/v22/QualityPresets.h` | POD `QualityPreset`, `QualityTier`, bounds constants, API |
| `src/Core/EngineSettings/v22/QualityPresets.cpp` | constexpr preset table, clamping, INI serialize/parse |
| `v22g_presets_tests.cpp` | 2222 checks, plain `main()` + `Require()` (repo convention) |
| `docs/PRESETS_v22.md` | this document |

No existing file was modified; `CMakeLists.txt` was **not** touched (the lead
adds `src/Core/EngineSettings/v22/*.cpp` to the settings target when wiring).

## API (`ag3d::settings::v22`)

```cpp
enum class QualityTier : std::uint8_t { Low, Medium, High, SeriesS, SeriesX };

struct QualityPreset {           // POD, trivially copyable, ImGui-bindable
    char  name[32];              // "Low"/"Medium"/"High"/"SeriesS"/"SeriesX"
    float frameBudgetMs;         // 16.6 (60 FPS) or 33.3 (30 FPS) for built-ins
    int   shadowResolution;      // power of two, [256, 4096]
    int   cloudRaymarchSteps;    // volumetric cloud ray-march steps, [1, 128]
    int   waterSteps;            // water ray-march steps, [1, 64]
    float foliageDensity;        // [0,1]
    int   grassClumps;           // [0, 262144]
    bool  aoEnabled;             // "rt_ao_enabled"
    bool  bloomEnabled;          // "bloom_enabled"
    float drsMinScale;           // dynamic resolution floor, [0,1]
    bool  vsync;                 // "vsync_enabled"
};

const QualityPreset& GetQualityPreset(QualityTier tier) noexcept;   // OOR -> Medium
bool  TryGetQualityPreset(std::string_view name, QualityPreset& out) noexcept;
      // unknown name -> out = DefaultQualityPreset() AND returns false
bool  TryParseQualityTier(std::string_view name, QualityTier& out) noexcept; // case-insensitive
std::string_view QualityTierName(QualityTier tier) noexcept;
QualityPreset DefaultQualityPreset() noexcept;                      // Medium copy
QualityPreset ClampToPhysicalBounds(QualityPreset p) noexcept;      // NaN->min, pow2-floor shadow
std::string   SerializeQualityPreset(const QualityPreset& preset);  // total: clamps first
bool          ParseQualityPreset(std::string_view text, QualityPreset& out);
bool  IsPowerOfTwo(int v) noexcept;
int   FloorPowerOfTwo(int v) noexcept;                              // >=1
```

### Parse contract

* Recognized keys overwrite only their fields of `out`; **unknown keys and
  unknown lines are ignored** (forward compatibility inside the lead's INI).
* No `preset_name` line -> name becomes `"Custom"`.
* Returns `true` iff at least one recognized key was found **and** every
  recognized key held a well-formed value (`"shadow_resolution=abc"` -> false).
* Every numeric field is clamped to physical bounds before returning, so a
  parsed preset is always physical (NaN parses as a value and clamps to min).
* Tolerates `\r\n`, blank lines, spaces around `=`, bool spellings
  `true/false/1/0/yes/no/on/off` (case-insensitive).
* Floats serialize with the shortest decimal form that bit-round-trips
  (≤ 9 significant digits, IEEE-754 binary32) — `16.6`, not `16.6000003814…`.

## Preset table

| Field | Low | Medium | High | SeriesS | SeriesX |
|---|---|---|---|---|---|
| frameBudgetMs | 33.3 | 16.6 | 16.6 | 33.3 | 16.6 |
| shadowResolution | 512 | 1024 | 2048 | 1024 | 4096 |
| cloudRaymarchSteps | 8 | 16 | 24 | 12 | 32 |
| waterSteps | 4 | 8 | 12 | 6 | 20 |
| foliageDensity | 0.35 | 0.6 | 0.8 | 0.5 | 1.0 |
| grassClumps | 2000 | 6000 | 12000 | 4000 | 20000 |
| aoEnabled | false | true | true | true | true |
| bloomEnabled | false | true | true | true | true |
| drsMinScale | 0.5 | 0.6 | 0.66 | 0.6 | 0.75 |
| vsync | false | true | true | true | true |

* Strict quality ladder **Low < Medium < High < SeriesX** holds on every
  quality scalar (shadow res, cloud/water steps, foliage density, grass
  clumps, DRS min scale) — enforced both by `static_assert` and by tests.
* **SeriesS is deliberately exempt** from the ladder: it is a console hardware
  profile whose identity is the 33.3 ms (30 FPS) budget with a Medium-class
  post stack; its cost scalars sit between Low and Medium. SeriesX is at or
  above High everywhere.
* **Default preset = Medium** (`kDefaultQualityTier`), matching the engine's
  safe default; unknown tier/name requests fall back to it.

## Serialized INI format (fixed order, 11 lines, `\n` endings)

Serialized default (Medium) preset — canonical form:

```ini
preset_name=Medium
frame_budget_ms=16.6
shadow_resolution=1024
volumetric_steps=16
water_steps=8
foliage_density=0.6
grass_clumps=6000
rt_ao_enabled=true
bloom_enabled=true
drs_min_scale=0.6
vsync_enabled=true
```

### Key mapping to the existing settings

| Preset field | INI key | Origin |
|---|---|---|
| frameBudgetMs | `frame_budget_ms` | new (16.6 = 60 FPS, 33.3 = 30 FPS) |
| shadowResolution | `shadow_resolution` | new (complements `EngineSettings::Shadows` cascades) |
| cloudRaymarchSteps | `volumetric_steps` | **existing** `default_settings.ini` key (clouds march steps) |
| waterSteps | `water_steps` | new |
| foliageDensity | `foliage_density` | new |
| grassClumps | `grass_clumps` | maps to `EngineSettings::Grass.max_grass_patches` |
| aoEnabled | `rt_ao_enabled` | **existing** `default_settings.ini` key |
| bloomEnabled | `bloom_enabled` | **existing** (`default_settings.ini` + `EngineSettings::PostProcess`) |
| drsMinScale | `drs_min_scale` | new (pairs with `fsr.quality_level`) |
| vsync | `vsync_enabled` | maps to `EngineSettings::Rendering.vsync_enabled` |
| — | `preset_name` | which built-in tier the block came from / "Custom" |

### Golden hash (pinned)

FNV-1a 64 over the serialized default (Medium) preset text, pinned in
`v22g_presets_tests.cpp`:

```
golden default-preset hash = 0x298C7AE3349E4912  (210 bytes)
```

Do not change the format without updating this pin and this document.

## Lead wiring (nothing done yet — API is ready)

1. Add `src/Core/EngineSettings/v22/QualityPresets.cpp` to the settings target
   in `CMakeLists.txt` (header is self-contained).
2. In the settings INI writer: append
   `SerializeQualityPreset(currentPreset)` under a section or as its own block.
3. In the loader: call `ParseQualityPreset(text, preset)`; `false` means the
   block was absent/garbage — keep defaults (already physical).
4. UI: one combo over the five tier names + `TryGetQualityPreset`, then copy
   the mapped fields into `EngineSettings` (table above). `preset_name` is
   informational; the scalars are the source of truth.

## Tests — `v22g_presets_tests.cpp` (PASS 2222/2222, exit 0)

| Test | Covers |
|---|---|
| `TestBuiltInPresetsPhysicalBounds` | budget exactly 16.6/33.3 (bit-equal), shadow pow2 ≤ 4096, steps in bounds, densities in [0,1] finite, idempotent clamp, OOR tier fallback |
| `TestQualityOrdering` | strict Low<Medium<High<SeriesX on all 6 quality scalars; default = Medium |
| `TestIniRoundTrip` | serialize→parse bit-equal for all 5 presets; re-serialize is canonical (byte-identical); 11 lines; pure serializer |
| `TestParseTolerantFormatting` | CRLF / blank lines / unknown keys / padded `=`; no-recognized-key → false; `preset_name`-only block; missing name → "Custom" |
| `TestUnknownPresetFallback` | unknown/empty name → default preset + `false`; case-insensitive lookup; tier parse |
| `TestParseMalformedAndBounds` | malformed values rejected, out stays physical; out-of-bounds clamps (777→512 pow2, NaN budget→min); all bool spellings; pow2 helpers |
| `TestGoldenHashDefaultPreset` | pinned golden FNV-1a `0x298C7AE3349E4912`; 1000× serialization identical |

## Checklist

- [x] Only new files created; zero existing files modified; `CMakeLists.txt` untouched
- [x] Deterministic: no `rand()` / `time()` / static mutable state; constexpr preset table
- [x] `static_assert` + tests enforce bounds (budget 16.6/33.3, pow2 shadow ≤ 4096, densities [0,1])
- [x] Strict Low<Medium<High<SeriesX ordering on quality scalars (SeriesS exempt, documented)
- [x] INI round-trip bit-exact; canonical re-serialize; tolerant parser; malformed → false
- [x] Unknown preset name → default fallback + `false`
- [x] Golden hash `0x298C7AE3349E4912` pinned after manual verification
- [x] Build: `cl /std:c++20 /EHsc /I src v22g_presets_tests.cpp src\Core\EngineSettings\v22\*.cpp /Fe:F:\WinTemp\v22g_tests.exe` — clean
- [x] Run: `F:\WinTemp\v22g_tests.exe` → `PASS: 2222/2222 checks`, exit 0
- [x] Byte-identical output across repeated process runs (determinism cross-check)
