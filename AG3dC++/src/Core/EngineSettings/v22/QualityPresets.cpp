// =============================================================================
//  Core/EngineSettings/v22/QualityPresets.cpp
//  AG3D — named quality presets (v22) implementation.
//
//  Deterministic by construction: constexpr preset table, snprintf/strtof
//  shortest round-trip float formatting, manual integer parsing, no rand(),
//  no time(), no static mutable state, no file I/O (serialize-to-string only;
//  the lead wires the settings INI later).
// =============================================================================

#include "QualityPresets.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ag3d::settings::v22 {

namespace {

// -----------------------------------------------------------------------------
//  Built-in presets. Field order:
//    name, frameBudgetMs, shadowResolution, cloudRaymarchSteps, waterSteps,
//    foliageDensity, grassClumps, aoEnabled, bloomEnabled, drsMinScale, vsync
//
//  PC tiers (Low/Medium/High/SeriesX) are strictly ordered on every quality
//  scalar (shadow resolution, cloud/water steps, foliage density, grass
//  clumps, DRS min scale). SeriesS is a console hardware profile: its identity
//  is the 33.3 ms (30 FPS) budget with a Medium-class post stack, so it is
//  intentionally exempt from that ordering (see PRESETS_v22.md).
// -----------------------------------------------------------------------------
constexpr QualityPreset kPresets[kQualityTierCount] = {
    /* Low     */ { "Low",     33.3f,  512,  8,  4, 0.35f,  2000, false, false, 0.50f, false },
    /* Medium  */ { "Medium",  16.6f, 1024, 16,  8, 0.60f,  6000, true,  true,  0.60f, true  },
    /* High    */ { "High",    16.6f, 2048, 24, 12, 0.80f, 12000, true,  true,  0.66f, true  },
    /* SeriesS */ { "SeriesS", 33.3f, 1024, 12,  6, 0.50f,  4000, true,  true,  0.60f, true  },
    /* SeriesX */ { "SeriesX", 16.6f, 4096, 32, 20, 1.00f, 20000, true,  true,  0.75f, true  },
};

// Compile-time guarantees matching v22g_presets_tests.cpp.
constexpr bool IsPow2(int v) { return v > 0 && (v & (v - 1)) == 0; }

static_assert(kQualityTierCount == 5);
static_assert(IsPow2(kPresets[0].shadowResolution) && kPresets[0].shadowResolution >= kMinShadowResolution);
static_assert(IsPow2(kPresets[1].shadowResolution) && kPresets[1].shadowResolution >= kMinShadowResolution);
static_assert(IsPow2(kPresets[2].shadowResolution) && kPresets[2].shadowResolution >= kMinShadowResolution);
static_assert(IsPow2(kPresets[4].shadowResolution) && kPresets[4].shadowResolution <= kMaxShadowResolution);
static_assert(kPresets[0].frameBudgetMs == 33.3f && kPresets[1].frameBudgetMs == 16.6f &&
              kPresets[2].frameBudgetMs == 16.6f && kPresets[3].frameBudgetMs == 33.3f &&
              kPresets[4].frameBudgetMs == 16.6f);
static_assert(kPresets[0].shadowResolution < kPresets[1].shadowResolution &&
              kPresets[1].shadowResolution < kPresets[2].shadowResolution &&
              kPresets[2].shadowResolution < kPresets[4].shadowResolution);
static_assert(kPresets[0].cloudRaymarchSteps < kPresets[1].cloudRaymarchSteps &&
              kPresets[1].cloudRaymarchSteps < kPresets[2].cloudRaymarchSteps &&
              kPresets[2].cloudRaymarchSteps < kPresets[4].cloudRaymarchSteps);
static_assert(kPresets[0].waterSteps < kPresets[1].waterSteps &&
              kPresets[1].waterSteps < kPresets[2].waterSteps &&
              kPresets[2].waterSteps < kPresets[4].waterSteps);
static_assert(kPresets[0].foliageDensity < kPresets[1].foliageDensity &&
              kPresets[1].foliageDensity < kPresets[2].foliageDensity &&
              kPresets[2].foliageDensity < kPresets[4].foliageDensity);
static_assert(kPresets[0].grassClumps < kPresets[1].grassClumps &&
              kPresets[1].grassClumps < kPresets[2].grassClumps &&
              kPresets[2].grassClumps < kPresets[4].grassClumps);
static_assert(kPresets[0].drsMinScale < kPresets[1].drsMinScale &&
              kPresets[1].drsMinScale < kPresets[2].drsMinScale &&
              kPresets[2].drsMinScale < kPresets[4].drsMinScale);

// -----------------------------------------------------------------------------
//  Small helpers. All branch-pure: same input, same output, always.
// -----------------------------------------------------------------------------

constexpr int TierIndex(QualityTier tier) noexcept {
    switch (tier) {
    case QualityTier::Low:     return 0;
    case QualityTier::Medium:  return 1;
    case QualityTier::High:    return 2;
    case QualityTier::SeriesS: return 3;
    case QualityTier::SeriesX: return 4;
    }
    return 1; // kDefaultQualityTier == Medium
}

[[nodiscard]] bool EqualsCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool IsSpace(char c) noexcept { return c == ' ' || c == '\t'; }

[[nodiscard]] std::string_view Trim(std::string_view s) noexcept {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && IsSpace(s[b])) ++b;
    while (e > b && IsSpace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

// Copies a preset name, cut at the first '=', '\0' or control character and
// at the buffer capacity; empty result becomes "Custom".
void SanitizeName(char (&dst)[kPresetNameCapacity], std::string_view src) noexcept {
    std::size_t n = 0;
    for (; n < src.size() && n + 1 < kPresetNameCapacity; ++n) {
        const char c = src[n];
        if (c == '=' || c == '\0' || static_cast<unsigned char>(c) < 0x20) break;
        dst[n] = c;
    }
    dst[n] = '\0';
    if (n == 0) {
        dst[0] = 'C'; dst[1] = 'u'; dst[2] = 's'; dst[3] = 't';
        dst[4] = 'o'; dst[5] = 'm'; dst[6] = '\0';
    }
}

[[nodiscard]] float ClampFloat(float v, float lo, float hi) noexcept {
    if (v != v) return lo;   // NaN
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

[[nodiscard]] int ClampInt(long long v, int lo, int hi) noexcept {
    if (v < static_cast<long long>(lo)) return lo;
    if (v > static_cast<long long>(hi)) return hi;
    return static_cast<int>(v);
}

// Appends the shortest decimal form of `v` that strtof() maps back to the
// exact same float bits (guaranteed to exist within 9 significant digits for
// IEEE-754 binary32). Deterministic; C locale (never changed by the engine).
void AppendFloat(std::string& out, float v) {
    char buf[64] = {};
    for (int prec = 1; prec <= 9; ++prec) {
        std::snprintf(buf, sizeof(buf), "%.*g", prec, static_cast<double>(v));
        char* end = nullptr;
        const float back = std::strtof(buf, &end);
        if (end == buf + std::strlen(buf) &&
            std::memcmp(&back, &v, sizeof(float)) == 0) {
            out += buf;
            return;
        }
    }
    std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(v));
    out += buf;
}

void AppendInt(std::string& out, int v) {
    char buf[32] = {};
    std::snprintf(buf, sizeof(buf), "%d", v);
    out += buf;
}

// Strict parsers for INI values. Any syntax garbage -> false (caller treats
// the whole parse as failed). Numbers saturate well outside physical bounds;
// ClampToPhysicalBounds fixes the magnitude afterwards.

[[nodiscard]] bool ParseBoolValue(std::string_view v, bool& dst) noexcept {
    if (EqualsCI(v, "true") || v == "1" || EqualsCI(v, "yes") || EqualsCI(v, "on")) {
        dst = true;
        return true;
    }
    if (EqualsCI(v, "false") || v == "0" || EqualsCI(v, "no") || EqualsCI(v, "off")) {
        dst = false;
        return true;
    }
    return false;
}

[[nodiscard]] bool ParseIntValue(std::string_view v, int& dst) noexcept {
    if (v.empty()) return false;
    std::size_t i = 0;
    bool negative = false;
    if (v[0] == '+' || v[0] == '-') {
        negative = (v[0] == '-');
        i = 1;
        if (v.size() == 1) return false;
    }
    long long magnitude = 0;
    for (; i < v.size(); ++i) {
        if (v[i] < '0' || v[i] > '9') return false;
        if (magnitude > 100000000LL) {
            magnitude = 1000000000LL; // saturate, keep validating syntax
        } else {
            magnitude = magnitude * 10 + (v[i] - '0');
        }
    }
    dst = ClampInt(negative ? -magnitude : magnitude, -1000000000, 1000000000);
    return true;
}

[[nodiscard]] bool ParseFloatValue(std::string_view v, float& dst) noexcept {
    if (v.empty() || v.size() >= 64) return false;
    char buf[64] = {};
    std::memcpy(buf, v.data(), v.size());
    char* end = nullptr;
    const float value = std::strtof(buf, &end);
    if (end != buf + v.size()) return false; // must consume the whole value
    dst = value;
    return true;
}

} // namespace

// -----------------------------------------------------------------------------
//  Preset access.
// -----------------------------------------------------------------------------

const QualityPreset& GetQualityPreset(QualityTier tier) noexcept {
    return kPresets[TierIndex(tier)];
}

bool TryGetQualityPreset(std::string_view name, QualityPreset& out) noexcept {
    QualityTier tier{};
    if (TryParseQualityTier(name, tier)) {
        out = GetQualityPreset(tier);
        return true;
    }
    out = DefaultQualityPreset();
    return false;
}

bool TryParseQualityTier(std::string_view name, QualityTier& out) noexcept {
    if (EqualsCI(name, "Low"))     { out = QualityTier::Low;     return true; }
    if (EqualsCI(name, "Medium"))  { out = QualityTier::Medium;  return true; }
    if (EqualsCI(name, "High"))    { out = QualityTier::High;    return true; }
    if (EqualsCI(name, "SeriesS")) { out = QualityTier::SeriesS; return true; }
    if (EqualsCI(name, "SeriesX")) { out = QualityTier::SeriesX; return true; }
    return false;
}

std::string_view QualityTierName(QualityTier tier) noexcept {
    switch (tier) {
    case QualityTier::Low:     return "Low";
    case QualityTier::Medium:  return "Medium";
    case QualityTier::High:    return "High";
    case QualityTier::SeriesS: return "SeriesS";
    case QualityTier::SeriesX: return "SeriesX";
    }
    return "Medium";
}

QualityPreset DefaultQualityPreset() noexcept {
    return kPresets[TierIndex(kDefaultQualityTier)];
}

// -----------------------------------------------------------------------------
//  Bounds + helpers.
// -----------------------------------------------------------------------------

bool IsPowerOfTwo(int v) noexcept {
    return v > 0 && (v & (v - 1)) == 0;
}

int FloorPowerOfTwo(int v) noexcept {
    if (v <= 1) return 1;
    int p = 1;
    while (p < v && p < (1 << 30)) p <<= 1;
    return (p > v) ? (p >> 1) : p;
}

QualityPreset ClampToPhysicalBounds(QualityPreset preset) noexcept {
    preset.name[kPresetNameCapacity - 1] = '\0';
    preset.frameBudgetMs      = ClampFloat(preset.frameBudgetMs, kMinFrameBudgetMs, kMaxFrameBudgetMs);
    preset.shadowResolution   = FloorPowerOfTwo(ClampInt(preset.shadowResolution, kMinShadowResolution, kMaxShadowResolution));
    preset.cloudRaymarchSteps = ClampInt(preset.cloudRaymarchSteps, kMinCloudRaymarchSteps, kMaxCloudRaymarchSteps);
    preset.waterSteps         = ClampInt(preset.waterSteps, kMinWaterSteps, kMaxWaterSteps);
    preset.foliageDensity     = ClampFloat(preset.foliageDensity, kMinDensity, kMaxDensity);
    preset.grassClumps        = ClampInt(preset.grassClumps, 0, kMaxGrassClumps);
    preset.drsMinScale        = ClampFloat(preset.drsMinScale, kMinDensity, kMaxDensity);
    return preset;
}

// -----------------------------------------------------------------------------
//  Serialize / parse (INI).
// -----------------------------------------------------------------------------

std::string SerializeQualityPreset(const QualityPreset& preset) {
    const QualityPreset p = ClampToPhysicalBounds(preset); // serialize is total
    char safeName[kPresetNameCapacity] = {};
    SanitizeName(safeName, std::string_view(p.name));

    std::string out;
    out.reserve(256);

    out += "preset_name=";
    out += safeName;
    out += '\n';

    out += "frame_budget_ms=";
    AppendFloat(out, p.frameBudgetMs);
    out += '\n';

    out += "shadow_resolution=";
    AppendInt(out, p.shadowResolution);
    out += '\n';

    out += "volumetric_steps=";
    AppendInt(out, p.cloudRaymarchSteps);
    out += '\n';

    out += "water_steps=";
    AppendInt(out, p.waterSteps);
    out += '\n';

    out += "foliage_density=";
    AppendFloat(out, p.foliageDensity);
    out += '\n';

    out += "grass_clumps=";
    AppendInt(out, p.grassClumps);
    out += '\n';

    out += "rt_ao_enabled=";
    out += p.aoEnabled ? "true" : "false";
    out += '\n';

    out += "bloom_enabled=";
    out += p.bloomEnabled ? "true" : "false";
    out += '\n';

    out += "drs_min_scale=";
    AppendFloat(out, p.drsMinScale);
    out += '\n';

    out += "vsync_enabled=";
    out += p.vsync ? "true" : "false";
    out += '\n';

    return out;
}

bool ParseQualityPreset(std::string_view text, QualityPreset& out) {
    QualityPreset p = out;
    bool foundAny = false;
    bool ok = true;
    bool sawName = false;

    std::size_t cursor = 0;
    const std::size_t size = text.size();
    while (cursor < size) {
        std::size_t end = text.find('\n', cursor);
        const std::size_t lineEnd = (end == std::string_view::npos) ? size : end;
        std::string_view line = text.substr(cursor, lineEnd - cursor);
        cursor = (end == std::string_view::npos) ? size : end + 1;

        // Tolerate \r\n and blank lines.
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = Trim(line);
        if (line.empty()) continue;

        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue; // unknown line shape: ignore
        const std::string_view key = Trim(line.substr(0, eq));
        const std::string_view value = Trim(line.substr(eq + 1));

        if (key.empty()) continue;

        if (key == "preset_name") {
            char parsed[kPresetNameCapacity] = {};
            SanitizeName(parsed, value);
            std::memcpy(p.name, parsed, kPresetNameCapacity);
            sawName = true;
            foundAny = true;
        } else if (key == "frame_budget_ms") {
            float v = 0.0f;
            if (!ParseFloatValue(value, v)) ok = false; else { p.frameBudgetMs = v; foundAny = true; }
        } else if (key == "shadow_resolution") {
            int v = 0;
            if (!ParseIntValue(value, v)) ok = false; else { p.shadowResolution = v; foundAny = true; }
        } else if (key == "volumetric_steps") {
            int v = 0;
            if (!ParseIntValue(value, v)) ok = false; else { p.cloudRaymarchSteps = v; foundAny = true; }
        } else if (key == "water_steps") {
            int v = 0;
            if (!ParseIntValue(value, v)) ok = false; else { p.waterSteps = v; foundAny = true; }
        } else if (key == "foliage_density") {
            float v = 0.0f;
            if (!ParseFloatValue(value, v)) ok = false; else { p.foliageDensity = v; foundAny = true; }
        } else if (key == "grass_clumps") {
            int v = 0;
            if (!ParseIntValue(value, v)) ok = false; else { p.grassClumps = v; foundAny = true; }
        } else if (key == "rt_ao_enabled") {
            bool v = false;
            if (!ParseBoolValue(value, v)) ok = false; else { p.aoEnabled = v; foundAny = true; }
        } else if (key == "bloom_enabled") {
            bool v = false;
            if (!ParseBoolValue(value, v)) ok = false; else { p.bloomEnabled = v; foundAny = true; }
        } else if (key == "drs_min_scale") {
            float v = 0.0f;
            if (!ParseFloatValue(value, v)) ok = false; else { p.drsMinScale = v; foundAny = true; }
        } else if (key == "vsync_enabled") {
            bool v = false;
            if (!ParseBoolValue(value, v)) ok = false; else { p.vsync = v; foundAny = true; }
        }
        // Unknown keys are ignored (forward compatibility with the lead's INI).
    }

    if (!sawName) {
        // Documented default: text without a preset_name line is a custom preset.
        std::memcpy(p.name, "Custom", 7);
    }

    out = ClampToPhysicalBounds(p);
    return foundAny && ok;
}

} // namespace ag3d::settings::v22
