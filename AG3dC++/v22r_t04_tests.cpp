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
