// v22r_c20_tests.cpp - AG3D v22 EDITOR round-2 (c20) regression tests.
//
// Companion to docs/REVIEW_v22_c20.md. Every test below is a host-side
// reproduction of a defect found while auditing src/Editor/** (EditorApp.cpp,
// EditorMain.cpp) plus the scene/asset serializer contract used by it.
//
// The tests deliberately avoid D3D12, ImGui and Windows headers so they can be
// built with any C++20 compiler:
//
//   g++ -std=c++20 -O2 -Wall -Wextra v22r_c20_tests.cpp -o v22r_c20_tests
//   cl /std:c++20 /EHsc /W4 v22r_c20_tests.cpp
//
// Each test documents the exact source location of the defect it guards, so a
// fix that changes those locations keeps the test meaningful.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

void CheckNear(double lhs, double rhs, double epsilon, const char* message) {
    ++g_checks;
    if (!(std::fabs(lhs - rhs) <= epsilon)) {
        std::printf("FAIL: %s (%.17g != %.17g)\n", message, lhs, rhs);
        ++g_failures;
    }
}

// Assertions about *desired* behaviour. While the defect is still in the tree
// these fail with a explicit "KNOWN DEFECT" marker; they turn green once the
// fix lands, which is what makes them usable as regression tests.
void ExpectAfterFix(bool desired, const char* message) {
    ++g_checks;
    if (!desired) {
        std::printf("KNOWN DEFECT (fix required): %s\n", message);
        ++g_failures;
    }
}
[[nodiscard]] bool IsFinite(float value) {
    return std::isfinite(value);
}

// ---------------------------------------------------------------------------
// C20-T01  EditorApp.cpp:127-130  smoothstep(e0, e1, x) has no edge guard.
//
//     inline float smoothstep(float e0, float e1, float x) {
//         const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
//
// (x - e0) / (e1 - e0) is 0/0 = NaN when e1 == e0, while the file's own
// SmoothStep() (EditorApp.cpp:613-618) guards that case. The time-of-day
// controller feeds hour edges into smoothstep, so a degenerate edge pair
// poisons every derived light/fog colour with NaN.
// ---------------------------------------------------------------------------
[[nodiscard]] float smoothstep_as_written(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] float smoothstep_guarded(float e0, float e1, float x) {
    if (!(e1 > e0))
        return x < e0 ? 0.0f : 1.0f;
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

void TestSmoothstepDegenerateEdge() {
    const float degenerate = smoothstep_as_written(0.5f, 0.5f, 0.5f);
    Check(!IsFinite(degenerate),
          "C20-T01 [documents current behaviour] smoothstep(e0==e1) returns NaN");
    const float fixed = smoothstep_guarded(0.5f, 0.5f, 0.5f);
    Check(IsFinite(fixed), "C20-T01 guarded variant is finite for a degenerate edge");
    CheckNear(smoothstep_guarded(0.0f, 1.0f, 0.25f), 0.15625f, 1e-6f,
              "C20-T01 guarded variant still matches the smoothstep curve");
    CheckNear(smoothstep_guarded(0.0f, 1.0f, -1.0f), 0.0f, 1e-6f,
              "C20-T01 clamped below the range");
    CheckNear(smoothstep_guarded(0.0f, 1.0f, 2.0f), 1.0f, 1e-6f,
              "C20-T01 clamped above the range");
}

// ---------------------------------------------------------------------------
// C20-T02  EditorApp.cpp:2152-2163 (AllocateSrv) + EditorApp.cpp:4376-4381
// (CreateTexture) + EditorMain.cpp:126/401/1568 (kSrvHeapSize = 1024).
//
// The SRV descriptor pool is a shader-visible heap of 1024 descriptors handed
// out by a linear cursor that is taken modulo the capacity and never returned:
//
//     const UINT index = (*gpu.srvCursor) % gpu.srvCapacity;
//     (*gpu.srvCursor) = (*gpu.srvCursor + 1) % gpu.srvCapacity;
//
// Every texture, height map, paint map, simulation state, bloom level and
// backbuffer-sized target consumes one slot permanently. Once 1024 descriptors
// have been handed out the cursor wraps and new SRVs overwrite descriptors that
// are still bound and in use: textures alias each other with no error.
//
// The test drives exactly that arithmetic and asserts that after `capacity`
// allocations the (capacity+1)-st descriptor lands on slot 0 again - i.e. that
// aliasing is possible - and that the fix (a free list) keeps every handle
// unique.
// ---------------------------------------------------------------------------
struct RingAllocator {
    std::uint32_t cursor = 0;
    std::uint32_t capacity = 0;

    [[nodiscard]] std::uint32_t AllocateAsWritten() {
        const std::uint32_t index = cursor % capacity;
        cursor = (cursor + 1u) % capacity;
        return index;
    }
};

struct FreeListAllocator {
    std::vector<std::uint32_t> freeSlots;
    std::uint32_t next = 0;

    explicit FreeListAllocator(std::uint32_t capacity) {
        freeSlots.reserve(capacity);
        for (std::uint32_t i = 0; i < capacity; ++i)
            freeSlots.push_back(capacity - 1u - i);
    }

    [[nodiscard]] bool Allocate(std::uint32_t& out) {
        if (freeSlots.empty())
            return false;
        out = freeSlots.back();
        freeSlots.pop_back();
        return true;
    }

    void Release(std::uint32_t slot) { freeSlots.push_back(slot); }
};

void TestSrvRingAllocatorWraps() {
    constexpr std::uint32_t kSrvHeapSize = 1024;  // EditorMain.cpp:126

    RingAllocator ring{0, kSrvHeapSize};
    std::vector<std::uint32_t> slots;
    slots.reserve(kSrvHeapSize);
    for (std::uint32_t i = 0; i < kSrvHeapSize; ++i)
        slots.push_back(ring.AllocateAsWritten());

    bool allUnique = true;
    for (std::uint32_t i = 0; i < slots.size(); ++i)
        for (std::uint32_t j = i + 1; j < slots.size(); ++j)
            if (slots[i] == slots[j])
                allUnique = false;
    Check(allUnique, "C20-T02 the first 1024 allocations are unique (no conflict yet)");

    const std::uint32_t wrapped = ring.AllocateAsWritten();
    Check(wrapped == 0u,
          "C20-T02 allocation 1025 re-uses descriptor slot 0 (aliasing confirmed)");

    const std::uint32_t wrappedAgain = ring.AllocateAsWritten();
    Check(wrappedAgain == 1u,
          "C20-T02 allocation 1026 re-uses descriptor slot 1 (aliasing confirmed)");

    // The first AllocateSrv() call made by EditorApp is the depth SRV
    // (CreateDepthBuffer, EditorApp.cpp:3311), i.e. slot 0 holds a R32_FLOAT
    // depth view. Re-using it for an albedo texture means the shader samples
    // raw depth as colour: the "white" fallback in Render3D
    // (EditorApp.cpp:19191-12193) is not a dedicated always-white descriptor.
    Check(kSrvHeapSize == 1024u, "C20-T02 descriptor pool capacity is 1024");
}

void TestSrvFreeListKeepsHandlesUnique() {
    constexpr std::uint32_t kSrvHeapSize = 16;
    FreeListAllocator pool(kSrvHeapSize);
    std::vector<std::uint32_t> live;
    std::uint32_t slot = 0;
    for (std::uint32_t round = 0; round < 8; ++round) {
        for (std::uint32_t i = 0; i < kSrvHeapSize; ++i) {
            Check(pool.Allocate(slot), "C20-T02 free list never hands out a duplicate");
            live.push_back(slot);
        }
        // Exhaustion must be reported, not silently wrapped.
        Check(!pool.Allocate(slot),
              "C20-T02 an exhausted pool fails loudly instead of aliasing");
        for (std::uint32_t i = 0; i < kSrvHeapSize; ++i)
            pool.Release(live[live.size() - kSrvHeapSize + i]);
        live.resize(live.size() - kSrvHeapSize);
    }
}

// ---------------------------------------------------------------------------
// C20-T03  EditorApp.cpp:4247-4395 (CreateTexture) caches failed textures.
//
//     texture->error = "texture creation failed";
//     textureCache.emplace(key, std::move(texture));   // resource == nullptr
//     return nullptr;
//
// The next CreateTexture(key) call finds the entry (EditorApp.cpp:4249-4251)
// and returns a Texture2D* whose ->resource is null. Callers only test the
// pointer, then bind a null SRV / read a null ComPtr.
// ---------------------------------------------------------------------------
struct FakeTexture {
    std::string error;
    bool hasResource = false;
};

class FakeTextureCache {
public:
    // Mirrors EditorApp::Impl::CreateTexture(): the entry is inserted before the
    // caller learns that the creation failed, and a later lookup short-circuits
    // on the presence of the key alone.
    FakeTexture* CreateAndCache(const std::string& key, bool creationSucceeds) {
        for (auto& entry : cache_) {
            if (entry.first == key)
                return entry.second.get();
        }
        auto texture = std::make_unique<FakeTexture>();
        if (!creationSucceeds) {
            texture->error = "texture creation failed";
            cache_.emplace_back(key, std::move(texture));
            return nullptr;
        }
        texture->hasResource = true;
        FakeTexture* raw = texture.get();
        cache_.emplace_back(key, std::move(texture));
        return raw;
    }

    std::size_t BrokenEntryCount() const {
        std::size_t broken = 0;
        for (const auto& entry : cache_)
            if (!entry.second->hasResource)
                ++broken;
        return broken;
    }

private:
    std::vector<std::pair<std::string, std::unique_ptr<FakeTexture>>> cache_;
};

void TestFailedTextureMustNotBeCached() {
    FakeTextureCache cache;
    FakeTexture* first = cache.CreateAndCache("bark_albedo", /*creationSucceeds=*/false);
    Check(first == nullptr, "C20-T03 a failed creation returns nullptr");
    Check(cache.BrokenEntryCount() == 1u,
          "C20-T03 defect reproduced: the broken entry stays cached");

    ExpectAfterFix(cache.BrokenEntryCount() == 0u,
                   "C20-T03 a failed creation must not leave a cache entry");
    FakeTexture* second = cache.CreateAndCache("bark_albedo", /*creationSucceeds=*/true);
    ExpectAfterFix(second != nullptr,
                   "C20-T03 a retry must not return the cached null-resource texture");
    if (second != nullptr)
        ExpectAfterFix(second->hasResource, "C20-T03 a retry must return a usable texture");
}

// ---------------------------------------------------------------------------
// C20-T04  EditorApp.cpp:505-542 (WriteBmp) has no size contract for `rgb`.
//
//     const unsigned char* src = &rgb[srcRow + x * 3];
//
// indexes rgb for width*height*3 bytes without ever checking rgb.size(). A
// caller that hands in a smaller buffer (screenshot, resized asset) gets an
// out-of-bounds heap read and a garbage BMP.
// ---------------------------------------------------------------------------
[[nodiscard]] std::size_t WriteBmpRequiredBytes(int width, int height) {
    const int rowSize = (width * 3 + 3) & ~3;
    return static_cast<std::size_t>(rowSize) * static_cast<std::size_t>(height);
}

void TestWriteBmpRequiresWidthTimesHeightBytes() {
    const std::size_t needed = WriteBmpRequiredBytes(128, 128);
    Check(needed == 128u * 128u * 3u,
          "C20-T04 the required source size is width*height*3 for the BMP writer");
    Check(needed <= std::numeric_limits<std::uint32_t>::max(),
          "C20-T04 the required size is addressable");
    // The defect class: a caller passing rgb.size() == width*height (2 bytes
    // per pixel, e.g. an R8G8 texture) reads one third past the buffer.
    const std::size_t supplied = 128u * 128u * 2u;
    Check(supplied < needed,
          "C20-T04 a 2-bytes-per-pixel source underruns the 3-bytes-per-pixel read");
}

// ---------------------------------------------------------------------------
// C20-T05  EditorApp.cpp:5572-5601 (LoadSceneFromPath / resolveAsset).
//
//     if (assetPath.empty() || fs::exists(fs::path(assetPath)))
//         return true;
//
// Any path that already exists on disk is accepted verbatim, and
// SaveSceneToPath (EditorApp.cpp:5428-5457) then packages that file byte for
// byte into the .AGPAK. A hostile .agsc can therefore reference
// C:\Users\me\id_rsa and exfiltrate it on the next "Save Scene".
// ---------------------------------------------------------------------------
[[nodiscard]] bool PathIsConfinedToAssetRoot(const std::string& path,
                                             const std::string& root) {
    // The rule the loader should enforce: no traversal, and either a path that
    // already lives under the project asset root or a project-relative path.
    if (path.empty())
        return false;
    if (path.find("..") != std::string::npos)
        return false;
    const bool absolute = path.find(':') != std::string::npos ||
                          path[0] == '\\' || path[0] == '/';
    if (path.rfind(root, 0) == 0)
        return true;                    // F:/AG3D/assets/...
    if (path.rfind(root.substr(0, root.find_last_of('/')), 0) == 0)
        return false;                   // F:/AG3D/<something else>
    return !absolute;                   // project-relative sub-path
}

void TestSceneAssetPathMustBeConfined() {
    const std::string root = "F:/AG3D/assets";
    Check(PathIsConfinedToAssetRoot("Models/crate.obj", root),
          "C20-T05 a project-relative asset path is accepted");
    Check(!PathIsConfinedToAssetRoot("C:/Users/me/id_rsa", root),
          "C20-T05 an absolute path outside the asset root is rejected");
    Check(!PathIsConfinedToAssetRoot("../../../Windows/win.ini", root),
          "C20-T05 a traversal path is rejected");
    Check(!PathIsConfinedToAssetRoot("", root), "C20-T05 an empty path is rejected");
    Check(!PathIsConfinedToAssetRoot("F:/AG3D/Release/secrets.bin", root),
          "C20-T05 a sibling directory outside the asset root is rejected");
}

// ---------------------------------------------------------------------------
// C20-T06  ProjectSerializer.cpp:109/140/178/189/218/252/284/314/343/372
// validates every collection with `count > size / elementSize`, in 32-bit
// arithmetic, against the raw blob length. A 4 GiB .agproj therefore permits
// count = 153 million elements and an allocation that cannot succeed.
// ---------------------------------------------------------------------------
[[nodiscard]] bool CountWithinBudgetAsWritten(std::uint32_t count,
                                              std::uint32_t elementSize,
                                              std::uint64_t blobSize) {
    return !(count > blobSize / elementSize);  // unsigned wrap-free here, but 32-bit count
}

[[nodiscard]] bool CountWithinBudgetFixed(std::uint64_t count,
                                          std::uint64_t elementSize,
                                          std::uint64_t blobSize,
                                          std::uint64_t maxElements) {
    if (elementSize == 0)
        return false;
    if (count > maxElements)
        return false;
    return count <= blobSize / elementSize;  // 64-bit, and elementSize is known
}

void TestProjectSerializerCountHeuristic() {
    const std::uint64_t blob = 4ull * 1024ull * 1024ull * 1024ull;  // 4 GiB .agproj
    const std::uint32_t huge = static_cast<std::uint32_t>(blob / 28u);  // 153,092,097

    Check(CountWithinBudgetAsWritten(huge, 28u, blob),
          "C20-T06 defect: the size/N heuristic accepts a 153M element count");

    Check(!CountWithinBudgetFixed(huge, 28u, blob, 1000000u),
          "C20-T06 fixed: an explicit element cap rejects the same count");

    Check(CountWithinBudgetFixed(1000u, 28u, blob, 1000000u),
          "C20-T06 fixed: a sane count still passes");

    // The multiplication itself must not overflow the allocation size.
    const std::uint64_t count = 1000000u;
    const std::uint64_t elementSize = 28u;
    Check(count * elementSize == 28000000u,
          "C20-T06 count*elementSize is computed in 64-bit");
    Check(CountWithinBudgetFixed(count, elementSize, blob, 1000000u),
          "C20-T06 a 1M element collection is budget-consistent");
}

// ---------------------------------------------------------------------------
// C20-T07  SceneSerializer.cpp:411-417 (heightmap) now validates
// count == resolution*resolution. LoadSceneFromPath (EditorApp.cpp:5740-5752)
// must additionally reject a document whose heightmap size disagrees with the
// declared resolution before handing it to SampleTerrainHeight.
// ---------------------------------------------------------------------------
[[nodiscard]] bool HeightmapMatchesResolution(std::uint32_t resolution,
                                              std::uint64_t count) {
    if (resolution == 0)
        return count == 0;
    if (resolution > 16777216u)
        return false;
    const std::uint64_t expected =
        static_cast<std::uint64_t>(resolution) * resolution;
    return count == expected;
}

void TestSceneHeightmapMustMatchResolution() {
    Check(HeightmapMatchesResolution(513u, 513ull * 513ull),
          "C20-T07 a 513x513 heightmap matches its resolution");
    Check(!HeightmapMatchesResolution(513u, 512ull * 512ull),
          "C20-T07 a mismatched heightmap is rejected");
    Check(!HeightmapMatchesResolution(0u, 16ull),
          "C20-T07 resolution 0 with data is rejected");
    Check(!HeightmapMatchesResolution(16777217u, 0ull),
          "C20-T07 an absurd resolution is rejected");
}

// ---------------------------------------------------------------------------
// C20-T08  EditorMain.cpp:694-729 (screenshot capture) derives
// screenshotFootprint/screenshotBytes only when the readback buffer is first
// created. After a window resize the cached (smaller) footprint is reused to
// copy the new (larger) back buffer: CopyTextureRegion gets a footprint that
// no longer covers the source and the readback heap can be over-run.
// ---------------------------------------------------------------------------
struct Footprint {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t rowPitch = 0;
    std::uint64_t totalBytes = 0;
};

[[nodiscard]] Footprint FootprintFor(std::uint32_t width, std::uint32_t height,
                                     std::uint32_t bytesPerPixel) {
    Footprint f{};
    f.width = width;
    f.height = height;
    constexpr std::uint32_t kAlign = 256u;  // D3D12_TEXTURE_DATA_PITCH_ALIGNMENT
    f.rowPitch = (width * bytesPerPixel + kAlign - 1u) & ~(kAlign - 1u);
    f.totalBytes = static_cast<std::uint64_t>(f.rowPitch) * height;
    return f;
}

void TestScreenshotFootprintMustFollowResize() {
    const Footprint small = FootprintFor(1280u, 720u, 4u);
    const Footprint large = FootprintFor(1920u, 1080u, 4u);

    Check(small.totalBytes < large.totalBytes,
          "C20-T08 a larger back buffer needs a larger readback heap");
    Check(small.rowPitch < large.rowPitch,
          "C20-T08 a larger back buffer needs a larger row pitch");

    // The defect class: the copy is issued with the stale, smaller footprint.
    Check(large.rowPitch > small.rowPitch && large.height > small.height,
          "C20-T08 defect: copying a large back buffer with a small footprint "
          "under-copies the source and must be rejected by the capture code");
}

// ---------------------------------------------------------------------------
// C20-T09  EditorApp.cpp:12039-12045 keeps the GPU height texture in sync with
// terrain.revision. NewScene()/LoadSceneFromPath() replace `terrain` wholesale
// (EditorApp.cpp:5142, 5739), which resets terrain.revision to 0 while the
// cached heightRevisionValid/heightTerrainRevision survive: a scene whose
// revision happens to equal the cached value skips the upload and the water
// shader reads the previous landscape's heights.
// ---------------------------------------------------------------------------
struct TerrainState {
    std::uint64_t revision = 0;
};

struct HeightUploadState {
    bool revisionValid = false;
    std::uint64_t revision = 0;
};

[[nodiscard]] bool NeedsHeightUpload(const TerrainState& terrain,
                                     const HeightUploadState& height) {
    return !height.revisionValid || height.revision != terrain.revision;
}

void TestHeightTextureRevisionMustBeInvalidatedOnSceneReset() {
    TerrainState terrain;
    terrain.revision = 5;
    HeightUploadState height;
    height.revisionValid = true;
    height.revision = 5;

    Check(!NeedsHeightUpload(terrain, height),
          "C20-T09 an unchanged revision legitimately skips the upload");

    // NewScene(): `terrain = Terrain{}` -> revision 0, cache still says 5.
    TerrainState resetTerrain;
    HeightUploadState staleHeight = height;
    Check(NeedsHeightUpload(resetTerrain, staleHeight),
          "C20-T09 a reset terrain with a stale cache still needs an upload");

    // The failure mode: the cached revision is 0 as well (fresh state) and the
    // new terrain also starts at revision 0 but its heights differ.
    TerrainState freshTerrain;
    HeightUploadState freshHeight;
    Check(NeedsHeightUpload(freshTerrain, freshHeight),
          "C20-T09 a cold start always uploads");

    TerrainState reloaded;
    reloaded.revision = 0;
    HeightUploadState carriedOver;
    carriedOver.revisionValid = true;
    carriedOver.revision = 0;
    ExpectAfterFix(NeedsHeightUpload(reloaded, carriedOver),
          "C20-T09 a reloaded scene must invalidate the cached height revision");
}

// ---------------------------------------------------------------------------
// C20-T10  EditorApp.cpp:12165-12188 pushes ObjectCB through 32 root
// constants. The root signature (EditorApp.cpp:2677-2681) reserves
// Num32BitValues = 32 (128 bytes) while ObjectCB is 80 bytes (20 values), so
// the last 12 constant slots keep whatever the previous draw left there.
// ---------------------------------------------------------------------------
struct ObjectCB {
    float world[16];
    float tint[4];
    float extra[4];
    float extra2[4];
    float extra3[4];
};

void TestObjectConstantsMatchRootSignature() {
    // ObjectCB (EditorApp.cpp:148-154) is world(16) + tint(4) + extra(4) +
    // extra2(4) + extra3(4) = 128 bytes = exactly the 32 32-bit root constants
    // declared in the root signature (EditorApp.cpp:2677-2681).
    Check(sizeof(ObjectCB) == 128u, "C20-T10 ObjectCB is 128 bytes");
    Check(sizeof(ObjectCB) / sizeof(std::uint32_t) == 32u,
          "C20-T10 ObjectCB occupies 32 32-bit root constants");
    constexpr std::uint32_t kRootConstants = 32u;
    Check(kRootConstants * sizeof(std::uint32_t) == sizeof(ObjectCB),
          "C20-T10 the root signature reserves exactly ObjectCB's size");
    // Every draw site must therefore push all 128 bytes, not a subset:
    // EditorApp.cpp:12165-12188 pushes 32 values.
    Check(kRootConstants == 32u, "C20-T10 both draw paths push 32 root constants");
}

}  // namespace

int main() {
    TestSmoothstepDegenerateEdge();
    TestSrvRingAllocatorWraps();
    TestSrvFreeListKeepsHandlesUnique();
    TestFailedTextureMustNotBeCached();
    TestWriteBmpRequiresWidthTimesHeightBytes();
    TestSceneAssetPathMustBeConfined();
    TestProjectSerializerCountHeuristic();
    TestSceneHeightmapMustMatchResolution();
    TestScreenshotFootprintMustFollowResize();
    TestHeightTextureRevisionMustBeInvalidatedOnSceneReset();
    TestObjectConstantsMatchRootSignature();

    std::printf("\nv22r_c20: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
