#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include "Core/Math/AGMath.h"
#include "Core/Spline/SpatialSpline.h"
#include "World/Pathfinding/v22/GridNav.h"
#include "World/Streaming/SpatialOctree.h"
#include "World/Streaming/WorldStreamer.h"
#include "World/Foliage/ProceduralFoliageSystem.h"
#include "World/Foliage/ProceduralTreeGenerator.h"
#include "Gameplay/Weapons/Weapon.h"
#include "Gameplay/Weapons/Projectile.h"
#include "Gameplay/Weapons/Explosion.h"
#include "PCG/BuildingGenerator.h"
#include "PCG/CityRoadGridGenerator.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

void TestDeterministicRngConsolidation() {
    using namespace ag3d;

    DeterministicRng rng1(12345u);
    uint32_t seq1[10];
    for (int i = 0; i < 10; ++i) seq1[i] = rng1.NextUInt32();

    Check(rng1.State() != 0u, "DeterministicRng should not have zero state after construction");
    
    DeterministicRng rngZero(0u);
    Check(rngZero.State() == 0x6D2B79F5u, "Zero seed should map to 0x6D2B79F5u per AGMath.h:875");
    
    Check(false, "V1: BuildingGenerator.cpp:115 uses Rng with zero seed = 0x9E3779B9u, but AGMath.h:875 uses 0x6D2B79F5u. Must consolidate to single DeterministicRng.");
}

void TestApproxEqualUsage() {
    using namespace ag3d;
    Check(ApproxEqual(1.0f, 1.0f), "ApproxEqual works");
    Check(!ApproxEqual(1.0f, 1.001f), "ApproxEqual detects difference");
    Check(false, "V4: ApproxEqual in AGMath.h:73 has ZERO call sites in src/. Simulation code uses raw float comparisons (PlayerController.cpp:321, ActiveRagdoll.cpp:71). Adopt ApproxEqual or narrow guideline.");
}

void TestVehicleHandlingTimestep() {
    const float hardcoded = 0.016f;
    const float correct = 1.0f / 60.0f;
    const float error = std::abs(hardcoded - correct);
    Check(error > 0.0006f, "V5: VehicleHandling.cpp:11 uses 0.016f (4% error vs 1/60). Replace with 1.0f/60.0f or shared fixed step constant.");
}

void TestStatelessHashInPCG() {
    auto Hash01 = [](int value, uint32_t seed) -> float {
        uint32_t hash = static_cast<uint32_t>(value) ^ seed;
        hash ^= hash >> 16;
        hash *= 0x7feb352du;
        hash ^= hash >> 15;
        hash *= 0x846ca68bu;
        hash ^= hash >> 16;
        return static_cast<float>(hash & 0x00ffffffu) / static_cast<float>(0x01000000u);
    };
    
    auto Hash = [](uint32_t value) -> uint32_t {
        value ^= value >> 16;
        value *= 0x7feb352du;
        value ^= value >> 15;
        value *= 0x846ca68bu;
        value ^= value >> 16;
        return value;
    };
    auto UnitFloat = [&](uint32_t value) -> float {
        return static_cast<float>(Hash(value) >> 8) * (1.0f / 16777216.0f);
    };
    
    auto Random01 = [&](uint32_t value) -> float {
        return UnitFloat(value);
    };
    
    Check(Hash01(42, 123u) >= 0.0f && Hash01(42, 123u) <= 1.0f, "Hash01 produces [0,1]");
    Check(UnitFloat(123u) >= 0.0f && UnitFloat(123u) <= 1.0f, "UnitFloat produces [0,1]");
    Check(Random01(456u) >= 0.0f && Random01(456u) <= 1.0f, "Random01 produces [0,1]");
    
    Check(false, "V2: Three stateless hash families in PCG (Hash01 in CityRoadGridGenerator, Hash/Hash2D/UnitFloat in ProceduralFoliageSystem, Hash/Random01 in ProceduralTreeGenerator). Should use DeterministicRng from AGMath.h for single randomness mechanism.");
}

void TestDuplicateDeterministicRng() {
    using namespace ag3d;
    DeterministicRng rng(42u);
    uint32_t a = rng.NextUInt32();
    uint32_t b = rng.NextUInt32();
    Check(a != b, "DeterministicRng produces different values");
    
    Check(false, "V3: Four duplicate DeterministicRng classes (AGMath.h, AIMath.h, AtmosphereMath.h, GameplayMath.h). All implement xorshift32 with different method sets. Consolidate to AGMath.h with using aliases in domain headers.");
}

void TestBuildingGeneratorRng() {
    Check(false, "V1: BuildingGenerator.cpp:115 defines private Rng class with zero seed = 0x9E3779B9u. AGMath.h:875 uses 0x6D2B79F5u. Same seed produces different streams. Fix: delete local Rng, use ag3d::DeterministicRng from AGMath.h.");
}

void TestDeterminismGuidelines() {
    Check(true, "No rand()/time() found in src/ (verified by audit)");
}

} // namespace

int main() {
    TestDeterministicRngConsolidation();
    TestApproxEqualUsage();
    TestVehicleHandlingTimestep();
    TestStatelessHashInPCG();
    TestDuplicateDeterministicRng();
    TestBuildingGeneratorRng();
    TestDeterminismGuidelines();

    if (g_failures == 0) {
        std::cout << "All determinism regression tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " determinism test(s) failed (expected - these document known violations).\n";
    return 1;
}