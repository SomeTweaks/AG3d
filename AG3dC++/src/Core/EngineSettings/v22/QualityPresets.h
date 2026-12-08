// =============================================================================
//  Core/EngineSettings/v22/QualityPresets.h
//  AG3D — named quality presets over the engine settings scalars (v22).
//
//  Five deterministic named profiles that bundle the performance-critical
//  graphics scalars into one user-facing knob:
//
//      Low       30 FPS budget, minimal shadows/volume/foliage, post off.
//      Medium    60 FPS budget, balanced (this is the engine default preset).
//      High      60 FPS budget, photorealistic reference (matches the
//                EngineSettings.h inline defaults in spirit).
//      SeriesS   Xbox Series S hardware profile: 33.3 ms budget (30 FPS),
//                Medium-class post stack, cost scalars pulled between
//                Low and Medium. Exempt from the strict Low<Medium<High<
//                SeriesX scalar ordering — it is a hardware profile, its
//                identity is the 33.3 ms frame budget.
//      SeriesX   Xbox Series X hardware profile: 16.6 ms budget, every
//                quality scalar at or above High.
//
//  Field -> existing settings mapping (keys of default_settings.ini and
//  EngineSettings.h the lead wires these into):
//      frameBudgetMs      -> (new) per-frame CPU+GPU budget in milliseconds;
//                            16.6 == 60 FPS, 33.3 == 30 FPS.
//      shadowResolution   -> shadow map resolution (power of two, <= 4096;
//                            complements EngineSettings::Shadows cascades).
//      cloudRaymarchSteps -> default_settings.ini "volumetric_steps"
//                            (rt_clouds march steps).
//      waterSteps         -> (new) water surface ray-march steps.
//      foliageDensity     -> (new) foliage/vegetation density multiplier.
//      grassClumps        -> EngineSettings::Grass "max_grass_patches".
//      aoEnabled          -> default_settings.ini "rt_ao_enabled".
//      bloomEnabled       -> default_settings.ini "bloom_enabled" /
//                            EngineSettings::PostProcess "bloom_enabled".
//      drsMinScale        -> (new) dynamic-resolution-scaling floor in [0,1].
//      vsync              -> EngineSettings::Rendering "vsync_enabled".
//
//  Persistence contract (the lead wires the file I/O later):
//      SerializeQualityPreset(preset) -> flat "key=value" INI text in the
//      default_settings.ini style (\n line endings, fixed key order);
//      ParseQualityPreset(text, out) -> fills `out` from such text, ignoring
//      unknown keys, clamping every recognized value to physical bounds.
//      Round-trip serialize->parse is bit-exact for all fields.
//
//  Hard constraints (same contract as src/Audio/v22, src/Gameplay/v22,
//  src/PCG/v22): C++20, no platform headers, no D3D12, no rand(), no time(),
//  no static mutable state. The preset table is const; identical inputs give
//  bit-identical output on every run.
// =============================================================================

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace ag3d::settings::v22 {

// -----------------------------------------------------------------------------
//  Quality tiers. Numeric order == intended quality order for the PC tiers.
//  SeriesS/SeriesX are console hardware profiles (see header comment).
// -----------------------------------------------------------------------------
enum class QualityTier : std::uint8_t {
    Low = 0,
    Medium = 1,
    High = 2,
    SeriesS = 3,
    SeriesX = 4,
};

inline constexpr int kQualityTierCount = 5;

// Default tier returned/used when a request cannot be resolved.
inline constexpr QualityTier kDefaultQualityTier = QualityTier::Medium;

// -----------------------------------------------------------------------------
//  Physical bounds. ParseQualityPreset clamps every recognized value into
//  these; the built-in presets satisfy them exactly (tested in
//  v22g_presets_tests.cpp).
// -----------------------------------------------------------------------------
inline constexpr float kMinFrameBudgetMs     = 1.0f;
inline constexpr float kMaxFrameBudgetMs     = 250.0f;
inline constexpr float kMinDensity           = 0.0f;   // foliage / DRS scale
inline constexpr float kMaxDensity           = 1.0f;
inline constexpr int   kMinShadowResolution  = 256;    // power of two
inline constexpr int   kMaxShadowResolution  = 4096;   // power of two
inline constexpr int   kMinCloudRaymarchSteps = 1;
inline constexpr int   kMaxCloudRaymarchSteps = 128;
inline constexpr int   kMinWaterSteps        = 1;
inline constexpr int   kMaxWaterSteps        = 64;
inline constexpr int   kMaxGrassClumps       = 262144;
// Preset name buffer capacity in QualityPreset (null-terminated).
inline constexpr std::size_t kPresetNameCapacity = 32;

// -----------------------------------------------------------------------------
//  Preset data. POD (trivially copyable), plain public fields only; safe to
//  bind to ImGui directly and bit-compare with memcmp.
// -----------------------------------------------------------------------------
struct QualityPreset {
    char  name[kPresetNameCapacity] = "Custom"; // "Low"/"Medium"/"High"/"SeriesS"/"SeriesX"
    float frameBudgetMs = 16.6f;      // 16.6 (60 FPS) or 33.3 (30 FPS) for built-ins
    int   shadowResolution = 1024;    // power of two, [256, 4096]
    int   cloudRaymarchSteps = 16;    // volumetric cloud ray-march steps
    int   waterSteps = 8;             // water ray-march steps
    float foliageDensity = 0.6f;      // [0,1]
    int   grassClumps = 6000;         // [0, 262144]
    bool  aoEnabled = true;           // ambient occlusion ("rt_ao_enabled")
    bool  bloomEnabled = true;        // bloom ("bloom_enabled")
    float drsMinScale = 0.6f;         // dynamic resolution scaling floor, [0,1]
    bool  vsync = true;               // vertical sync ("vsync_enabled")
};

// -----------------------------------------------------------------------------
//  Preset access.
// -----------------------------------------------------------------------------

// Preset by tier. Out-of-range tier falls back to the default tier.
[[nodiscard]] const QualityPreset& GetQualityPreset(QualityTier tier) noexcept;

// Preset by (case-insensitive) name, e.g. "High", "seriesx".
// Unknown name: fills `out` with DefaultQualityPreset() and returns false.
[[nodiscard]] bool TryGetQualityPreset(std::string_view name, QualityPreset& out) noexcept;

// Tier from (case-insensitive) name. Unknown name returns false, `out` untouched.
[[nodiscard]] bool TryParseQualityTier(std::string_view name, QualityTier& out) noexcept;

// Canonical name of a tier ("Low", "Medium", "High", "SeriesS", "SeriesX").
[[nodiscard]] std::string_view QualityTierName(QualityTier tier) noexcept;

// Copy of the default preset (Medium). Deterministic; never reads rand()/time().
[[nodiscard]] QualityPreset DefaultQualityPreset() noexcept;

// -----------------------------------------------------------------------------
//  Bounds + helpers.
// -----------------------------------------------------------------------------

// Clamps every numeric field into the physical bounds above; shadow
// resolution is additionally floored to a power of two. `name` is untouched.
[[nodiscard]] QualityPreset ClampToPhysicalBounds(QualityPreset preset) noexcept;

[[nodiscard]] bool IsPowerOfTwo(int v) noexcept;

// Largest power of two <= v (>= 1). v <= 0 yields 1.
[[nodiscard]] int FloorPowerOfTwo(int v) noexcept;

// -----------------------------------------------------------------------------
//  Serialize-to-string / parse (INI). This is the API the lead wires into the
//  settings INI I/O; no file access happens here.
//
//  Serialized layout — flat "key=value" lines, \n-terminated, fixed order,
//  default_settings.ini key style, exactly:
//
//      preset_name=High
//      frame_budget_ms=16.6
//      shadow_resolution=2048
//      volumetric_steps=24
//      water_steps=12
//      foliage_density=0.8
//      grass_clumps=12000
//      rt_ao_enabled=true
//      bloom_enabled=true
//      drs_min_scale=0.66
//      vsync_enabled=true
//
//  Floats are written with the shortest decimal representation that
//  round-trips bit-exactly to the same float (deterministic; no locale use).
//  The name is written sanitized: truncated to kPresetNameCapacity - 1 chars
//  and cut at the first '=' or control character, so the output is always
//  one clean "key=value" line per field.
// -----------------------------------------------------------------------------

[[nodiscard]] std::string SerializeQualityPreset(const QualityPreset& preset);

// Parses text produced by SerializeQualityPreset (also tolerates \r\n, blank
// lines, spaces around '=', and unknown keys, which are ignored). Recognized
// keys overwrite only the matching fields of `out`; the name defaults to
// "Custom" when the text carries no preset_name line. Every numeric field is
// clamped to physical bounds before returning.
//
// Returns true iff at least one recognized key was found AND every recognized
// key held a well-formed value (a malformed value, e.g. "shadow_resolution=abc",
// makes the whole call return false).
[[nodiscard]] bool ParseQualityPreset(std::string_view text, QualityPreset& out);

} // namespace ag3d::settings::v22
