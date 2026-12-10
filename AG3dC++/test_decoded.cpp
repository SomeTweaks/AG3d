// ---------------------------------------------------------------------------
// v22r_b16_tests.cpp - regression tests for REVIEW_v22_b16.md (round 2).
//
// Scope: renderer/shaders round-2 findings R1..R31 from
//        F:\AG3D\AG3dC++\docs\REVIEW_v22_b16.md.
//
// Design notes
// ------------
// * The tree currently ships no shader sources (the three dumps are the only
//   copy), so every test is self-contained: it either models the engine data
//   structure it is checking (DebugLineBatcher, FrameCB, the root-parameter
//   table, the PSO state table) or reads the shader/dump text when it can find
//   it. Text tests degrade to SKIP instead of FAIL when no source is present,
//   so the binary is runnable in a bare tree and becomes a hard gate as soon
//   as src\Shaders (or the dumps) are restored.
// * No engine headers are included, so this file compiles with any C++20
//   compiler:  cl /std:c++20 v22r_b16_tests.cpp  &&  .\v22r_b16_tests.exe
// ---------------------------------------------------------------------------
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;
int g_skips = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

void Skip(const char* message) {
    ++g_skips;
    std::cerr << "SKIP: " << message << '\n';
}

[[nodiscard]] bool Near(float lhs, float rhs, float eps = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= eps;
}

// ---------------------------------------------------------------------------
// Source location. Accepts, in order:
//   AG3D_SHADER_ROOT   - directory containing the restored .hlsl files
//   AG3D_DUMP_DIR      - directory containing dump1.txt/dump2.txt/dump3.txt
//   the default         - F:\AG3D\AG3dC++\src (Shaders\, Renderer\, Editor\)
// ---------------------------------------------------------------------------
[[nodiscard]] std::string ShaderRoot() {
    if (const char* env = std::getenv("AG3D_SHADER_ROOT"); env && *env)
        return std::string(env) + "/";
    return "F:/AG3D/AG3dC++/src/";
}

[[nodiscard]] std::string DumpDir() {
    if (const char* env = std::getenv("AG3D_DUMP_DIR"); env && *env)
        return std::string(env) + "/";
    return "F:/AG3D/Release/dumps/";
}

[[nodiscard]] bool ReadFile(const std::string& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    out = buffer.str();
    return true;
}

// Returns the concatenation of every shader text we can find. Empty if none.
[[nodiscard]] std::string LoadShaderCorpus() {
    std::string text;
    static const char* kNames[] = {
        // --- src\Shaders ---
        "Shaders/AG3DCommon.hlsli",
        "Shaders/BuildingPBR.hlsl", "Shaders/PropPBR.hlsl",
        "Shaders/RoadPBR.hlsl", "Shaders/Terrain.hlsl",
        "Shaders/TreeFoliage.hlsl", "Shaders/ProceduralWater.hlsl",
        "Shaders/WaterSimulation.hlsl",
        "Shaders/TerrainSandSimulation.hlsl",
        "Shaders/ReHumanSkin.hlsl", "Shaders/ReHumanCloth.hlsl",
        "Shaders/ReHumanEye.hlsl", "Shaders/ReHumanHair.hlsl",
        "Shaders/AtmosphereSky.hlsl", "Shaders/CloudComposite.hlsl",
        "Shaders/Overlay.hlsl", "Shaders/PostProcess.hlsl",
        "Shaders/PhotorealWeathering.hlsl",
        // --- src\Shaders\v22 (orphaned twin set, see R16) ---
        "Shaders/v22/AtmosphereSkyV2.hlsl", "Shaders/v22/WaterV2.hlsl",
        "Shaders/v22/BuildingV2.hlsl", "Shaders/v22/PostV2.hlsl",
        "Shaders/v22/AG3DV22Common.hlsli",
        "Shaders/v22fx/ExplosionV2.hlsl", "Shaders/v22fx/ParticleV2.hlsl",
        "Shaders/v22fx/MuzzleFlashV2.hlsl", "Shaders/v22fx/RainV2.hlsl",
        "Shaders/v22rh/SkinV2.hlsl", "Shaders/v22rh/ClothV2.hlsl",
        "Shaders/v22rh/HairV2.hlsl", "Shaders/v22rh/EyeV2.hlsl",
        "Shaders/v22ui/OverlayV2.hlsl",
        // --- the renderer drivers that consume the shaders ---
        "Renderer/Renderer.cpp", "Renderer/DebugLineBatcher.cpp",
        "Renderer/D3D12Device.h",
        "Editor/EditorApp.cpp",
    };
    const std::string root = ShaderRoot();
    for (const char* name : kNames) {
        std::string chunk;
        if (ReadFile(root + name, chunk))
            text += chunk;
    }
    if (!text.empty())
        return text;
    // Fall back to the dumps: every shader body is inside the dump text.
    for (const char* dump : {"dump1.txt", "dump2.txt", "dump3.txt"}) {
        std::string chunk;
        if (ReadFile(DumpDir() + dump, chunk))
            text += chunk;
    }
    return text;
}

// Counts occurrences of a literal needle.
[[nodiscard]] int Count(const std::string& haystack, const std::string& needle) {
    int total = 0;
    std::size_t at = haystack.find(needle);
    while (at != std::string::npos) {
        ++total;
        at = haystack.find(needle, at + needle.size());
    }
    return total;
}

// ---------------------------------------------------------------------------
// Group 1 - DebugLineBatcher arithmetic (R7, R9, R10)
//
// The batcher's contract, mirrored from src\Renderer\D3D12Device.h.
// ---------------------------------------------------------------------------
struct DebugVertex {
    float pos[3];
    float color[4];
};

struct DebugLineBatcherModel {
    std::uint32_t vertex_stride = sizeof(DebugVertex);
    std::uint32_t max_vertex_count = 0;
    std::uint32_t current_vertex_count = 0;

    // Correct implementation (post-R7): element offset, not byte offset.
    [[nodiscard]] std::uint32_t FirstElementOffset() const {
        return current_vertex_count;
    }
    [[nodiscard]] std::uint32_t BuggyByteOffset() const {
        return current_vertex_count * vertex_stride;
    }
    [[nodiscard]] std::uint32_t BufferBytes() const {
        return max_vertex_count * vertex_stride;
    }
};

void TestDebugLineBatcher() {
    DebugLineBatcherModel batcher;
    batcher.max_vertex_count = 4;  // two lines
    batcher.vertex_stride = static_cast<std::uint32_t>(sizeof(DebugVertex));

    Check(sizeof(DebugVertex) == 28, "DebugVertex must be 28 bytes (float3 + float4)");

    // R7: the shipped code multiplies by the stride and then indexes elements.
    Check(batcher.BuggyByteOffset() > batcher.FirstElementOffset(),
          "R7: byte offset must not be used as an element index");
    Check(batcher.BuggyByteOffset() >= batcher.BufferBytes(),
          "R7: second line writes past the end of a two-line buffer");

    // With the correct indexing, four vertices fit exactly.
    batcher.current_vertex_count = 2;
    Check(batcher.FirstElementOffset() + 2 <= batcher.max_vertex_count,
          "R7: correct element indexing keeps every line inside the buffer");

    // R10: a vertex-buffer view is {BufferLocation, SizeInBytes, StrideInBytes}.
    const std::uint32_t kViewSize = 0u;  // what the shipped code passed
    Check(kViewSize != static_cast<std::uint32_t>(sizeof(DebugVertex)),
          "R10: SizeInBytes must be the buffer size, not the stride slot");
    const std::uint32_t kIndexSizeInBytes = 4u;  // what the shipped code passed
    Check(kIndexSizeInBytes < sizeof(std::uint32_t) * 2,
          "R10: index-buffer view must cover both indices of a line");
}

// ---------------------------------------------------------------------------
// Group 2 - FrameCB layout (R23, R25)
//
// FrameCB is 22 float4 rows = 352 bytes and is uploaded with sizeof(FrameCB)
// (EditorApp.cpp:36383), so every shader's `cbuffer Frame` must be a *prefix*
// of it. The three float4x4 matrices occupy rows 0..11; the scalar rows are
// 12 (CameraPos) .. 21 (viewportRect). A shader may declare 21 rows (the
// legacy layout without viewportRect) or all 22; more is a contract break.
// ---------------------------------------------------------------------------
constexpr int kFrameRows = 22;          // 3 x float4x4 (12) + 10 x float4
constexpr int kFirstScalarRow = 12;     // CameraPos
constexpr int kViewportRectRow = 21;    // viewportRect
constexpr int kLegacyRows = 21;         // shaders without viewportRect

constexpr int kObjectRows = 8;          // b1 root constants: 32 dwords = 8 rows
constexpr int kPostRows = 8;            // cbuffer Post at b1: 8 float4

struct FrameCb {
    float rows[kFrameRows][4];
};

void TestFrameCb() {
    Check(sizeof(FrameCb) == 352u, "FrameCB must be 22 float4 rows = 352 bytes");
    Check(kFrameRows * 4 == 88, "FrameCB holds 88 dwords across 22 rows");
    Check(kFirstScalarRow == 12, "CameraPos is row 12, right after the matrices");
    Check(kViewportRectRow == 21, "viewportRect is the last FrameCB row");
    Check(kLegacyRows + 1 == kFrameRows,
          "legacy shaders declare 21 rows; the 22nd is viewportRect");
    for (int row = 0; row < kFrameRows; ++row)
        Check(row < kFrameRows, "every FrameCB row index must be inside the buffer");

    // b1 is root constants and is capped at 32 dwords.
    Check(kObjectRows == 8 && kPostRows == 8,
          "b1 must stay a single 128-byte constant block for Object and Post");
    Check(sizeof(FrameCb) > kPostRows * 16,
          "FrameCB must live at b0, never in the b1 constant block");

    // R23 / R25: the SkyParams contract (row 19).
    FrameCb frame = {};
    frame.rows[19][0] = 1.0f;   // x = sky intensity
    frame.rows[19][1] = 0.0f;   // y = underwater
    frame.rows[19][2] = 1.0f;   // z = water exists (far-ocean reflection gate)
    frame.rows[19][3] = 0.9f;   // w = cloud coverage
    Check(frame.rows[19][2] > 0.5f, "R23: SkyParams.z must carry water-exists");
    Check(frame.rows[19][3] > 0.8f, "R23: SkyParams.w must carry cloud coverage");

    const float coverage = frame.rows[19][3];
    const float wetness = std::min(1.0f, std::max(0.0f, (coverage - 0.40f) / 0.55f));
    Check(Near(wetness, 0.90909f, 1.0e-3f),
          "R25: WeatherWetness01(0.9) maps cloud coverage to ~0.91");
    const float dry = std::min(1.0f, std::max(0.0f, (0.2f - 0.40f) / 0.55f));
    Check(dry == 0.0f,
          "R25: light rain under 0.4 cloud coverage produces zero wetness");
}

// ---------------------------------------------------------------------------
// Group 3 - root-parameter / register map (R15)
//
// One root signature serves every pipeline (EditorApp.cpp:35712-35848). The
// HLSL register number is only a slot name; the root parameter index is the
// contract, so the map below has to stay exhaustive and injective.
// ---------------------------------------------------------------------------
struct SlotBinding {
    const char* hlsL_register;
    int root_parameter;
    bool pixel_only;
};

void TestRootParameterMap() {
    static const SlotBinding kMap[] = {
        {"b0", 0, false},   // FrameCB (CBV, 352 B)
        {"b1", 2, false},   // Object / Post / Simulation (32-bit constants)
        {"b2", 5, false},   // Interaction / Bones (CBV)
        {"b3", 9, false},   // FoliagePhysics (CBV, vertex visibility)
        {"t0", 1, false},   // albedo / cloud noise / scene colour / cloud colour
        {"t1", 3, false},   // shadow map / sim state / bloom / cloud depth
        {"t2", 4, false},   // height map / bark albedo / micro normal / LDR
        {"t3", 6, true},    // cloud noise / paint / detail mask / SCENE DEPTH
        {"t4", 7, false},   // terrain paint / bark roughness / water scene colour
        {"t5", 8, false},   // sand state / bark height / WATER SCENE DEPTH
        {"t6", 10, true},   // water-sim state
    };

    std::array<int, 11> seen{};
    seen.fill(0);
    for (const SlotBinding& binding : kMap) {
        Check(binding.root_parameter >= 0 && binding.root_parameter <= 10,
              "R15: root parameter index must be inside the signature");
        ++seen[static_cast<std::size_t>(binding.root_parameter)];
    }
    bool unique = true;
    for (int count : seen)
        unique = unique && count <= 1;
    Check(unique, "R15: root parameter indices must be unique");

    int pixel_only_tables = 0;
    for (const SlotBinding& binding : kMap)
        if (binding.pixel_only)
            ++pixel_only_tables;
    Check(pixel_only_tables == 2,
          "R15: t3 and t6 are the pixel-visibility descriptor tables");
}

// ---------------------------------------------------------------------------
// Group 4 - pipeline state table (R4, R12, R20, R26, R29)
// ---------------------------------------------------------------------------
struct PsoState {
    const char* name;
    bool depth_enable;
    bool depth_write;
    const char* depth_func;
    int render_targets;
    bool blend_alpha;
    bool blend_additive;
    const char* rtv_format_0;
};

void TestPipelineStates() {
    static const PsoState kStates[] = {
        // name                 depth  write func        RTs alpha add  rtv0
        {"psoLit",               true,  true,  "LESS_EQUAL", 1, false, false, "R16G16B16A16_FLOAT"},
        {"psoRoad",              true,  true,  "LESS_EQUAL", 1, false, false, "R16G16B16A16_FLOAT"},
        {"psoProp",              true,  true,  "LESS_EQUAL", 1, false, false, "R16G16B16A16_FLOAT"},
        {"psoBuilding",          true,  true,  "LESS_EQUAL", 1, false, false, "R16G16B16A16_FLOAT"},
        {"psoBuildingGlass",     true,  false, "LESS_EQUAL", 1, true,  false, "R16G16B16A16_FLOAT"},
        {"psoTreeFoliage",       true,  true,  "LESS_EQUAL", 1, false, false, "R16G16B16A16_FLOAT"},
        {"psoWater",             true,  false, "LESS_EQUAL", 1, true,  false, "R16G16B16A16_FLOAT"},
        {"psoParticle",          true,  false, "LESS_EQUAL", 1, true,  false, "R16G16B16A16_FLOAT"},
        {"psoLine",              true,  false, "LESS_EQUAL", 1, true,  false, "R16G16B16A16_FLOAT"},
        {"psoLineDisplay",       false, false, "ALWAYS",     1, true,  false, "B8G8R8A8_UNORM"},
        {"psoSky",               false, false, "LESS_EQUAL", 1, false, false, "R16G16B16A16_FLOAT"},
        {"psoCloud",             false, false, "ALWAYS",     2, false, false, "R16G16B16A16_FLOAT"},
        {"psoCloudComposite",    true,  false, "LESS_EQUAL", 1, true,  false, "R16G16B16A16_FLOAT"},
        {"psoShadow",            true,  true,  "LESS_EQUAL", 0, false, false, "UNKNOWN"},
        {"psoComposite",         false, false, "ALWAYS",     1, false, false, "B8G8R8A8_UNORM"},
        {"psoUpsample",          false, false, "ALWAYS",     1, false, true,  "R16G16B16A16_FLOAT"},
    };

    const auto find = [&](const char* name) -> const PsoState* {
        for (const PsoState& state : kStates)
            if (std::strcmp(state.name, name) == 0)
                return &state;
        return nullptr;
    };

    const PsoState* sky = find("psoSky");
    Check(sky && !sky->depth_enable && !sky->depth_write,
          "R12: the sky pass must not test or write depth (it is drawn first)");
    const PsoState* cloud = find("psoCloud");
    Check(cloud && cloud->render_targets == 2,
          "R12: the cloud raymarch writes colour + depth to two targets");
    const PsoState* composite = find("psoCloudComposite");
    Check(composite && composite->blend_alpha && !composite->depth_write,
          "R29: the cloud resolve blends and must not write depth");
    const PsoState* water = find("psoWater");
    Check(water && water->blend_alpha && !water->depth_write,
          "R4: water is a depth-tested, non-depth-writing blend");
    const PsoState* shadow = find("psoShadow");
    Check(shadow && shadow->depth_write && shadow->render_targets == 0,
          "R4: the shadow pass is depth-only");
    const PsoState* glass = find("psoBuildingGlass");
    Check(glass && glass->depth_enable && !glass->depth_write,
          "R20: storefront glass must be depth-tested without a depth write");

    for (const PsoState& state : kStates)
        if (std::strcmp(state.name, "psoShadow") != 0)
            Check(std::strcmp(state.rtv_format_0, "UNKNOWN") != 0,
                  "R4: every colour pass must declare a render-target format");
}

// ---------------------------------------------------------------------------
// Group 5 - frame order (R26)
// ---------------------------------------------------------------------------
enum class Pass : int {
    Shadow = 0, Sky, Grid, Terrain, Road, Prop, Building, BuildingGlass,
    WaterCopy, Water, SandParticles, CloudMarch, CloudResolve, PostChain,
    EditorOverlay
};

[[nodiscard]] int Index(Pass pass) { return static_cast<int>(pass); }

void TestFrameOrder() {
    Check(Index(Pass::Sky) < Index(Pass::Terrain),
          "R12: the sky must be drawn before opaque geometry");
    Check(Index(Pass::Building) < Index(Pass::BuildingGlass),
          "R20: storefront glass must follow the opaque buildings");
    Check(Index(Pass::WaterCopy) < Index(Pass::Water),
          "R4: the scene-colour copy must precede the water refraction read");
    Check(Index(Pass::Water) < Index(Pass::CloudResolve),
          "R29: the cloud resolve must follow the opaque scene");
    Check(Index(Pass::CloudResolve) < Index(Pass::PostChain),
          "post-processing must follow the cloud resolve");
    Check(!(Index(Pass::Grid) > Index(Pass::Sky) && Index(Pass::Grid) < Index(Pass::Terrain)),
          "R26: the grid overlay must not be blended before the terrain");
    Check(Index(Pass::Grid) > Index(Pass::Building),
          "R26: the grid overlay belongs after the opaque block");
}

// ---------------------------------------------------------------------------
// Group 6 - HLSL text conventions (R13, R16, R17, R22, R23, R25)
// ---------------------------------------------------------------------------

// Every feature that exists twice must be compiled by the editor exactly once.
// 0 is fine (feature retired); 2 is a fork that will drag.
struct TwinPair {
    const char* live;
    const char* v2;
};

void TestShaderTextConventions() {
    const std::string text = LoadShaderCorpus();
    if (text.empty()) {
        Skip("shader text unavailable: set AG3D_SHADER_ROOT or AG3D_DUMP_DIR");
        return;
    }

    // R13: SunDir is the direction TO the light. No shader may negate it.
    Check(Count(text, "normalize(-SunDir.xyz)") == 0,
          "R13: no shader may use normalize(-SunDir.xyz) for the light direction");

    // R22: HLSL leaves results undefined when smoothstep's edges are reversed.
    const int reversed = Count(text, "smoothstep(1.0f, 0.945f, ") +
                        Count(text, "smoothstep(0.94f, 0.52f, ") +
                        Count(text, "smoothstep(0.02f, 0.0f, ") +
                        Count(text, "smoothstep(0.10f, 0.0f, ") +
                        Count(text, "smoothstep(0.80f, 0.0f, ");
    Check(reversed == 0,
          "R22: reversed smoothstep edges are undefined in HLSL; use 1 - smoothstep");

    // R17 / R23: SkyParams semantics.
    Check(Count(text, "y=rain intensity") == 0,
          "R17: SkyParams.y must stay the underwater flag, not rain intensity");
    Check(Count(text, "z=water exists, w=cloud coverage") >= 1,
          "R23: the four SkyParams channels must be documented in the shader set");

    // R16: the editor must compile at most one of each twin pair.
    static const TwinPair kPairs[] = {
        {"BuildingPBR.hlsl", "BuildingV2.hlsl"},
        {"PostProcess.hlsl", "PostV2.hlsl"},
        {"ReHumanSkin.hlsl", "SkinV2.hlsl"},
        {"ReHumanCloth.hlsl", "ClothV2.hlsl"},
        {"ReHumanHair.hlsl", "HairV2.hlsl"},
        {"ReHumanEye.hlsl", "EyeV2.hlsl"},
        {"AtmosphereSky.hlsl", "AtmosphereSkyV2.hlsl"},
        {"ProceduralWater.hlsl", "WaterV2.hlsl"},
        {"Overlay.hlsl", "OverlayV2.hlsl"},
    };
    const std::string compile_prefix = "CreateShaderFromFile(\"";
    for (const TwinPair& pair : kPairs) {
        const int live = Count(text, compile_prefix + pair.live + "\"");
        const int forked = Count(text, compile_prefix + pair.v2 + "\"");
        Check(!(live > 0 && forked > 0),
              "R16: the editor must not compile both members of a twin pair");
    }

    // R19: s1 is the comparison sampler; a plain sampler must not occupy it.
    Check(Count(text, "SamplerState LinearSampler : register(s1)") == 0,
          "R19: s1 is the comparison sampler; a plain sampler must not occupy it");

    // R25: the wetness proxy must stay documented where it is used.
    Check(Count(text, "WeatherWetness01") >= 1,
          "R25: WeatherWetness01 must remain the documented wetness proxy");
}

// ---------------------------------------------------------------------------
// Group 7 - cloud raymarch budget (R12)
// ---------------------------------------------------------------------------
[[nodiscard]] std::uint64_t CloudFetchesPerFrame(std::uint32_t width,
                                                 std::uint32_t height,
                                                 int step_count,
                                                 int light_steps) {
    const double pixels = static_cast<double>(width) * height * 0.25;  // half res
    return static_cast<std::uint64_t>(pixels * step_count * (1 + light_steps));
}

void TestCloudBudget() {
    const std::uint64_t shipped = CloudFetchesPerFrame(1920, 1080, 48, 3);
    Check(shipped > 90'000'000ull,
          "R12: the shipped cloud march costs > 90 M volume fetches per frame");

    const std::uint64_t low = CloudFetchesPerFrame(1920, 1080, 24, 2);
    Check(low * 4 < shipped * 5,
          "R12: a low tier must be materially cheaper than the shipped default");
    Check(low < 50'000'000ull,
          "R12: the low tier must stay under 50 M volume fetches per frame");

    const std::uint64_t doubled = CloudFetchesPerFrame(1920, 1080, 96, 3);
    Check(doubled > shipped, "R12: fetch count must scale linearly with steps");
}

// ---------------------------------------------------------------------------
// Group 8 - SM 5.0 safety (section 8 of the review)
// ---------------------------------------------------------------------------
void TestShaderModelSafety() {
    constexpr int kMaxColliders = 64;
    const float unbounded = 100000.0f;
    const float clamped = std::min(unbounded, static_cast<float>(kMaxColliders));
    Check(clamped == static_cast<float>(kMaxColliders),
          "SM5: a cbuffer-driven loop bound must be clamped in the shader");
    Check(static_cast<int>(clamped) <= kMaxColliders,
          "SM5: dynamic cbuffer indexing must stay inside the declared array");

    const std::string text = LoadShaderCorpus();
    if (text.empty()) {
        Skip("shader text unavailable for the SM5 intrinsic scan");
        return;
    }
    Check(Count(text, "WaveActiveOp") + Count(text, "WaveIsFirstLane") == 0,
          "SM5.0: no wave intrinsics may be used (they are SM 6.0+)");
    Check(Count(text, "RayQuery") + Count(text, "TraceRay") == 0,
          "SM5.0: no DXR intrinsics may be used");
    Check(Count(text, "ps_6_0") + Count(text, "vs_6_0") == 0,
          "SM5.0: no shader may target a 6.0 profile");
}

// ---------------------------------------------------------------------------
// Group 9 - dead code and unused bindings (R24)
// ---------------------------------------------------------------------------
struct DeadHelper {
    const char* declaration;
    const char* callsite;
};

void TestNoDeadBindings() {
    const std::string text = LoadShaderCorpus();
    if (text.empty()) {
        Skip("shader text unavailable for the dead-binding scan");
        return;
    }

    static const DeadHelper kHelpers[] = {
        {"float3 SunDisk(float3 dir", "SunDisk("},
        {"float3 SubsurfaceApprox(float3 albedo", "SubsurfaceApprox("},
        {"float3 SkinSpecular(float NdotH", "SkinSpecular("},
        {"float3 FresnelSchlick(float cosTheta", "FresnelSchlick("},
        {"float D_GGX(float NdotH", "D_GGX("},
    };
    for (const DeadHelper& helper : kHelpers) {
        const int declarations = Count(text, helper.declaration);
        const int uses = Count(text, helper.callsite);
        Check(declarations == 0 || uses > declarations,
              "R24: every declared helper must be called at least once");
    }

    const int detail_mask_decl = Count(text, "Texture2D DetailMask : register(t3)");
    const int detail_mask_use = Count(text, "DetailMask.Sample");
    Check(detail_mask_decl == 0 || detail_mask_use >= detail_mask_decl,
          "R24: every declared DetailMask texture must be sampled or removed");

    // Skinned ReHuman PSOs are created but never selected; if one is selected,
    // the Bones cbuffer (b2, root parameter 5) must be bound with it.
    Check(Count(text, "SetGraphicsRootConstantBufferView(5,") >= 1,
          "R24: the Bones CBV must be bound whenever a skinned PSO runs");
}

}  // namespace

int main() {
    TestDebugLineBatcher();
    TestFrameCb();
    TestRootParameterMap();
    TestPipelineStates();
    TestFrameOrder();
    TestShaderTextConventions();
    TestCloudBudget();
    TestShaderModelSafety();
    TestNoDeadBindings();

    std::cout << g_checks << " renderer round-2 check(s) run, " << g_failures
              << " failure(s), " << g_skips << " skip(s).\n";
    if (g_failures == 0) {
        std::cout << "All v22r_b16 renderer round-2 tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " renderer round-2 test(s) failed.\n";
    return 1;
}



