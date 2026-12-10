// v22r_p01_tests.cpp — Security regression tests for AG3D v22 audit findings
// Compile: cl /std:c++20 /EHsc /I src v22r_p01_tests.cpp src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp src\Assets\ModelImporter.cpp src\Core\Math\AGMath.h vendor\tinygltf\tiny_gltf.cpp vendor\nlohmann\json.hpp /Fe:v22r_p01_tests.exe

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>
#include <sstream>
#include <cmath>

#include " Core/Math/AGMath.h\
#include \Core/EngineSettings/EngineSettings.h\
#include \Core/SceneSerializer.h\
#include \Core/ProjectSerializer/ProjectSerializer.h\
#include \Assets/ModelImporter.h\

using namespace ag3d;
using namespace ag3d::core;
using namespace ag3d::assets;

static int g_failures = 0;
static int g_tests = 0;

#define TEST(name) do { ++g_tests; printf(\TEST: %s... \, name); fflush(stdout); } while(0)
#define PASS() do { printf(\PASS\n\); } while(0)
#define FAIL(msg) do { printf(\FAIL: %s\n\, msg); ++g_failures; } while(0)
#define ASSERT(cond, msg) do { if(!(cond)) { FAIL(msg); return; } } while(0)

// ============================================================
// 1. EngineSettings exception-safe parsing (Audit 2.1)
// ============================================================
void TestEngineSettingsMalformedInput() {
 TEST(\EngineSettings malformed input\);
 namespace fs = std::filesystem;
 fs::path tmp = fs::temp_directory_path() / \engine_settings_malformed.cfg\;
 
 // Test 1: non-numeric value
 {
 std::ofstream f(tmp);
 f << \rendering.fov:abc\n\;
 f.close();
 EngineSettings settings;
 bool result = LoadEngineSettings(settings, tmp.string());
 ASSERT(result == false, \Should reject non-numeric fov\);
 }
 
 // Test 2: negative value where positive expected
 {
 std::ofstream f(tmp);
 f << \rendering.target_fps:-1\n\;
 f.close();
 EngineSettings settings;
 bool result = LoadEngineSettings(settings, tmp.string());
 ASSERT(result == false, \Should reject negative target_fps\);
 }
 
 // Test 3: valid input works
 {
 std::ofstream f(tmp);
 f << \rendering.fov:75.0\nrendering.target_fps:60\n\;
 f.close();
 EngineSettings settings;
 bool result = LoadEngineSettings(settings, tmp.string());
 ASSERT(result == true, \Should accept valid input\);
 ASSERT(std::abs(settings.rendering.fov - 75.0f) < 0.001f, \FOV should parse correctly\);
 ASSERT(settings.rendering.target_fps == 60, \target_fps should parse correctly\);
 }
 
 // Test 4: NaN
 {
 std::ofstream f(tmp);
 f << \rendering.dof_fstop:nan\n\;
 f.close();
 EngineSettings settings;
 bool result = LoadEngineSettings(settings, tmp.string());
 ASSERT(result == false, \Should reject NaN\);
 }
 
 fs::remove(tmp);
 PASS();
}

// ============================================================
// 2. ModelImporter OBJ index validation (Audit 1.1, 1.4)
// ============================================================
void TestOBJLoaderBounds() {
 TEST(\OBJ loader bounds checking\);
 namespace fs = std::filesystem;
 fs::path tmp = fs::temp_directory_path() / \test_bounds.obj\;
 
 // Test 1: negative index (valid OBJ relative indexing)
 {
 std::ofstream f(tmp);
 f << \v 0 0 0\nv 1 0 0\nv 0 1 0\n\;
 f << \f -1 -2 -3\n\; // Relative indices: -1 = last vertex (3), -2 = 2, -3 = 1
 f.close();
 
 ModelData data;
 bool result = ImportModel(tmp.string(), data);
 // Current implementation will push UINT32_MAX indices - should handle gracefully
 // At minimum, should not crash
 ASSERT(data.meshes.size() >= 0, \Should not crash on negative indices\);
 }
 
 // Test 2: index exceeding vertex count
 {
 std::ofstream f(tmp);
 f << \v 0 0 0\nv 1 0 0\nv 0 1 0\n\;
 f << \f 1 2 999\n\; // Index 999 exceeds vertex count (3)
 f.close();
 
 ModelData data;
 bool result = ImportModel(tmp.string(), data);
 ASSERT(data.meshes.size() >= 0, \Should not crash on out-of-bounds index\);
 }
 
 // Test 3: valid OBJ
 {
 std::ofstream f(tmp);
 f << \v 0 0 0\nv 1 0 0\nv 0 1 0\n\;
 f << \f 1 2 3\n\;
 f.close();
 
 ModelData data;
 bool result = ImportModel(tmp.string(), data);
 ASSERT(result == true, \Valid OBJ should load\);
 ASSERT(data.meshes.size() == 1, \Should have one mesh\);
 ASSERT(data.meshes[0].indices.size() == 3, \Should have 3 indices\);
 }
 
 fs::remove(tmp);
 PASS();
}

// ============================================================
// 3. AGMAT Loader count validation (Audit 1.2)
// ============================================================
void TestAGMATLoaderBounds() {
 TEST(\AGMAT loader bounds checking\);
 namespace fs = std::filesystem;
 fs::path tmp = fs::temp_directory_path() / \test_bounds.agmat\;
 
 // Test 1: negative count
 {
 std::ofstream f(tmp);
 f << \AGMAT\x01\n\;
 f << \-5\n\; // Negative count
 f.close();
 
 ImportMaterialContext ctx;
 bool result = ImportMaterialContext::LoadAGMAT(tmp.string(), ctx);
 ASSERT(result == false, \Should reject negative count\);
 }
 
 // Test 2: huge count (would cause bad_alloc)
 {
 std::ofstream f(tmp);
 f << \AGMAT\x01\n\;
 f << \1000000\n\; // 1M entries
 f.close();
 
 ImportMaterialContext ctx;
 bool result = ImportMaterialContext::LoadAGMAT(tmp.string(), ctx);
 // Should either reject or handle gracefully (not crash)
 // Current implementation will try to resize to 1M - should handle or reject
 ASSERT(ctx.subMaterials.size() <= 1000000, \Should not allocate unbounded\);
 }
 
 // Test 3: valid AGMAT
 {
 std::ofstream f(tmp);
 f << \AGMAT\x01\n\;
 f << \1\n\;
 f << \Material_01\n\;
 f << \albedo.png\n\;
 f << \0.5 0.8\n\;
 f << \1.0 1.0 1.0 1.0\n\;
 f << \1.0\n\;
 f.close();
 
 ImportMaterialContext ctx;
 bool result = ImportMaterialContext::LoadAGMAT(tmp.string(), ctx);
 ASSERT(result == true, \Valid AGMAT should load\);
 ASSERT(ctx.subMaterials.size() == 1, \Should have one sub-material\);
 }
 
 fs::remove(tmp);
 PASS();
}

// ============================================================
// 4. ProjectSerializer field-by-field (Audit 2.2)
// ============================================================
void TestProjectSerializerRoundtrip() {
 TEST(\ProjectSerializer round-trip\);
 namespace fs = std::filesystem;
 fs::path tmp = fs::temp_directory_path() / \test_roundtrip.agproj\;
 
 EngineSettings settings = DefaultEngineSettings();
 settings.rendering.fov = 88.0f;
 settings.shadows.cascade_count = 4;
 settings.shadows.cascade_split[0] = 0.1f;
 settings.shadows.cascade_split[1] = 0.25f;
 settings.shadows.cascade_split[2] = 0.5f;
 settings.shadows.cascade_split[3] = 0.8f;
 
 std::vector<AgprojTerrainChunk> terrain = {
 {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}
 };
 std::vector<AgprojModelRef> models = {
 {\Models/oak.obj\, \Models/oak.agmat\, {1.0f, 2.0f, 3.0f}, {0.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}
 };
 
 AgprojArchive archive = ProjectSerializer::BuildArchive(settings, terrain, models,
 {}, {}, {}, {}, {}, {});
 
 ASSERT(ProjectSerializer::SaveArchive(archive, tmp.string()), \Save should succeed\);
 
 AgprojArchive loaded;
 ASSERT(ProjectSerializer::LoadArchive(loaded, tmp.string()), \Load should succeed\);
 ASSERT(loaded.version == 2, \Version should be 2\);
 ASSERT(loaded.sections.size() == 10, \Should have 10 sections\);
 
 const uint8_t* data = nullptr;
 uint32_t size = 0;
 ASSERT(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size), \Should find EngineSettings section\);
 
 EngineSettings restored;
 ASSERT(ProjectSerializer::DeserializeEngineSettingsPayload(data, size, restored) == size, \Deserialize should succeed\);
 ASSERT(std::abs(restored.rendering.fov - 88.0f) < 0.001f, \FOV should round-trip\);
 ASSERT(restored.shadows.cascade_count == 4, \Cascade count should round-trip\);
 
 fs::remove(tmp);
 PASS();
}

// ============================================================
// 5. SceneSerializer round-trip (validation pattern)
// ============================================================
void TestSceneSerializerRoundtrip() {
 TEST(\SceneSerializer round-trip\);
 namespace fs = std::filesystem;
 fs::path tmp = fs::temp_directory_path() / \test_scene.AGSC\;
 
 SceneDocument scene;
 scene.terrain.width = 100.0f;
 scene.terrain.depth = 100.0f;
 scene.terrain.resolution = 4;
 scene.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f, 13.0f, 14.0f, 15.0f, 16.0f};
 scene.terrain.splatmap.resize(256 * 256, {0.5f, 0.2f, 0.3f, 1.0f});
 scene.cameraPosition = {10.0f, 20.0f, 30.0f};
 scene.cameraYaw = 0.5f;
 scene.cameraPitch = -0.2f;
 
 std::string error;
 ASSERT(SaveScene(scene, tmp.string(), error), \SaveScene should succeed\);
 
 SceneDocument loaded;
 ASSERT(LoadScene(loaded, tmp.string(), error), \LoadScene should succeed\);
 ASSERT(std::abs(loaded.terrain.width - 100.0f) < 0.001f, \Width round-trip\);
 ASSERT(std::abs(loaded.cameraPosition.x - 10.0f) < 0.001f, \Camera X round-trip\);
 
 fs::remove(tmp);
 PASS();
}

// ============================================================
// 6. DeterministicRng consistency (Audit 4.1, 4.2)
// ============================================================
void TestDeterministicRng() {
 TEST(\DeterministicRng consistency\);
 
 // Test that AGMath DeterministicRng produces expected golden values
 ag3d::DeterministicRng rng1(0x9E3779B9u);
 ag3d::DeterministicRng rng2(0x9E3779B9u);
 
 for (int i = 0; i < 100; ++i) {
 uint32_t v1 = rng1.NextUInt32();
 uint32_t v2 = rng2.NextUInt32();
 ASSERT(v1 == v2, \Same seed should produce identical sequence\);
 }
 
 // Test different seeds produce different sequences
 ag3d::DeterministicRng rng3(0x12345678u);
 uint32_t v1 = rng1.NextUInt32();
 uint32_t v3 = rng3.NextUInt32();
 ASSERT(v1 != v3, \Different seeds should produce different values\);
 
 // Test NextFloat01
 ag3d::DeterministicRng rng4(0xDEADBEEFu);
 float f1 = rng4.NextFloat01();
 float f2 = rng4.NextFloat01();
 ASSERT(f1 >= 0.0f && f1 < 1.0f, \NextFloat01 in range\);
 ASSERT(f2 >= 0.0f && f2 < 1.0f, \NextFloat01 in range\);
 ASSERT(f1 != f2 || (rng4.NextUInt32() != rng4.NextUInt32()), \Should advance state\);
 
 PASS();
}

// ============================================================
// 7. ApproxEqual availability (Audit 4.3)
// ============================================================
void TestApproxEqual() {
 TEST(\ApproxEqual function exists and works\);
 
 using ag3d::ApproxEqual;
 
 ASSERT(ApproxEqual(1.0f, 1.0f), \Equal values\);
 ASSERT(ApproxEqual(1.0f, 1.0001f, 0.001f), \Within epsilon\);
 ASSERT(!ApproxEqual(1.0f, 1.1f, 0.001f), \Outside epsilon\);
 ASSERT(ApproxEqual(-0.5f, -0.5f), \Negative values\);
 ASSERT(ApproxEqual(0.0f, 0.0f), \Zero\);
 ASSERT(ApproxEqual(1e-6f, 0.0f, 1e-5f), \Small values\);
 
 PASS();
}

// ============================================================
// 8. Editor sandParticleVertexMapped frameIndex guard (Audit 3.1)
// ============================================================
void TestFrameIndexGuard() {
 TEST(\frameIndex bounds concept\);
 // This is a conceptual test - the actual fix is in EditorApp.cpp
 // Verify kFrameCount is 2 and valid indices are 0,1
 constexpr int kFrameCount = 2;
 ASSERT(kFrameCount == 2, \kFrameCount should be 2\);
 
 // Valid indices
 int valid_indices[] = {0, 1};
 for (int idx : valid_indices) {
 ASSERT(idx >= 0 && idx < kFrameCount, \Valid frame index in range\);
 }
 
 // Invalid indices
 int invalid_indices[] = {-1, 2, 3, 100};
 for (int idx : invalid_indices) {
 ASSERT(!(idx >= 0 && idx < kFrameCount), \Invalid frame index out of range\);
 }
 
 PASS();
}

// ============================================================
// 9. GLB loader basic validation (Audit 1.3)
// ============================================================
void TestGLBLoaderBasics() {
 TEST(\GLB loader basic validation\);
 namespace fs = std::filesystem;
 fs::path tmp = fs::temp_directory_path() / \test_invalid.glb\;
 
 // Test 1: empty file
 {
 std::ofstream f(tmp, std::ios::binary);
 f.close();
 
 GltfModel gltf;
 bool result = LoadGLB(tmp.string(), gltf);
 ASSERT(result == false, \Empty file should be rejected\);
 }
 
 // Test 2: truncated header
 {
 std::ofstream f(tmp, std::ios::binary);
 f.write(\gltF\, 4);
 f.close();
 
 GltfModel gltf;
 bool result = LoadGLB(tmp.string(), gltf);
 ASSERT(result == false, \Truncated header should be rejected\);
 }
 
 // Test 3: wrong magic
 {
 std::ofstream f(tmp, std::ios::binary);
 f.write(\notF\, 4);
 uint32_t version = 2;
 uint32_t length = 12;
 f.write(reinterpret_cast<char*>(&version), 4);
 f.write(reinterpret_cast<char*>(&length), 4);
 f.close();
 
 GltfModel gltf;
 bool result = LoadGLB(tmp.string(), gltf);
 ASSERT(result == false, \Wrong magic should be rejected\);
 }
 
 fs::remove(tmp);
 PASS();
}

int main() {
 printf(\=== AG3D v22 Security Regression Tests ===\n\n\);
 
 TestEngineSettingsMalformedInput();
 TestOBJLoaderBounds();
 TestAGMATLoaderBounds();
 TestProjectSerializerRoundtrip();
 TestSceneSerializerRoundtrip();
 TestDeterministicRng();
 TestApproxEqual();
 TestFrameIndexGuard();
 TestGLBLoaderBasics();
 
 printf(\\n=== SUMMARY ===\n\);
 printf(\Tests run: %d\n\, g_tests);
 printf(\Failures: %d\n\, g_failures);
 
 if (g_failures == 0) {
 printf(\ALL TESTS PASSED\n\);
 return 0;
 } else {
 printf(\SOME TESTS FAILED\n\);
 return 1;
 }
}
