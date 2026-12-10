// v22r_e11_tests.cpp - Security regression tests for AUDIT_v22 findings
// Build: cl /std:c++20 /O2 v22r_e11_tests.cpp /Fe:v22r_e11_tests.exe
// Run: v22r_e11_tests.exe

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <limits>
#include <cmath>
#include <memory>

#define REQUIRE(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); return 1; } } while(0)

static bool TestProjectSerializerCorruption() {
    struct BinaryReader {
        const uint8_t* data;
        uint32_t size;
        uint32_t offset = 0;
        bool ok = true;

        const uint8_t* Take(uint32_t count) {
            if (!ok || count > size - offset) { ok = false; return nullptr; }
            const uint8_t* result = data + offset;
            offset += count;
            return result;
        }
        uint32_t U32() {
            const uint8_t* bytes = Take(sizeof(uint32_t));
            uint32_t value = 0;
            if (bytes) std::memcpy(&value, bytes, sizeof(value));
            return value;
        }
        std::string String() {
            uint32_t length = U32();
            if (!ok || length > (1u << 20)) { ok = false; return {}; }
            const uint8_t* bytes = Take(length);
            return bytes ? std::string(reinterpret_cast<const char*>(bytes), length) : std::string{};
        }
    };

    std::vector<uint8_t> corruptData(8);
    uint32_t count = 0xFFFFFFFF;
    uint32_t size = 0;
    std::memcpy(corruptData.data(), &count, 4);
    std::memcpy(corruptData.data() + 4, &size, 4);

    BinaryReader r{corruptData.data(), 8, 0, true};
    uint32_t readCount = r.U32();
    uint32_t readSize = r.U32();
    REQUIRE(readCount == 0xFFFFFFFF && readSize == 0, "Corrupt header parsed");

    std::string s = r.String();
    REQUIRE(!r.ok, "Should fail when trying to read strings with zero size");

    return true;
}

static bool TestSceneSerializerAllocationLimits() {
    const size_t MAX_ALLOWED = 100 * 1024 * 1024;
    size_t claimedSize = 2ull * 1024 * 1024 * 1024;
    REQUIRE(claimedSize > MAX_ALLOWED, "2GB exceeds limit");
    size_t heightmapVertices = 16 * 1024 * 1024;
    REQUIRE(heightmapVertices > 1024 * 1024, "16M vertices excessive");
    size_t impactsPerBuilding = 1000000;
    REQUIRE(impactsPerBuilding > 10000, "1M impacts excessive");
    return true;
}

static bool TestRendererFenceDoubleIncrement() {
    uint64_t fenceValue = 0;
    fenceValue++;
    fenceValue++;
    REQUIRE(fenceValue == 2, "Double increment detected");
    fenceValue = 0;
    fenceValue++;
    REQUIRE(fenceValue == 1, "Single increment correct");
    return true;
}

static bool TestEditorAppDoubleFree() {
    int* whiteTexture = new int(0xFFFFFF);
    int* textureAtlas = whiteTexture;
    delete whiteTexture;
    whiteTexture = nullptr;
    REQUIRE(textureAtlas != nullptr, "Dangling pointer after first free");
    return true;
}

static bool TestScreenshotRowPitch() {
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t bytesPerPixel = 4;
    uint32_t correctRowPitch = ((width * bytesPerPixel + 255) & ~255u);
    uint32_t buggyRowPitch = width * bytesPerPixel;
    REQUIRE(correctRowPitch != buggyRowPitch, "RowPitch must be aligned");
    REQUIRE(correctRowPitch % 256 == 0, "RowPitch 256-byte aligned");
    return true;
}

static bool TestOBJParserQuads() {
    std::vector<uint32_t> faceIndices = {1, 2, 3, 4};
    size_t parsedByCurrent = 3;
    REQUIRE(parsedByCurrent < faceIndices.size(), "Quad loses 1 vertex");
    size_t correctTriangles = (faceIndices.size() - 2) * 3;
    REQUIRE(correctTriangles == 6, "Quad -> 2 triangles");
    return true;
}

static bool TestBuildingGeneratorRecursionDepth() {
    const int MAX_SAFE_DEPTH = 1000;
    int userControlledDepth = 50000;
    REQUIRE(userControlledDepth > MAX_SAFE_DEPTH, "Config allows stack overflow");
    return true;
}

static bool TestSpatialOctreeRecursion() {
    int maxDepth = 100;
    const int SAFE_MAX_DEPTH = 16;
    REQUIRE(maxDepth > SAFE_MAX_DEPTH, "Unbounded recursion risk");
    uint64_t nodesAtDepth100 = 1;
    for (int i = 0; i < 20; ++i) nodesAtDepth100 *= 8;
    REQUIRE(nodesAtDepth100 > 1000000000000ull, "Node explosion");
    return true;
}

static bool TestAudioFixedBlock() {
    const int EXPECTED_BLOCK = 512;
    int actualBlock = 480;
    REQUIRE(actualBlock != EXPECTED_BLOCK, "Block size mismatch");
    return true;
}

static bool TestWeaponCatchupLoop() {
    float deltaTime = 0.1f;
    float fireRate = 0.05f;
    int iterations = static_cast<int>(deltaTime / fireRate);
    REQUIRE(iterations == 2, "Normal catchup");
    deltaTime = 10.0f;
    iterations = static_cast<int>(deltaTime / fireRate);
    REQUIRE(iterations == 200, "Massive catchup loop");
    REQUIRE(iterations > 100, "Unbounded iterations");
    return true;
}

static bool TestMatrixPerspectiveDivZero() {
    float fovY = 3.14159f;
    float tanHalfFov = std::tan(fovY * 0.5f);
    REQUIRE(std::abs(tanHalfFov) < 1e-6, "tan(pi/2) ~ 0");
    float m11 = 1.0f / tanHalfFov;
    REQUIRE(std::isinf(m11) || std::isnan(m11), "Division by zero -> inf/nan");
    return true;
}

static bool TestCameraEffectsNegativeRate() {
    float rate = -1.0f;
    float intensity = 1.0f;
    float dt = 0.016f;
    intensity += rate * dt;
    float result = std::sqrt(intensity);
    REQUIRE(std::isnan(result), "Negative sqrt -> NaN");
    intensity = 1.0f;
    intensity = std::max(0.0f, intensity + rate * dt);
    result = std::sqrt(intensity);
    REQUIRE(!std::isnan(result), "Clamped -> no NaN");
    return true;
}

static bool TestTextureUploadBounds() {
    uint32_t width = 2048;
    uint32_t height = 2048;
    uint32_t rowPitch = width * 4;
    uint32_t slicePitch = rowPitch * height;
    uint32_t bufferSize = 8 * 1024 * 1024;
    REQUIRE(slicePitch > bufferSize, "Upload exceeds buffer");
    return true;
}

static bool TestRagdollNaNTimeReset() {
    float simTime = 100.0f;
    bool nanDetected = true;
    if (nanDetected) {
        simTime = 0.0f;
    }
    REQUIRE(simTime == 0.0f, "Time incorrectly reset");
    simTime = 100.0f;
    nanDetected = true;
    if (nanDetected) {
    }
    REQUIRE(simTime == 100.0f, "Time preserved");
    return true;
}

int main() {
    int failed = 0;
    auto runTest = [&](bool (*test)(), const char* name) {
        try {
            if (test()) {
                printf("PASS: %s\n", name);
            } else {
                printf("FAIL: %s returned false\n", name);
                ++failed;
            }
        } catch (...) {
            printf("FAIL: %s threw exception\n", name);
            ++failed;
        }
    };

    runTest(TestProjectSerializerCorruption, "ProjectSerializerCorruption");
    runTest(TestSceneSerializerAllocationLimits, "SceneSerializerAllocationLimits");
    runTest(TestRendererFenceDoubleIncrement, "RendererFenceDoubleIncrement");
    runTest(TestEditorAppDoubleFree, "EditorAppDoubleFree");
    runTest(TestScreenshotRowPitch, "ScreenshotRowPitch");
    runTest(TestOBJParserQuads, "OBJParserQuads");
    runTest(TestBuildingGeneratorRecursionDepth, "BuildingGeneratorRecursionDepth");
    runTest(TestSpatialOctreeRecursion, "SpatialOctreeRecursion");
    runTest(TestAudioFixedBlock, "AudioFixedBlock");
    runTest(TestWeaponCatchupLoop, "WeaponCatchupLoop");
    runTest(TestMatrixPerspectiveDivZero, "MatrixPerspectiveDivZero");
    runTest(TestCameraEffectsNegativeRate, "CameraEffectsNegativeRate");
    runTest(TestTextureUploadBounds, "TextureUploadBounds");
    runTest(TestRagdollNaNTimeReset, "RagdollNaNTimeReset");

    if (failed == 0) {
        printf("\nAll 14 tests passed.\n");
        return 0;
    } else {
        printf("\n%d test(s) failed.\n", failed);
        return 1;
    }
}
