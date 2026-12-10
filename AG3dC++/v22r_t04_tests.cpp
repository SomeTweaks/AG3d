// =============================================================================  
// v22r_t04_tests.cpp  
//  
// AG3D v22 AI round 6 tests (src/AI, including v22).  
//  
// Complements existing coverage:  
//   * AI_tests.cpp           - TaskFSM, Perception, RoadNetwork, PopulationSpawner  
//   * v22j_traffic_tests.cpp - TrafficVehicle/TrafficNetwork with hand-built graphs  
//  
// New coverage here:  
//   * TrafficVehicle driven by a real PCG RoadGraph (CityRoadGridGenerator)  
//   * AIMath DeterministicRng determinism and seed behaviour  
//   * TrafficVehicle/TrafficNetwork edge cases (null network, invalid lane,  
//     zero/negative delta, empty graph, Reset)  
//   * Perception close-range 360-degree and vertical-angle edge cases 
// Self-contained: own main(), no test framework.  
//  
// Verify:  
// =============================================================================  
#include "AI/Core/Perception.h"  
#include "AI/Core/TaskFSM.h"  
#include "AI/Population/PopulationSpawner.h"  
#include "AI/Population/RoadNetwork.h"  
#include "AI/v22/TrafficVehicle.h"  
#include "PCG/CityRoadGridGenerator.h"  
#include "AI/Core/Perception.h" 
#include "AI/Core/TaskFSM.h"  
#include "AI/Population/PopulationSpawner.h"  
#include "AI/Population/RoadNetwork.h"  
#include "AI/v22/TrafficVehicle.h"  
#include "PCG/CityRoadGridGenerator.h"  
namespace {  
int g_failures = 0; 
#include <cmath> 
namespace {  
int g_failures = 0; 
namespace { 
int g_failures = 0;
namespace { 
int g_failures = 0;
#include <cmath> 
#include <cstdint> 
namespace {  
int g_failures = 0; 
test 
<test> 
#include <iostream> 
namespace {  
int g_failures = 0; 
<vector> 
#include <cmath> 
#include <vector> 
namespace {  
int g_failures = 0;  
void Check(bool condition, const char* message) {  
    if (condition) {  
        std::cout << "  pass: " << message << ''\n'';  
    } else {  
        std::cerr << "  FAIL: " << message << ''\n'';  
        ++g_failures;  
    }  
} 
namespace {  
int g_failures = 0;  
void Check(bool condition, const char* message) {  
    if (condition) {  
        std::cout << "  pass: " << message << ''\n'';  
    } else {  
        std::cerr << "  FAIL: " << message << ''\n'';  
        ++g_failures;  
    }  
} 
void Section(const char* name) { std::cout << "[" << name << "]\n"; }  
//  
// ---------------------------------------------------------------------------  
// DeterministicRng (AIMath.h)  
// ---------------------------------------------------------------------------  
void TestDeterministicRng() {  
    Section("DeterministicRng");  
//  
    using ag3d::ai::DeterministicRng;  
//  
    // Same seed - sequence.  
    DeterministicRng a(1234u);  
    DeterministicRng b(1234u);  
    for (int i = 0; i < 64; ++i) {  
        Check(a.NextFloat01() == b.NextFloat01(),  
            "same seed produces identical float stream");  
        Check(a.NextUInt32() == b.NextUInt32(),  
            "same seed produces identical uint32 stream");  
    } 
//  
    // Different seed - stream (very likely).  
    DeterministicRng c(5678u);  
    bool differs = false;  
    for (int i = 0; i < 16; ++i) {  
        if (differs) break;  
        differs = (a.NextFloat01() != c.NextFloat01());  
    }  
    Check(differs, "different seed produces a different stream");  
//  
    // Seed 0 maps to the engine's canonical non-zero state.  
    DeterministicRng zero;  
    DeterministicRng canonical(0x6D2B79F5u);  
    for (int i = 0; i < 8; ++i) {  
        Check(zero.NextFloat01() == canonical.NextFloat01(),  
            "seed 0 maps to canonical state 0x6D2B79F5");  
    } 
//  
    // Values stay in [0, 1).  
    DeterministicRng rng(42u);  
    for (int i = 0; i < 256; ++i) {  
        const float v = rng.NextFloat01();  
        Check(v >= 0.0f && v < 1.0f, "NextFloat01 stays within [0, 1)");  
    }  
} 
//  
// ---------------------------------------------------------------------------  
// TrafficVehicle with a real PCG RoadGraph (integration)  
// ---------------------------------------------------------------------------  
void TestTrafficWithPcgRoadGraph() {  
    Section("Traffic + PCG RoadGraph integration");  
//  
    using ag3d::ai::v22::TrafficNetwork;  
    using ag3d::ai::v22::TrafficTuning;  
    using ag3d::pcg::CityRoadGrid;  
    using ag3d::pcg::CityRoadGridSettings;  
    using ag3d::pcg::CityDistrictType;  
//  
    // Build a small city block with the real PCG generator.  
        <-120.0f, -120.0f>, {120.0f, -120.0f>,  
        {120.0f, 120.0f>, <-120.0f, 120.0f>};  
    CityRoadGridSettings settings;  
    settings.blockSpacing = 60.0f;  
    settings.lineJitter = 0.0f;  
    settings.seed = 42u; 
