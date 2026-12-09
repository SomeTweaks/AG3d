// v22r_c23_tests.cpp
// AG3D v22 round-2 gameplay regression suite.
#include  Gameplay/Weapons/Weapon.h
#include Gameplay/Weapons/Explosion.h
using namespace ag3d;
namespace { int g_failures = 0; void Require(bool c, const char* m){ if(!c){std::printf(FAIL: %s\n,m);++g_failures;} } }
[[nodiscard]] bool Near(float a,float b,float e=1e-3f){return std::fabs(a-b)<=e;}

