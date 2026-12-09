// v22r_b02_tests.cpp -- Comprehensive Physics Audit Tests
// Tests all Physics modules for determinism, fixed-dt, NaN guards, OOB, solver stability, contracts.
//
// Compile and link with: ag3d_physics_tests target (CMake)
// Run via ctest as part of the v22 verify pipeline.
//
// Modules under test:
//   - PropDestruction (two-stage break/bend)
//   - WaterHeight / WaterQuads / Buoyancy (legacy placeholders)
//   - Water/v22 BuoyancyV22 (Gerstner waves, hull flotation, drag, wave-following)
//   - Vehicle Suspension (placeholder)
//   - Vehicle Handling (placeholder, hardcoded dt)
//   - Vehicle Damage (placeholder)
//   - ActiveRagdoll (position-based dynamics, distance/cone joints, ground, hits, IK)

#include " Physics/PropDestruction/PropDestruction.h\
#include \Physics/Water/WaterHeight.h\
#include \Physics/Water/WaterQuads.h\
#include \Physics/Water/Buoyancy.h\
#include \Physics/Water/v22/BuoyancyV22.h\
#include \Physics/Vehicles/Suspension.h\
#include \Physics/Vehicles/VehicleHandling.h\
#include \Physics/Vehicles/VehicleDamage.h\
#include \Physics/Ragdoll/ActiveRagdoll.h\

#include \Core/Math/AGMath.h\

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>
