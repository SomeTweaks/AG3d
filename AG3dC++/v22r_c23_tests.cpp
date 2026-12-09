// v22r_c23_tests.cpp
// AG3D v22 round-2 gameplay regression suite.
// Determinism + contract tests for the Gameplay modules audited in v22/c23.
//
// Build (from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /I src v22r_c23_tests.cpp ^
//     src\Gameplay\Weapons\Weapon.cpp ^
//     src\Gameplay\Weapons\Explosion.cpp ^
//     src\Gameplay\Weapons\Projectile.cpp ^
//     src\Gameplay\Weapons\v22\WeaponTuningV22.cpp ^
//     src\Gameplay\Weapons\v22\BallisticsV22.cpp ^
//     src\Gameplay\v22\MissionRunner.cpp ^
//     src\Gameplay\v22\PickupSpawner.cpp ^
//     src\Gameplay\Player\PlayerController.cpp ^
//     /Fe:F:\WinTemp\v22r_c23_tests.exe
//   F:\WinTemp\v22r_c23_tests.exe
//
// NOTE: PlayerController.cpp pulls in AGMath collision helpers (RayHit,
// IntersectRayAabb/Plane, ClosestPointOnSegment, NormalizeAabb). If those
// live in separate translation units, add their .cpp files to the build line.

#include |QUOTE|Gameplay/Weapons/Weapon.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/Explosion.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/Projectile.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/GameplayMath.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/v22/WeaponTuningV22.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/v22/BallisticsV22.h|QUOTE|
#include |QUOTE|Gameplay/v22/MissionRunner.h|QUOTE|
#include |QUOTE|Gameplay/v22/PickupSpawner.h|QUOTE|
#include |QUOTE|Gameplay/Player/PlayerController.h|QUOTE|

#include <cstdint>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace ag3d;

namespace {

int g_failures = 0;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::printf(|QUOTE|FAIL: %s
|QUOTE|, message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}
[[nodiscard]] bool NearVec(const Vector3& a, const Vector3& b, float eps = 1e-3f) {
    return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
}

} // namespace
// repeat chunk test
#include |QUOTE|Gameplay/Weapons/Weapon.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/Explosion.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/Projectile.h|QUOTE|
using namespace ag3d;
namespace { int g_failures = 0; void Require(bool c, const char* m){ if(!c){std::printf(|QUOTE|FAIL: %s
|QUOTE|, message);++g_failures;} } }
[[nodiscard]] bool Near(float a,float b,float e=1e-3f){return std::fabs(a-b)<=e;}
