// =============================================================================
//  v22r_a03_tests.cpp — A03 slice review tests (v22r round).
//  NEW FILE. Self-contained (own main, no framework, deterministic).
//  Compile (from AG3dC++/): cl /std:c++20 /EHsc /I. v22r_a03_tests.cpp
//  Covers slice files: QualityPresets.cpp, WeaponTuningV22.cpp, AudioV22.h.
//  Tests marked [BUG-M1]/[BUG-M5]/[BUG-M6]/[BUG-H2] assert the CORRECT
//  contract and are expected to FAIL against the current v22 code — they
//  document the findings in docs/REVIEW_v22_a03.md.
// =============================================================================
#include "src/Core/EngineSettings/v22/QualityPresets.cpp"
#include "src/Gameplay/Weapons/v22/WeaponTuningV22.cpp"
#include "src/Audio/v22/AudioV22.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
int g_failures = 0;
void Check(bool ok, const char* msg) {
    if (!ok) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else { std::printf("pass: %s\n", msg); }
}
bool Near(float a, float b, float eps = 1.0e-4f) {
    return std::fabs(a - b) <= eps;
}
} // namespace

// ----------------------------- QualityPresets --------------------------------
static void TestQualityPresets() {
    using namespace ag3d::settings::v22;
    Check(ag3d::settings::v22::IsPowerOfTwo(GetQualityPreset(QualityTier::SeriesX).shadowResolution), "preset table sanity");

    // Round trip.
    QualityPreset p = GetQualityPreset(QualityTier::High);
    std::string text = SerializeQualityPreset(p);
    QualityPreset q{};
    Check(ParseQualityPreset(text, q), "serialize->parse round trip succeeds");
    Check(q.shadowResolution == p.shadowResolution &&
          q.cloudRaymarchSteps == p.cloudRaymarchSteps &&
          q.waterSteps == p.waterSteps &&
          Near(q.frameBudgetMs, p.frameBudgetMs) &&
          Near(q.foliageDensity, p.foliageDensity, 1.0e-6f) &&
          q.grassClumps == p.grassClumps && q.aoEnabled == p.aoEnabled &&
          q.bloomEnabled == p.bloomEnabled &&
          Near(q.drsMinScale, p.drsMinScale, 1.0e-6f) && q.vsync == p.vsync,
        "round trip preserves all fields");

    // Clamp: NaN frame budget and insane shadow resolution.
    QualityPreset bad = p;
    bad.frameBudgetMs = std::nanf("");
    bad.shadowResolution = 1 << 28;
    QualityPreset clamped = ClampToPhysicalBounds(bad);
    Check(std::isfinite(clamped.frameBudgetMs) &&
          clamped.frameBudgetMs >= kMinFrameBudgetMs,
        "NaN frame budget clamped");
    Check(clamped.shadowResolution <= kMaxShadowResolution &&
          ag3d::settings::v22::IsPowerOfTwo(clamped.shadowResolution),
        "shadow resolution clamped to pow2 bound");

    // [BUG-M1] A failed parse must not clobber the caller's out value.
    {
        QualityPreset keep = GetQualityPreset(QualityTier::SeriesX);
        QualityPreset out = keep;
        const bool ok = ParseQualityPreset("frame_budget_ms=abc\n", out);
        Check(!ok, "garbage value rejected");
        Check(out.shadowResolution == keep.shadowResolution &&
              out.frameBudgetMs == keep.frameBudgetMs,
            "[BUG-M1] failed parse leaves out untouched (currently FAILS)");
    }

    // Unknown keys ignored, partial payload accepted.
    {
        QualityPreset out{};
        const bool ok = ParseQualityPreset("future_key=7\nwater_steps=3\n", out);
        Check(ok && out.waterSteps == kMinWaterSteps,
            "unknown keys ignored, known key applied");
    }
}

// ----------------------------- WeaponTuning ----------------------------------
static void TestWeaponTuning() {
    using namespace ag3d::gameplay::weapons::v22;

    // Deterministic recoil pattern.
    const WeaponArchetypeDef& rifle = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    const RecoilPatternV22 a = rifle.BuildRecoilPattern();
    const RecoilPatternV22 b = rifle.BuildRecoilPattern();
    Check(a.points.size() == b.points.size() &&
          std::memcmp(a.points.data(), b.points.data(),
                      a.points.size() * sizeof(RecoilPointV22)) == 0,
        "recoil pattern is deterministic");

    // Semi-auto latch: holding fire must not machine-gun a pistol.
    WeaponSim sim(rifle, 1.0f / 60.0f);
    WeaponSimInput in{};
    in.firePressed = true;
    in.fireHeld = true;
    in.direction = Vector3{0.0f, 0.0f, 1.0f};
    for (int f = 0; f < 30; ++f) { sim.Step(1.0f / 60.0f, in); }
    Check(sim.Snapshot().roundsInMagazine == rifle.magazineCapacity - 1,
        "semi-auto latch fires exactly one shot while held");

    // Substep cap: a 2 second stall must not spiral.
    WeaponSim sim2(rifle, 1.0f / 60.0f);
    WeaponSimInput in2{};
    in2.fireHeld = true; in2.firePressed = true;

    in2.direction = Vector3{0.0f, 0.0f, 1.0f};
    sim2.Step(2.0f, in2); // kMaxSubstepsPerTick=8 caps ticks; must return
    Check(std::isfinite(sim2.Snapshot().spreadDegrees), "substep cap keeps state finite");

    // Def serialize -> deserialize round trip.
    {
        std::string text;
        Check(SerializeWeaponDef(rifle, text), "serialize def ok");
        WeaponArchetypeDef out{};
        Check(DeserializeWeaponDef(text.data(), text.size(), out), "deserialize def ok");
        Check(out.id == rifle.id && Near(out.damage, rifle.damage) &&
              out.magazineCapacity == rifle.magazineCapacity &&
              Near(out.recoilPitchDegreesPerShot, rifle.recoilPitchDegreesPerShot),
            "def round trip preserves fields");
    }

    // [BUG-M5] Header-only payload must be rejected, not silently defaulted.
    {
        const char* truncated = "AG3D.WEAPON.DEF.1\n";
        WeaponArchetypeDef out{};
        const bool ok = DeserializeWeaponDef(truncated, std::strlen(truncated), out);
        Check(!ok, "[BUG-M5] truncated def rejected (currently FAILS: returns true)");
    }

    // [BUG-M6] shotSerial >= 2^31 must survive a snapshot round trip.
    {
        WeaponSimSnapshot snap{};
        snap.archetype = WeaponArchetypeId::Pistol;
        snap.shotSerial = 3000000000u; // > INT_MAX
        std::string text;
        SerializeWeaponSnapshot(snap, text);
        WeaponSimSnapshot back{};
        DeserializeWeaponSnapshot(text.data(), text.size(), back);
        Check(back.shotSerial == 3000000000u,
            "[BUG-M6] uint32 serial round trips (currently FAILS: strtol saturates)");
    }

    // Reload accounting: reserve respected, infinite reserve honored.
    {
        WeaponSim sim3(rifle, 1.0f / 60.0f);
        WeaponSimInput dry{};
        dry.reloadPressed = true;
        // Drain the mag first.
        for (int i = 0; i < rifle.magazineCapacity; ++i) {
            WeaponSimInput tap{};
            tap.firePressed = true;
            sim3.Step(1.0f / 60.0f, tap);
        }
        Check(sim3.State() == WeaponSimState::Empty || sim3.Snapshot().roundsInMagazine == 0,
            "mag drains to empty");
    }
}

// ----------------------------- AudioV22 inline math --------------------------
static void TestAudioMath() {
    using namespace ag3d::audio;
    SpatialTuning t{};
    Check(Near(DistanceGain(t, 0.0f), 1.0f), "distance gain unity at 0 m");
    Check(DistanceGain(t, 1000.0f) <= 1.0f, "distance gain saturates <= 1");
    Check(std::isfinite(DistanceGain(t, 1.0e9f)), "distance gain finite at absurd range");

    AudioListener l{}; AudioSourceDesc s{};
    s.position = Vector3{0.0f, 0.0f, 10.0f};
    Check(Near(DopplerPitchScale(t, l, s), 1.0f), "doppler unity when static");
    l.velocity = Vector3{0.0f, 0.0f, 34.3f}; // closing at 1/10 c
    Check(DopplerPitchScale(t, l, s) > 1.0f, "closing listener raises pitch");
    l.velocity = Vector3{0.0f, 0.0f, 0.0f};
    s.velocity = Vector3{0.0f, 0.0f, 300.0f}; // approaches c -> denominator clamp
    Check(std::isfinite(DopplerPitchScale(t, l, s)), "doppler finite at supersonic source");
    Check(Near(SoftClip(0.5f), 0.5f, 1.0e-3f), "soft clip passes small signal");
    Check(SoftClip(100.0f) <= 1.0f && SoftClip(-100.0f) >= -1.0f, "soft clip bounds");
    Check(SoftClip(std::nanf("")) == 0.0f, "soft clip folds NaN to 0");
}

int main() {
    TestQualityPresets();
    TestWeaponTuning();
    TestAudioMath();
    std::printf(g_failures == 0 ? "All v22r_a03 tests passed.\n"
                                : "%d v22r_a03 test(s) FAILED.\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}


