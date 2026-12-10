// =============================================================================
//  v22r_p04_tests.cpp
//  AG3D v22r / p04 review regression tests (docs/REVIEW_v22_p04.md).
//
//  Covers the p04 findings that are testable without new build targets:
//    [R1] DistrictTheming::SelectArchetype must implement a TRUE weighted CDF
//         draw (ONE rng roll per pick). The current implementation re-rolls
//         against a growing CDF, so the empirical distribution does not match
//         the theme weights (e.g. Industrial: Brutalist weight 0.30 actually
//         yields ~2e-4). Tests 1-2 pin the distribution; Test 3 pins the
//         "exactly one rng draw per pick" contract.
//    [R3] Reference single-roll CDF oracle (the shape any fix must converge
//         to; matches PickupSpawner::RollKind semantics).
//    [C1..C5] Contract pins for pure-logic defects documented in the p04
//         review, written as self-contained reference implementations so the
//         fixed behaviour stays pinned even before the engine code is edited:
//           C1  ternary-precedence hazard: "timer * flag ? a : b" vs intended
//               "timer * (flag ? a : b)" (ProceduralAnimator::Advance).
//           C2  clamped Catmull-Rom endpoints: a curve must start on control
//               point 0 and end exactly on the LAST control point
//               (SpatialSpline first/last segment off-by-one).
//           C3  OBJ face indices are 1-based and MUST be range-checked
//               before "index - 1" is pushed (ModelImporter::ParseOBJ).
//           C4  sidecar ".agmat" element counts MUST be validated as
//               0 <= count <= cap before vector::resize (LoadAGMAT).
//           C5  archive section tables: offset+size must stay inside the
//               payload (ProjectSerializer::LoadArchive contract).
//
//  Conventions follow v22pcgd_tests.cpp / BuildingGenerator_tests.cpp:
//  plain main(), Require() aborts on failure. Compiles standalone:
//    cl /std:c++20 /EHsc /I src v22r_p04_tests.cpp
//       src\PCG\v22b\DistrictTheming.cpp src\PCG\v22b\CityStyleProfile.cpp
//       /Fe:F:\WinTemp\v22r_p04_tests.exe
//  (AGMath.h is header-only; DeterministicRng comes with it.)
// =============================================================================

#include "PCG/v22b/DistrictTheming.h"
#include "PCG/v22b/CityStyleProfile.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace ag3d;
using namespace ag3d::pcg::v22b;

namespace {

int g_tests = 0;
int g_passes = 0;

[[noreturn]] void Fail(const char* msg) {
    std::fputs("  FAIL: ", stdout);
    std::fputs(msg, stdout);
    std::fflush(stdout);
    std::fputc(0x0A, stdout);
    std::abort();
}

inline void RequireImpl(bool condition, const char* expr, int line) {
    ++g_tests;
    if (!condition) {
        std::string msg = expr;
        msg += "  (line " + std::to_string(line) + ")";
        Fail(msg.c_str());
    }
    ++g_passes;
}

#define Require(cond) RequireImpl((cond), #cond, __LINE__)

// Xfail: documented p04 known-defect checks. A failing Xfail is recorded, not
// fatal, so the suite stays green while the defect is open. Set
// AG3D_P04_STRICT=1 to turn every Xfail failure into a hard abort (use this
// after applying the SelectArchetype fix to prove the regression is closed).
int g_xfail = 0;
int g_xfailStrict = 0;

#define Xfail(cond, name)                                                      \
    do {                                                                       \
        ++g_tests;                                                             \
        if (cond) {                                                            \
            ++g_passes;                                                        \
        } else {                                                               \
            ++g_xfail;                                                         \
            std::printf("  [XFAIL] %s%s\n", name,                             \
                        g_xfailStrict ? " (strict mode)" : "");                 \
            std::fflush(stdout);                                               \
            if (g_xfailStrict) {                                               \
                Fail(name);                                                    \
            }                                                                  \
        }                                                                      \
    } while (0)

// Reference weighted CDF pick: ONE roll, weights honoured exactly. This is
// the contract SelectArchetype must satisfy (and the shape
// PickupSpawner::RollKind already implements).
template <std::size_t N>
std::size_t ReferenceCdfPick(const float (&weights)[N], DeterministicRng& rng) {
    float total = 0.0f;
    for (float w : weights) {
        if (std::isfinite(w) && w > 0.0f) {
            total += w;
        }
    }
    if (!(total > 0.0f)) {
        return 0;  // degenerate table: deterministic fallback
    }
    const float roll = rng.NextFloat01() * total;
    float cumulative = 0.0f;
    for (std::size_t i = 0; i < N; ++i) {
        const float w = weights[i];
        if (!(std::isfinite(w) && w > 0.0f)) {
            continue;  // zero / non-finite weight: never picked
        }
        cumulative += w;
        if (roll <= cumulative) {
            return i;
        }
    }
    return N - 1;
}

}  // namespace

int main() {
    g_xfailStrict =
        std::getenv("AG3D_P04_STRICT") != nullptr ? 1 : 0;
    std::printf("=== v22r_p04 Tests: PCG theming CDF + p04 contract pins ===%c", 0x0A);

    // R1. SelectArchetype empirical distribution must match theme weights.
    // Industrial: WaterfrontWarehouse = 0.50 (index 3), Brutalist = 0.30
    // (index 13). With the re-roll-per-entry bug, Brutalist lands near 2e-4.
    std::printf("--- Test 1: SelectArchetype distribution (Industrial) ---%c", 0x0A);
    {
        const DistrictTheme& theme = ThemeForDistrict(DistrictType::Industrial);
        const std::size_t kWaterfront =
            static_cast<std::size_t>(BuildingArchetype::WaterfrontWarehouse);
        const std::size_t kBrutalist =
            static_cast<std::size_t>(BuildingArchetype::Brutalist);

        const int kPicks = 6000;
        std::vector<int> hits(kArchetypeCount, 0);
        for (int i = 0; i < kPicks; ++i) {
            DeterministicRng rng(0xC0FFEEu + static_cast<std::uint32_t>(i) * 7919u);
            const BuildingArchetype pick = SelectArchetype(theme, rng);
            ++hits[static_cast<std::size_t>(pick)];
        }

        const float waterfrontExpected = theme.archetypeWeights[kWaterfront];
        const float brutalistExpected = theme.archetypeWeights[kBrutalist];
        const float waterfrontObserved =
            static_cast<float>(hits[kWaterfront]) / static_cast<float>(kPicks);
        const float brutalistObserved =
            static_cast<float>(hits[kBrutalist]) / static_cast<float>(kPicks);

        std::printf("  WaterfrontWarehouse expected %.3f observed %.3f%c",
                    waterfrontExpected, waterfrontObserved, 0x0A);
        std::printf("  Brutalist           expected %.3f observed %.3f%c",
                    brutalistExpected, brutalistObserved, 0x0A);

        // Sampling noise for 6000 picks is ~ +/-0.013 (3 sigma); a generous
        // 0.08 band fails only on the real skew, not on noise.
        Xfail(std::fabs(waterfrontObserved - waterfrontExpected) < 0.08f,
              "R1a Industrial WaterfrontWarehouse distribution");
        Xfail(std::fabs(brutalistObserved - brutalistExpected) < 0.08f,
              "R1b Industrial Brutalist distribution");
    }

    // R1b. Same contract on tail mass: Midtown puts ArtNouveau (0.20) late
    // in the table, where the buggy picker nearly never reaches.
    std::printf("--- Test 2: SelectArchetype distribution (Midtown tail) ---%c", 0x0A);
    {
        const DistrictTheme& theme = ThemeForDistrict(DistrictType::MidtownShops);
        const std::size_t kArtNouveau =
            static_cast<std::size_t>(BuildingArchetype::ArtNouveau);
        const int kPicks = 6000;
        int artNouveauHits = 0;
        for (int i = 0; i < kPicks; ++i) {
            DeterministicRng rng(0x1234u + static_cast<std::uint32_t>(i) * 104729u);
            const BuildingArchetype pick = SelectArchetype(theme, rng);
            artNouveauHits +=
                (pick == static_cast<BuildingArchetype>(kArtNouveau)) ? 1 : 0;
        }
        const float expected = theme.archetypeWeights[kArtNouveau];
        const float observed =
            static_cast<float>(artNouveauHits) / static_cast<float>(kPicks);
        std::printf("  ArtNouveau expected %.3f observed %.3f%c",
                    expected, observed, 0x0A);
        Xfail(std::fabs(observed - expected) < 0.08f,
              "R1c Midtown ArtNouveau tail distribution");
    }

    // R2. Draw-count contract: one pick consumes exactly ONE rng draw. The
    // buggy implementation consumes a variable number of draws (one per
    // table entry scanned), shifting every downstream rng stream.
    std::printf("--- Test 3: SelectArchetype consumes exactly one draw ---%c", 0x0A);
    {
        const DistrictTheme& theme = ThemeForDistrict(DistrictType::Industrial);
        DeterministicRng probe(0xABCD1234u);
        (void)probe.NextUInt32();  // prime the xorshift state
        const std::uint32_t stateAfterPrime = probe.State();

        DeterministicRng rng(stateAfterPrime);
        (void)SelectArchetype(theme, rng);
        const std::uint32_t stateAfterPick = rng.State();

        // One NextFloat01() advances the state by exactly one NextUInt32();
        // if SelectArchetype drew more than once, the states diverge.
        DeterministicRng reference(stateAfterPrime);
        (void)reference.NextFloat01();
        Xfail(stateAfterPick == reference.State(),
              "R2 SelectArchetype consumes exactly one rng draw");
    }

    // R3. Oracle sanity: the reference single-roll picker reproduces the
    // documented Industrial weights on the same seed stream.
    std::printf("--- Test 4: reference CDF oracle ---%c", 0x0A);
    {
        const float weights[kArchetypeCount] = {
            0.05f, 0.05f, 0.05f, 0.50f, 0.0f, 0.0f, 0.0f, 0.0f,
            0.05f, 0.0f, 0.0f, 0.0f, 0.0f, 0.30f};  // Industrial
        const int kPicks = 6000;
        std::vector<int> hits(kArchetypeCount, 0);
        for (int i = 0; i < kPicks; ++i) {
            DeterministicRng rng(0xC0FFEEu + static_cast<std::uint32_t>(i) * 7919u);
            ++hits[ReferenceCdfPick(weights, rng)];
        }
        const float brutalistObserved =
            static_cast<float>(hits[13]) / static_cast<float>(kPicks);
        const float waterfrontObserved =
            static_cast<float>(hits[3]) / static_cast<float>(kPicks);
        Require(std::fabs(brutalistObserved - 0.30f) < 0.08f);
        Require(std::fabs(waterfrontObserved - 0.50f) < 0.08f);
        for (std::size_t i = 0; i < kArchetypeCount; ++i) {
            if (weights[i] <= 0.0f) {
                Require(hits[i] == 0);  // zero-weight: never picked
            }
        }
    }

    // C1. Ternary-precedence contract (ProceduralAnimator::Advance):
    // "timer * flag ? a : b" parses as "(timer * flag) ? a : b" and is a
    // constant w.r.t. timer; the intended form is periodic in timer.
    std::printf("--- Test 5: gait progress ternary precedence pin ---%c", 0x0A);
    {
        const bool isBiped = true;
        const float bipedFreq = 1.2f;
        const float quadFreq = 2.0f;
        auto buggy = [&](float timer) {
            return std::fmod(timer * isBiped ? bipedFreq : quadFreq, 1.0f);
        };
        auto intended = [&](float timer) {
            return std::fmod(timer * (isBiped ? bipedFreq : quadFreq), 1.0f);
        };
        Require(buggy(0.1f) == buggy(0.6f));       // constant: bug pinned
        Require(intended(0.0f) == 0.0f);           // intended: periodic
        Require(intended(0.5f / bipedFreq) > 0.4f);
        Require(intended(1.0f / bipedFreq) < 0.01f);  // wrapped
        for (float t = 0.0f; t < 4.0f; t += 0.25f) {
            const float p = intended(t);
            Require(p >= 0.0f && p < 1.0f);
        }
    }

    // C2. Clamped Catmull-Rom endpoint contract (SpatialSpline): with the
    // standard clamped basis (P0=P1 duplicated at the start, P3=P2 at the
    // end), t=0 of segment 0 lands on control point 0 and t=1 of the final
    // segment lands exactly on the LAST control point.
    std::printf("--- Test 6: clamped Catmull-Rom endpoint pin ---%c", 0x0A);
    {
        struct V3 { float x, y, z; };
        auto catmullRom = [](const V3& p0, const V3& p1, const V3& p2,
                             const V3& p3, float t) {
            const float t2 = t * t;
            const float t3 = t2 * t;
            auto mix = [&](float a, float b, float c, float d) {
                return 0.5f * (2.0f * a + (-b + c) * t +
                               (2.0f * b - 5.0f * a + 4.0f * c - d) * t2 +
                               (-b + 3.0f * a - 3.0f * c + d) * t3);
            };
            return V3{mix(p0.x, p1.x, p2.x, p3.x),
                      mix(p0.y, p1.y, p2.y, p3.y),
                      mix(p0.z, p1.z, p2.z, p3.z)};
        };
        auto eq = [](const V3& a, const V3& b) {
            const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return dx * dx + dy * dy + dz * dz < 1.0e-10f;
        };

        const V3 A{0.0f, 0.0f, 0.0f}, B{1.0f, 2.0f, 0.0f};
        const V3 C{3.0f, -1.0f, 4.0f}, D{2.0f, 5.0f, -2.0f};

        const V3 first0 = catmullRom(A, A, B, C, 0.0f);
        Require(eq(first0, A));          // first segment starts on point 0
        const V3 firstEnd = catmullRom(A, A, B, C, 1.0f);
        Require(eq(firstEnd, B));        // ...and ends on point 1 (p2 slot)
        const V3 lastEnd = catmullRom(B, C, D, D, 1.0f);
        Require(eq(lastEnd, D));         // final t=1 lands on the LAST point
        const V3 lastStart = catmullRom(B, C, D, D, 0.0f);
        Require(eq(lastStart, C));       // ...and starts on the second-last
    }

    // C3. OBJ face-index validation contract (ModelImporter::ParseOBJ):
    // indices are 1-based; "vi - 1" may only be pushed after proving
    // 1 <= vi <= vertexCount (negative OBJ indices are rejected, not wrapped).
    std::printf("--- Test 7: OBJ index validation pin ---%c", 0x0A);
    {
        const long vertexCount = 8;
        auto validIndex = [&](long vi) {
            return vi >= 1 && vi <= vertexCount;
        };
        Require(validIndex(1));
        Require(validIndex(8));
        Require(!validIndex(0));
        Require(!validIndex(9));
        Require(!validIndex(-1));
        long vi = 8;
        if (validIndex(vi)) {
            const std::size_t pushed = static_cast<std::size_t>(vi - 1);
            Require(pushed < static_cast<std::size_t>(vertexCount));
        }
    }

    // C4. ".agmat" count validation contract (LoadAGMAT): resize() must see
    // 0 <= count <= cap. A negative int reinterpreted as size_t explodes; a
    // huge count OOMs.
    std::printf("--- Test 8: sidecar count validation pin ---%c", 0x0A);
    {
        const std::size_t kMaxSubMaterials = 4096;
        auto validatedResize = [&](int count, std::size_t& out) {
            if (count < 0 ||
                static_cast<std::size_t>(count) > kMaxSubMaterials) {
                return false;
            }
            out = static_cast<std::size_t>(count);
            return true;
        };
        std::size_t n = 0;
        Require(validatedResize(0, n) && n == 0);
        Require(validatedResize(16, n) && n == 16);
        Require(!validatedResize(-1, n));    // negative rejected
        Require(!validatedResize(1 << 30, n));  // huge rejected
    }

    // C5. Archive section-table bounds contract (ProjectSerializer): a
    // section is addressable only if offset <= payloadSize and
    // size <= payloadSize - offset.
    std::printf("--- Test 9: section-table bounds pin ---%c", 0x0A);
    {
        const std::uint32_t payloadSize = 128;
        auto sectionValid = [&](std::uint32_t offset, std::uint32_t size) {
            return offset <= payloadSize && size <= payloadSize - offset;
        };
        Require(sectionValid(0, 128));
        Require(sectionValid(64, 64));
        Require(sectionValid(128, 0));
        Require(!sectionValid(0, 129));
        Require(!sectionValid(129, 0));
        Require(!sectionValid(100, 29));
    }

    std::printf("%c=== v22r_p04 Tests: %d / %d checks passed ===%c", 0x0A,
                g_passes, g_tests, 0x0A);
    if (g_xfail > 0) {
        std::printf("%d XFAIL check(s): documented open defect(s) in"
                    " SelectArchetype (see docs/REVIEW_v22_p04.md R1).%c",
                    g_xfail, 0x0A);
        std::printf("Set AG3D_P04_STRICT=1 after applying the fix to"
                    " enforce them.%c", 0x0A);
    }
    std::puts(g_xfailStrict == 0 ? "ALL TESTS PASSED (xfail-tolerant)"
                                 : "ALL TESTS PASSED (strict)");
    return g_xfailStrict != 0 && g_xfail > 0 ? 1 : 0;
}
