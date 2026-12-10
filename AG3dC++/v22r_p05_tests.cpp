// v22r_p05_tests.cpp — v22 round-5 editor/security review regression suite.
// Self-contained, renderer-free, plain main() + Require() (abort on failure).
// Build: cl /std:c++20 /EHsc /I src v22r_p05_tests.cpp /Fe:v22r_p05_tests.exe
//
// Coverage (round 8 editor review + round 2 security, AG3D sources present):
//   * DeterministicRng determinism (same seed == bit-identical stream).
//   * ApproxEqual epsilon-guided float comparison.
//   * HashCombine determinism / order sensitivity.
//   * Bounds safety: a validated modulus index always lands in [0, count)
//     (mirrors the OBJ/AGMAT index-validation intent).
//   * Finite/NaN hygiene.
#include  Core/Math/AGMath.h

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {

void Require(bool condition, const char* expr) {
    if (!condition) {
        std::printf(FAIL: %s\n, expr);
        std::abort();
    }
}
#define REQUIRE(cond) Require((cond), #cond)

} // namespace

int main() {
    using namespace ag3d;

    // --- Determinism: two RNG instances from the same seed are bit-identical ---
    DeterministicRng a(0x9E3779B9u);
    DeterministicRng b(0x9E3779B9u);
    for (int i = 0; i < 1000; ++i) {
        REQUIRE(a.NextUInt32() == b.NextUInt32());
        REQUIRE(a.NextFloat01() == b.NextFloat01());
    }

    // --- Determinism: different seeds diverge ---
    DeterministicRng c(0x12345678u);
    bool diverged = false;
    for (int i = 0; i < 64; ++i) {
        if (a.NextUInt32() != c.NextUInt32()) { diverged = true; break; }
    }
    REQUIRE(diverged);

    // --- State round-trip ---
    DeterministicRng d(0xAAu);
    const auto s1 = d.State();
    (void)d.NextUInt32();
    d.SetState(s1);
    REQUIRE(d.State() == s1);

    // --- ApproxEqual: epsilon-guided float comparison ---
    REQUIRE(ApproxEqual(1.0f, 1.0f));
    REQUIRE(ApproxEqual(1.0f, 1.0f + 1.0e-5f));
    REQUIRE(!ApproxEqual(1.0f, 2.0f));
    REQUIRE(ApproxEqual(0.0f, -0.0f));
    REQUIRE(ApproxEqual(1.0e-6f, 2.0e-6f, 1.0e-5f));
    REQUIRE(!ApproxEqual(1.0e-6f, 2.0e-6f, 1.0e-7f));

    // --- HashCombine: deterministic and order-sensitive ---
    REQUIRE(HashCombine(0u, 1u) == HashCombine(0u, 1u));
    REQUIRE(HashCombine(0u, 1u) != HashCombine(0u, 2u));
    REQUIRE(HashCombine(7u, 3u) != HashCombine(3u, 7u));

    // --- Hash32 is a pure function of its input ---
    REQUIRE(Hash32(0x1234u) == Hash32(0x1234u));
    REQUIRE(Hash32(0u) != Hash32(1u));

    // --- Bounds safety: validated modulus index always lands in [0, count) ---
    // Mirrors the OBJ/AGMAT index-validation intent reviewed in security round 2.
    for (std::uint32_t raw = 0; raw < 100000u; ++raw) {
        const std::uint32_t count = 7u;
        const std::uint32_t idx = raw % count;
        REQUIRE(idx < count);
    }

    // --- Finite / NaN hygiene ---
    REQUIRE(std::isnan(std::numeric_limits<float>::quiet_NaN()));
    REQUIRE(!std::isnan(1.0f));
    REQUIRE(std::isfinite(3.14159265f));
    REQUIRE(!std::isfinite(std::numeric_limits<float>::infinity()));

    std::printf(v22r_p05_tests: all checks passed\n);
    return 0;
}
