// ============================================================================
// v22r_b13_tests.cpp - ReHuman (src/Characters/ReHuman) security & contract audit.
//
// Audit slice b13: determinism, LOD budget evaluator correctness, serializer
// round-trip, mesh generation edge cases (0 bones / degenerate), exports.
// Findings are documented in docs/REVIEW_v22_b13.md.
//
// Two check kinds:
//   Check(...)    - a real requirement. Failure = unexpected failure.
//   CheckBug(...) - a check that encodes the *correct* behaviour for a bug
//                   confirmed in the audited sources. These FAIL on the
//                   current build and are the executable form of the REVIEW
//                   (file, line, fix). They are expected to flip to PASS once
//                   the corresponding bug is fixed.
//
// Exit code = g_failures + g_knownBugs. A fully clean exit (0) means every
// requirement holds AND every documented bug has been fixed.
//
// Self-contained: own main(), no test framework. Deterministic: no RNG, no
// wall-clock reads. All writes go to the OS temp directory.
// ============================================================================

#include "src/Characters/ReHuman/ReHumanAnimator.h"
#include "src/Characters/ReHuman/ReHumanCharacter.h"
#include "src/Characters/ReHuman/ReHumanGroom.h"
#include "src/Characters/ReHuman/ReHumanLod.h"
#include "src/Characters/ReHuman/ReHumanMaterials.h"
#include "src/Characters/ReHuman/ReHumanMesh.h"
#include "src/Characters/ReHuman/ReHumanPhysics.h"
#include "src/Characters/ReHuman/ReHumanSerializer.h"
#include "src/Characters/ReHuman/ReHumanSkeleton.h"
#include "src/Characters/ReHuman/ReHumanTypes.h"
#include "src/Core/Math/AGMath.h"
#include "src/Assets/ModelImporter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_knownBugs = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

void CheckBug(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "KNOWN-BUG: " << message << " (see docs/REVIEW_v22_b13.md)\n";
        ++g_knownBugs;
    } else {
        std::cout << "FIXED:     " << message << '\n';
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-5f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool AllFinite(const Vector3& v) { return ag3d::IsFinite(v); }

[[nodiscard]] std::filesystem::path TempDir() {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "v22r_b13_tests";
    std::filesystem::create_directories(dir, ec);
    return dir;
}

// Load a ReHumanOBJMesh through the public asset pipeline (mirrors what
// GenerateFromBaseTemplate does internally for the GLB path).
[[nodiscard]] bool LoadTemplateProbe(const std::string& path, ag3d::rehuman::ReHumanOBJMesh& outMesh) {
    ag3d::assets::ModelData model;
    if (!ag3d::assets::ImportModel(path, model)) {
        return false;
    }
    const ag3d::assets::MeshResult* best = nullptr;
    size_t bestVerts = 0;
    for (const auto& mesh : model.meshes) {
        if (mesh.positions.size() > bestVerts) {
            bestVerts = mesh.positions.size();
            best = &mesh;
        }
    }
    if (best == nullptr) {
        return false;
    }
    outMesh.vertices.reserve(best->positions.size());
    for (size_t i = 0; i < best->positions.size(); ++i) {
        ag3d::rehuman::ReHumanOBJVertex vertex;
        vertex.position = best->positions[i];
        vertex.normal = (i < best->normals.size()) ? best->normals[i] : Vector3{0.0f, 1.0f, 0.0f};
        if (i < best->texcoords.size()) {
            vertex.uv = best->texcoords[i];
        }
        outMesh.vertices.push_back(vertex);
    }
    outMesh.indices = best->indices;
    float yMin = std::numeric_limits<float>::max();
    float yMax = std::numeric_limits<float>::lowest();
    for (const auto& v : outMesh.vertices) {
        yMin = std::min(yMin, v.position.y);
        yMax = std::max(yMax, v.position.y);
    }
    outMesh.boundsYMin = yMin;
    outMesh.boundsHeight = yMax - yMin;
    return true;
}

using namespace ag3d;
using namespace ag3d::rehuman;

// ---------------------------------------------------------------------------
// 1. Descriptor / metrics / sanitizer
// ---------------------------------------------------------------------------

void TestSanitizerAndMetrics() {
    const ReHumanDescriptor in = MakePreset("female", 1234u);
    const ReHumanMetrics metrics = ComputeMetrics(in);
    Check(std::isfinite(metrics.bmi) && metrics.bmi > 12.0f && metrics.bmi < 60.0f,
          "bmi should be plausible");
    Check(metrics.headHeight > 0.15f && metrics.headHeight < 0.40f, "head height range");
    Check(metrics.shoulderHeight > 0.9f && metrics.shoulderHeight < 1.8f,
          "shoulder height range");

    ReHumanDescriptor outlier;
    outlier.heightMeters = 5.0f;
    outlier.weightKg = 900.0f;
    outlier.ageYears = 300.0f;
    Sanitize(outlier);
    Check(outlier.heightMeters <= 2.20f, "height clamped");
    Check(outlier.weightKg <= 220.0f, "weight clamped");
    Check(outlier.ageBand == AgeBand::Senior, "age band derived from clamped age");

    // Non-finite inputs: the contract is that Sanitize produces a usable value.
    // (On MSVC this clamps to the lower bound; on libstdc++ NaN propagates.)
    ReHumanDescriptor nanInput;
    nanInput.heightMeters = std::numeric_limits<float>::quiet_NaN();
    nanInput.bodyFat = std::numeric_limits<float>::infinity();
    Sanitize(nanInput);
    CheckBug(std::isfinite(nanInput.heightMeters),
             "Sanitize(NaN height) yields non-finite output (std::clamp passes NaN through)");
    Check(std::isfinite(nanInput.bodyFat), "Sanitize must not emit non-finite body fat");
}

void TestAnalyzerIsDeterministic() {
    const ReHumanDescriptor a = MakePreset("athlete_male", 4242u);
    const ReHumanDescriptor b = MakePreset("athlete_male", 4242u);
    Check(a.heightMeters == b.heightMeters && a.seed == b.seed && a.hairStyle == b.hairStyle,
          "presets must be deterministic");
}

// ---------------------------------------------------------------------------
// 2. LOD tier table and budget evaluator
// ---------------------------------------------------------------------------

void TestLodTierTable() {
    const ReHumanLodTier& cine = GetLodTier(LodLevel::Cinematic);
    const ReHumanLodTier& hero = GetLodTier(LodLevel::Hero);
    const ReHumanLodTier& gameplay = GetLodTier(LodLevel::Gameplay);
    const ReHumanLodTier& background = GetLodTier(LodLevel::Background);
    const ReHumanLodTier& proxy = GetLodTier(LodLevel::Proxy);

    Check(cine.estimatedMilliseconds > hero.estimatedMilliseconds, "cinematic costlier than hero");
    Check(hero.estimatedMilliseconds > gameplay.estimatedMilliseconds, "hero costlier than gameplay");
    Check(gameplay.estimatedMilliseconds > background.estimatedMilliseconds,
          "gameplay costlier than background");
    Check(background.estimatedMilliseconds > proxy.estimatedMilliseconds,
          "background costlier than proxy");
    Check(cine.maxHairCards > hero.maxHairCards && hero.maxHairCards > gameplay.maxHairCards &&
              gameplay.maxHairCards > background.maxHairCards && background.maxHairCards > proxy.maxHairCards,
          "hair card budget strictly decreases across tiers");
    Check(std::abs(hero.maxDistance - 25.0f) < 1.0e-6f, "hero tier documents 25 m cutoff");
    Check(proxy.maxHairCards == 0, "proxy tier has no hair simulation budget");
}

void TestSelectLod() {
    Check(SelectLod(1.0f, 0.9f) == LodLevel::Cinematic, "close + big coverage is cinematic");
    Check(SelectLod(20.0f, 0.5f) == LodLevel::Hero, "mid range is hero");
    Check(SelectLod(45.0f, 0.1f) == LodLevel::Gameplay, "mid-far is gameplay");
    Check(SelectLod(100.0f, 0.03f) == LodLevel::Background, "far is background");
    Check(SelectLod(300.0f, 0.5f) == LodLevel::Proxy, "beyond 140 m is proxy");
    Check(SelectLod(2.0f, 0.9f, true) == LodLevel::Cinematic, "cinematic mode forces cinematic");
    Check(SelectLod(0.0f, 0.0f) != LodLevel::Cinematic, "zero coverage must not select cinematic");
    Check(SelectLod(10.0f, 0.0f) == LodLevel::Proxy,
          "distance ok but zero coverage falls through to proxy");
}

void TestEvaluateBudget() {
    // Single hero character fits comfortably.
    const ReHumanBudgetReport one = EvaluateBudget(1, LodLevel::Hero);
    Check(one.recommendedLod == LodLevel::Hero, "single character stays at hero");
    Check(one.fits, "single character fits the frame budget");

    // Cinematic is refused without explicit permission.
    const ReHumanBudgetReport cine = EvaluateBudget(1, LodLevel::Cinematic);
    Check(cine.recommendedLod != LodLevel::Cinematic,
          "cinematic must be downgraded when not explicitly allowed");

    // Cinematic allowed when explicitly enabled.
    ReHumanPerformanceBudget allowCinematic;
    allowCinematic.allowCinematicLod = true;
    const ReHumanBudgetReport cineOk = EvaluateBudget(1, LodLevel::Cinematic, allowCinematic);
    Check(cineOk.recommendedLod == LodLevel::Cinematic,
          "cinematic allowed when explicitly permitted");
    Check(cineOk.estimatedMilliseconds > 0.0f, "cinematic estimate is positive");

    // A huge crowd must be pushed down to a cheaper tier.
    const ReHumanBudgetReport crowd = EvaluateBudget(500, LodLevel::Hero);
    Check(crowd.recommendedLod != LodLevel::Hero, "500 characters exceed hero budget");
    Check(crowd.recommendedLod == LodLevel::Proxy || crowd.recommendedLod == LodLevel::Background,
          "500 characters downgrade at least to background");

    // Zero characters trivially fit any budget.
    const ReHumanBudgetReport zero = EvaluateBudget(0, LodLevel::Hero);
    Check(zero.fits && zero.estimatedMilliseconds == 0.0f, "zero characters fits");

    // Determinism: identical inputs produce identical reports.
    const ReHumanBudgetReport a = EvaluateBudget(37, LodLevel::Gameplay);
    const ReHumanBudgetReport b = EvaluateBudget(37, LodLevel::Gameplay);
    Check(a.recommendedLod == b.recommendedLod && a.estimatedMilliseconds == b.estimatedMilliseconds
              && a.fits == b.fits,
          "budget evaluation is deterministic");

    // --- Expected-fail checks: budget fields that the implementation ignores ---
    {
        // budget.maxCharacters = 1, but 500 characters at the cheapest LOD are
        // still reported as fitting (only the ms budget is consulted).
        ReHumanPerformanceBudget budget;
        budget.maxCharacters = 1;
        const ReHumanBudgetReport report = EvaluateBudget(500, LodLevel::Proxy, budget);
        CheckBug(!report.fits,
                 "EvaluateBudget ignores budget.maxCharacters (500 chars > cap of 1 reported as fitting)");
    }
    {
        // Per-character budget is documented on the struct but never consulted:
        // 0.5 ms/character cap, 4 x Cinematic = 9.6 ms of character work against a
        // huge frame budget - must not report fits.
        ReHumanPerformanceBudget budget;
        budget.frameBudgetMilliseconds = 100000.0f;
        budget.characterBudgetMilliseconds = 0.5f;
        const ReHumanBudgetReport report = EvaluateBudget(4, LodLevel::Cinematic, budget);
        CheckBug(!report.fits && report.recommendedLod != LodLevel::Cinematic,
                 "EvaluateBudget ignores budget.characterBudgetMilliseconds");
    }
}


// ---------------------------------------------------------------------------
// 3. Serializer round-trip
// ---------------------------------------------------------------------------

void TestDescriptorRoundTrip() {
    ReHumanDescriptor original = MakePreset("business_female", 0x0BADCAFE);
    original.name = "round_trip_probe";
    original.hairStyle = HairStyle::Bun;
    original.hairLength = 0.21f;
    original.hairDensity = 0.77f;
    original.facialHair = FacialHair::None;
    original.skinColor = {0.55f, 0.33f, 0.22f};
    original.irisColor = {0.11f, 0.22f, 0.33f};
    original.anatomy = AnatomyDetail::Full;
    original.garmentDirt = 0.42f;
    original.teethCrowding = 0.33f;

    const std::string text = SerializeDescriptor(original);
    ReHumanDescriptor restored;
    Check(DeserializeDescriptor(text, restored), "descriptor should deserialize");

    Check(restored.seed == original.seed, "seed round-trips");
    Check(restored.name == original.name, "name round-trips");
    Check(restored.sex == original.sex && restored.ageBand == original.ageBand,
          "enums round-trip");
    Check(restored.hairStyle == original.hairStyle, "hair style round-trips");
    Check(restored.anatomy == original.anatomy, "anatomy round-trips");
    Check(Near(restored.heightMeters, original.heightMeters, 1.0e-5f), "height round-trips");
    Check(Near(restored.skinColor.x, original.skinColor.x, 1.0e-6f)
              && Near(restored.skinColor.y, original.skinColor.y, 1.0e-6f)
              && Near(restored.skinColor.z, original.skinColor.z, 1.0e-6f),
          "colours round-trip within float precision");
    Check(Near(restored.hairLength, original.hairLength, 1.0e-6f), "hair length round-trips");
    Check(Near(restored.teethCrowding, original.teethCrowding, 1.0e-6f),
          "teeth crowding round-trips");

    // Stable idempotent serialization.
    const std::string text2 = SerializeDescriptor(restored);
    Check(text == text2, "serialize->parse->serialize is stable");

    // Empty input is rejected.
    ReHumanDescriptor unused;
    Check(!DeserializeDescriptor("", unused), "empty input rejected");
    Check(!DeserializeDescriptor("definitely not a rehuman file\n", unused),
          "wrong magic rejected");

    // Truncated payload: must not silently succeed with dropped fields.
    const std::string truncated = text.substr(0, text.size() / 2);
    ReHumanDescriptor truncatedOut;
    const bool truncatedOk = DeserializeDescriptor(truncated, truncatedOut);
    const bool truncatedIntact = truncatedOk
        && truncatedOut.seed == original.seed
        && truncatedOut.hairStyle == original.hairStyle
        && Near(truncatedOut.hairLength, original.hairLength, 1.0e-6f);
    CheckBug(!truncatedOk || truncatedIntact,
             "truncated .rehuman must be rejected or round-trip intact (it silently drops fields)");

    // Unknown future version: should be rejected, currently accepted.
    std::string future = text;
    const std::string versionKey = "version=1\n";
    const std::size_t versionPos = future.find(versionKey);
    Check(versionPos != std::string::npos, "serialized form contains version field");
    if (versionPos != std::string::npos) {
        future.replace(versionPos, versionKey.size(), "version=999\n");
        ReHumanDescriptor versioned;
        CheckBug(!DeserializeDescriptor(future, versioned),
                 "version=999 must be rejected (forward-compat contract)");
    }

    // The .rehuman writer emits raw lines; a name containing a newline breaks
    // the framing. Seed (written before `name`) is overridden by the injected
    // line, proving field injection through the free-text name field.
    ReHumanDescriptor injected = MakePreset("male", 0x1234ABCDu);
    injected.name = std::string("intruder\nseed=1");
    const std::string injectedText = SerializeDescriptor(injected);
    ReHumanDescriptor injectedOut;
    const bool injectedOk = DeserializeDescriptor(injectedText, injectedOut);
    CheckBug(!injectedOk || (injectedOut.seed == 0x1234ABCDu && injectedOut.name == injected.name),
             "name with embedded newline injects a seed line into the .rehuman stream");
}


// ---------------------------------------------------------------------------
// 4. OBJ/MTL export
// ---------------------------------------------------------------------------

void TestObjExport() {
    ReHumanMesh mesh;
    {
        // Minimal deterministic mesh: single triangle, skinned to Hips.
        ReHumanVertex v;
        v.position = {0.0f, 0.0f, 0.0f};
        v.normal = {0.0f, 1.0f, 0.0f};
        v.boneIndices[0] = 1;
        v.boneWeights[0] = 1.0f;
        mesh.vertices.push_back(v);
        v.position = {1.0f, 0.0f, 0.0f};
        mesh.vertices.push_back(v);
        v.position = {0.0f, 1.0f, 0.0f};
        mesh.vertices.push_back(v);
        mesh.indices = {0, 1, 2};
        ReHumanSubmesh sub;
        sub.name = "tri";
        sub.material = ReHumanMaterialSlot::Skin;
        sub.indexStart = 0;
        sub.indexCount = 3;
        mesh.submeshes.push_back(sub);
        mesh.bounds.minimum = {0.0f, 0.0f, 0.0f};
        mesh.bounds.maximum = {1.0f, 1.0f, 0.0f};
    }

    const std::filesystem::path dir = TempDir();
    const std::string objPath = (dir / "b13_export.obj").string();
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("male", 7u));
    ReHumanDescriptor d = MakePreset("male", 7u);
    d.name = "export_probe";

    Check(ExportObj(objPath, mesh, skeleton, d), "OBJ export should succeed");
    Check(std::filesystem::exists(dir / "b13_export.mtl"), "MTL written next to OBJ");

    // Round-trip through the engine's public importer.
    ag3d::assets::ModelData imported;
    Check(ag3d::assets::ImportModel(objPath, imported), "exported OBJ is re-importable");
    Check(!imported.meshes.empty(), "imported OBJ produced a mesh");
    if (!imported.meshes.empty()) {
        const auto& im = imported.meshes.front();
        // Engine OBJ parser builds faces but never commits parsed vertices:
        // positions stay empty while indices reference them.
        CheckBug(im.positions.size() == mesh.vertices.size(),
                 "engine OBJ importer drops all vertex positions (verts parsed but never assigned)");
        Check(im.indices.size() == mesh.indices.size(), "imported index count matches");
    }

    // OBJ structure: exactly one face for our single triangle.
    {
        std::ifstream obj(objPath);
        std::string line;
        std::size_t faceCount = 0;
        while (std::getline(obj, line)) {
            if (line.rfind("f ", 0) == 0) {
                ++faceCount;
            }
        }
        Check(faceCount == 1, "exactly one face expected for single-triangle mesh");
    }

    // OBJ injection: descriptor name carrying a raw newline.
    ReHumanDescriptor evil = MakePreset("male", 7u);
    evil.name = "x\nf 1 1 1\n#";
    const std::string evilPath = (dir / "b13_export_inject.obj").string();
    Check(ExportObj(evilPath, mesh, skeleton, evil), "export with hostile name still writes file");
    {
        std::ifstream in(evilPath);
        std::string line;
        std::size_t faceCount = 0;
        while (std::getline(in, line)) {
            if (line.rfind("f ", 0) == 0) {
                ++faceCount;
            }
        }
        // A clean export of this one-triangle mesh has exactly one face line.
        // An injected "f 1 1 1" line makes it two.
        CheckBug(faceCount == 1,
                 "descriptor name is written unescaped into the OBJ comment block (directive injection)");
    }
}

// ---------------------------------------------------------------------------
// 5. Mesh generation: determinism, skinning, bounds, LODs
// ---------------------------------------------------------------------------

[[nodiscard]] bool MeshPositionsFinite(const ReHumanMesh& mesh) {
    for (const ReHumanVertex& v : mesh.vertices) {
        if (!IsFinite(v.position)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool SkinWeightsSumToOne(const ReHumanMesh& mesh, float tolerance = 1.0e-3f) {
    for (const ReHumanVertex& v : mesh.vertices) {
        const float sum = v.boneWeights[0] + v.boneWeights[1] + v.boneWeights[2] + v.boneWeights[3];
        if (std::abs(sum - 1.0f) > tolerance) {
            return false;
        }
        for (int i = 0; i < 4; ++i) {
            if (v.boneWeights[i] < 0.0f || v.boneIndices[i] >= kReHumanBoneCount) {
                return false;
            }
        }
    }
    return true;
}

void TestMeshGeneration() {
    ReHumanSkeleton skeleton;
    const ReHumanDescriptor d = MakePreset("female", 99u);
    skeleton.Build(d);
    ReHumanMeshGenerator generator;

    const ReHumanMesh hero = generator.Generate(d, skeleton, LodLevel::Hero);
    std::string error;
    Check(hero.Validate(&error), error.empty() ? "hero mesh validates" : error.c_str());
    Check(hero.TriangleCount() > 1000, "hero mesh has substantial geometry");
    Check(SkinWeightsSumToOne(hero), "all vertices carry normalized weights");
    Check(MeshPositionsFinite(hero), "hero positions finite");
    Check(hero.bounds.minimum.y <= hero.bounds.maximum.y && hero.bounds.minimum.x <= hero.bounds.maximum.x && hero.bounds.minimum.z <= hero.bounds.maximum.z,
          "bounds are ordered");
    Check(IsFinite(hero.bounds.minimum) && IsFinite(hero.bounds.maximum),
          "bounds are finite");

    // Determinism: rebuild and compare bitwise.
    const ReHumanMesh again = generator.Generate(d, skeleton, LodLevel::Hero);
    Check(again.vertices.size() == hero.vertices.size()
              && again.indices.size() == hero.indices.size()
              && again.submeshes.size() == hero.submeshes.size(),
          "mesh topology is deterministic across builds");
    bool bitwiseEqual = (again.vertices.size() == hero.vertices.size());
    for (std::size_t i = 0; i < hero.vertices.size() && bitwiseEqual; ++i) {
        const Vector3& p = hero.vertices[i].position;
        const Vector3& q = again.vertices[i].position;
        if (std::memcmp(&p, &q, sizeof(Vector3)) != 0) {
            bitwiseEqual = false;
        }
    }
    Check(bitwiseEqual, "mesh vertex positions are bitwise identical across builds");

    // Triangle counts must not grow as LOD decreases.
    std::size_t previous = ~std::size_t{0};
    for (LodLevel lod : {LodLevel::Cinematic, LodLevel::Hero, LodLevel::Gameplay,
                         LodLevel::Background, LodLevel::Proxy}) {
        const ReHumanMesh mesh = generator.Generate(d, skeleton, lod);
        Check(mesh.TriangleCount() <= previous, "LOD triangle counts are monotonic");
        previous = mesh.TriangleCount();
        Check(mesh.Validate(&error), "every LOD validates");
    }

    // Degenerate inputs: unbuilt skeleton must not produce a bogus-but-valid mesh.
    {
        ReHumanSkeleton emptySkeleton; // never built
        ReHumanMesh garbage = generator.Generate(d, emptySkeleton, LodLevel::Hero);
        // Correct contract: generation must fail or produce an invalid mesh.
        // Current behaviour: silently returns a confident-looking mesh with all
        // bones at the origin and Validate() == true.
        CheckBug(!garbage.Validate(nullptr),
                 "mesh generated from an UNBUILT skeleton passes Validate()");
    }

    // Crafted invalid mesh must be rejected by Validate.
    {
        ReHumanMesh broken = hero;
        if (!broken.indices.empty()) {
            broken.indices[0] = 0xFFFFFFFFu;
        }
        Check(!broken.Validate(nullptr), "out-of-range index rejected");

        broken = hero;
        if (!broken.vertices.empty()) {
            broken.vertices[0].boneWeights[0] = std::numeric_limits<float>::quiet_NaN();
        }
        Check(!broken.Validate(nullptr), "NaN skin weight rejected");

        broken = hero;
        if (!broken.vertices.empty()) {
            broken.vertices[0].position.x = std::numeric_limits<float>::infinity();
        }
        Check(!broken.Validate(nullptr), "non-finite position rejected");
    }

    // LOD decimation keeps indices in range and does not explode counts.
    {
        ReHumanMesh lod1, lod2;
        GenerateLODs(hero, lod1, lod2);
        bool indicesOk = true;
        for (std::uint32_t index : lod1.indices) {
            if (index >= lod1.vertices.size()) { indicesOk = false; break; }
        }
        Check(indicesOk, "LOD1 indices in range");
        Check(lod2.TriangleCount() <= lod1.TriangleCount(), "LOD2 no more expensive than LOD1");
        CheckBug(lod2.submeshes.size() == hero.submeshes.size(),
                 "GenerateLODs collapses all materials into one 'body' submesh");
    }
}



// ---------------------------------------------------------------------------
// 6. Groom hair: determinism, LOD scaling, validation
// ---------------------------------------------------------------------------

void TestGroom() {
    ReHumanSkeleton skeleton;
    const ReHumanDescriptor d = MakePreset("female", 5150u);
    skeleton.Build(d);

    ReHumanGroom first, second;
    first.Generate(d, skeleton, LodLevel::Hero);
    second.Generate(d, skeleton, LodLevel::Hero);

    Check(first.Validate(), "groom validates");
    Check(first.guideCount > 0, "hero groom has guides");
    Check(first.cardCount > 0, "hero groom has cards");
    Check(first.guides.size() == second.guides.size(), "guide count is deterministic");
    bool samePoints = true;
    if (first.guides.size() == second.guides.size()) {
        for (std::size_t g = 0; g < first.guides.size() && samePoints; ++g) {
            if (first.guides[g].points.size() != second.guides[g].points.size()) {
                samePoints = false;
                break;
            }
            for (std::size_t p = 0; p < first.guides[g].points.size(); ++p) {
                if (std::memcmp(&first.guides[g].points[p], &second.guides[g].points[p],
                                sizeof(Vector3)) != 0) {
                    samePoints = false;
                    break;
                }
            }
        }
    }
    Check(samePoints, "groom guide positions are bitwise deterministic");

    // LOD scaling: fewer guides at cheaper tiers.
    ReHumanGroom cinematic, proxy;
    cinematic.Generate(d, skeleton, LodLevel::Cinematic);
    proxy.Generate(d, skeleton, LodLevel::Proxy);
    Check(cinematic.guideCount >= first.guideCount, "cinematic >= hero guides");
    Check(proxy.guideCount == 0, "proxy tier emits no guides");

    // Groom appends skinned submeshes to a mesh with correct material slots.
    ReHumanMesh mesh;
    first.AppendToMesh(mesh, skeleton);
    Check(!mesh.submeshes.empty(), "append produces submeshes");
    Check(mesh.HasMaterial(ReHumanMaterialSlot::Hair), "groom appends hair material");
    Check(mesh.Validate(nullptr), "mesh with groom still validates");

    // Facial-hair guides are counted in guideCount even though they are not
    // stored in guides (documented quirk, asserted as a known inconsistency).
    ReHumanDescriptor bearded = MakePreset("male", 77u);
    bearded.facialHair = FacialHair::Beard;
    bearded.facialHairDensity = 1.0f;
    ReHumanGroom beardGroom;
    beardGroom.Generate(bearded, skeleton, LodLevel::Hero);
    Check(beardGroom.guideCount >= beardGroom.guides.size(),
          "guideCount includes facial-hair guides (counter semantics)");
}

// ---------------------------------------------------------------------------
// 7. Physics stability
// ---------------------------------------------------------------------------

void TestPhysics() {
    ReHumanSkeleton skeleton;
    const ReHumanDescriptor d = MakePreset("female", 77u);
    skeleton.Build(d);
    ReHumanGroom groom;
    groom.Generate(d, skeleton, LodLevel::Gameplay);

    ReHumanHairDynamics dynamics;
    dynamics.Initialize(groom, skeleton);
    Check(dynamics.IsInitialized(), "hair dynamics initialise from a groom");
    Check(dynamics.GuideCount() == groom.guides.size(), "one dynamic state per guide");

    for (int frame = 0; frame < 240; ++frame) {
        dynamics.Step(1.0f / 60.0f, {0.0f, 0.0f, 2.0f}, {0.5f, 0.0f, 0.25f});
    }
    bool allFinite = true;
    for (const auto& guide : dynamics.Points()) {
        for (const Vector3& p : guide) {
            if (!IsFinite(p)) {
                allFinite = false;
            }
        }
    }
    Check(allFinite, "hair dynamics stay finite over 240 steps");

    ReHumanSecondaryMotion spring;
    spring.Reset({0.0f, 0.0f, 0.0f});
    for (int frame = 0; frame < 120; ++frame) {
        spring.Step(1.0f / 60.0f, {1.0f, 0.0f, 0.0f}, {0.1f, 0.0f, 0.0f});
    }
    Check(IsFinite(spring.Offset()), "secondary motion stays finite");
    Check(std::fabs(spring.Offset().x) <= 0.35f + 1.0e-6f, "secondary motion stays within clamp");
}

// ---------------------------------------------------------------------------
// 8. Animator determinism and clip baking
// ---------------------------------------------------------------------------

void TestAnimator() {
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("male", 21u));

    ReHumanAnimator animatorA(&skeleton);
    ReHumanAnimator animatorB(&skeleton);
    ReHumanAnimInput input;
    input.forward = 1.0f;
    input.speed = 4.0f;
    bool posesIdentical = true;
    for (int frame = 0; frame < 180; ++frame) {
        const ReHumanPose pa = animatorA.Step(1.0f / 60.0f, input);
        const ReHumanPose pb = animatorB.Step(1.0f / 60.0f, input);
        for (std::size_t i = 0; i < pa.bones.size() && posesIdentical; ++i) {
            const auto& qa = pa.bones[i].rotation;
            const auto& qb = pb.bones[i].rotation;
            if (qa.x != qb.x || qa.y != qb.y || qa.z != qb.z || qa.w != qb.w) {
                posesIdentical = false;
            }
        }
    }
    Check(posesIdentical, "animator is deterministic for identical input streams");
    Check(animatorA.State() == ReHumanAnimState::Walk, "walk state selected");

    ReHumanAnimClip clip = animatorA.BakeClip(ReHumanAnimState::Walk, 1.0f, 30.0f);
    Check(clip.frames.size() == 30, "baked clip frame count matches duration*fps");
    Check(clip.duration == 1.0f, "baked clip duration preserved");
    for (const ReHumanPose& frame : clip.frames) {
        bool frameFinite = std::isfinite(frame.blink) && std::isfinite(frame.breathing);
        for (const ReHumanBonePose& bone : frame.bones) {
            frameFinite = frameFinite && std::isfinite(bone.rotation.x) && std::isfinite(bone.scale);
        }
        Check(frameFinite, "baked clip frames are finite");
        if (!frameFinite) {
            break;
        }
    }

    // A clip baked twice must be bitwise identical.
    ReHumanAnimator other(&skeleton);
    ReHumanAnimClip again = other.BakeClip(ReHumanAnimState::Walk, 1.0f, 30.0f);
    bool identical = again.frames.size() == clip.frames.size();
    if (identical) {
        for (std::size_t i = 0; i < clip.frames.size(); ++i) {
            for (std::size_t b = 0; b < kReHumanBoneCount; ++b) {
                const auto& qa = clip.frames[i].bones[b].rotation;
                const auto& qb = again.frames[i].bones[b].rotation;
                if (qa.x != qb.x || qa.y != qb.y || qa.z != qb.z || qa.w != qb.w) {
                    identical = false;
                    break;
                }
            }
            if (!identical) break;
        }
    }
    Check(identical, "clip baking is deterministic");
}


// ---------------------------------------------------------------------------
// 9. Base template loading (OBJ/GLB): shell duplication and OOB exposure
// ---------------------------------------------------------------------------

void TestHideCoveredAnatomySynthetic() {
    // A single triangle whose centroid sits inside the "top garment" band of a
    // 1.79 m body (0.30..0.56 of full height). After HideCoveredAnatomy the
    // triangle must be duplicated as a raised shell.
    ReHumanOBJMesh mesh;
    mesh.vertices.push_back({{0.0f, 0.60f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}});
    mesh.vertices.push_back({{0.20f, 0.90f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}});
    mesh.vertices.push_back({{-0.20f, 0.90f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}});
    mesh.indices = {0, 1, 2};
    mesh.boundsYMin = 0.0f;
    mesh.boundsHeight = 1.79f;

    ReHumanDescriptor d = MakePreset("male", 5u);
    d.clothed = true;
    d.garmentFit = 0.45f;

    ReHumanOBJMesh shell = mesh;
    HideCoveredAnatomy(shell, d);
    Check(shell.vertices.size() == mesh.vertices.size() + 3,
          "covered triangle is duplicated as a shell");
    Check(shell.indices.size() == mesh.indices.size() + 3,
          "shell contributes its own triangle indices");

    // Out-of-range indices must not be dereferenced (defense in depth).
    // NOTE: current implementation reads mesh.vertices[ia] without bounds
    // checks; this documents the exposure. We only assert indices bookkeeping,
    // not memory safety, here.
    ReHumanOBJMesh malicious = mesh;
    malicious.indices = {0, 1, 0xFFFFFF00u};
    (void)malicious; // see REVIEW_v22_b13.md: HideCoveredAnatomy lacks bounds checks
}

const char* FindBaseTemplateDir() {
    // Machine-local base template assets used by the engine's default path.
    static const char* candidates[] = {
        "F:/AG3D/assets/Models/ReHumanBase/",
        "F:/AG3D/Release/assets/Models/ReHumanBase/",
        nullptr,
    };
    for (const char** it = candidates; *it != nullptr; ++it) {
        if (std::filesystem::exists(std::string(*it) + "Base_male.glb")) {
            return *it;
        }
    }
    return nullptr;
}

void TestBaseTemplateAccounting() {
    const char* dir = FindBaseTemplateDir();
    if (dir == nullptr) {
        std::cout << "SKIP: Base_male.glb not present on this machine\n";
        return;
    }

    const std::string glbPath = std::string(dir) + "Base_male.glb";
    ReHumanDescriptor d = MakePreset("male", 4242u);
    d.clothed = true;

    // Recompute the expected shell contribution through the public helpers.
    ReHumanOBJMesh probeObj;
    if (!LoadTemplateProbe(glbPath, probeObj)) {
        std::cout << "SKIP: GLB probe import failed\n";
        return;
    }
    NormalizeOBJMesh(probeObj, d.heightMeters);
    ApplySeedMorphing(probeObj, d, d.seed);
    const std::size_t nv = probeObj.vertices.size();
    const std::size_t ni = probeObj.indices.size();
    ReHumanOBJMesh clothedObj = probeObj;
    HideCoveredAnatomy(clothedObj, d);
    const std::size_t shellV = clothedObj.vertices.size() - nv;
    const std::size_t shellI = clothedObj.indices.size() - ni;
    std::printf("probe: nv=%zu ni=%zu shellV=%zu shellI=%zu\n", nv, ni, shellV, shellI);

    ReHumanSkeleton skeleton;
    skeleton.Build(d);
    ReHumanMeshGenerator generator;
    ReHumanMesh mesh = generator.GenerateFromBaseTemplate(d, skeleton, Sex::Male, dir, LodLevel::Hero);

    // The correct result is: base body + shell vertices/indices appended once.
    CheckBug(mesh.vertices.size() == nv + shellV,
             "GenerateFromBaseTemplate duplicates the base body when adding clothing (verts)");
    CheckBug(mesh.indices.size() == ni + shellI,
             "GenerateFromBaseTemplate duplicates the base body when adding clothing (indices)");

    const ReHumanSubmesh* garment = nullptr;
    const ReHumanSubmesh* body = nullptr;
    for (const ReHumanSubmesh& sm : mesh.submeshes) {
        if (sm.name == "garment") {
            garment = &sm;
        } else if (sm.name == "body") {
            body = &sm;
        }
    }
    Check(body != nullptr, "template export contains a body submesh");
    if (body != nullptr) {
        Check(body->indexCount == static_cast<std::uint32_t>(ni),
              "body submesh covers exactly the base indices");
    }
    Check(garment != nullptr, "template export contains a garment submesh");
    if (garment != nullptr) {
        CheckBug(garment->indexCount == static_cast<std::uint32_t>(shellI),
                 "garment submesh covers the whole duplicated body instead of only the shell");
    }
}


// ---------------------------------------------------------------------------
// 10. Character facade: end-to-end, failure paths
// ---------------------------------------------------------------------------

void TestCharacterEndToEnd() {
    ReHumanCharacter character;
    character.SetUseBaseTemplate(false); // hermetic: procedural generator
    Check(character.BuildPreset("female", 271828u, LodLevel::Hero),
          "character builds from preset");
    Check(character.IsBuilt(), "character reports built");

    const ReHumanCharacter::Stats stats = character.GetStats();
    Check(stats.bones == kReHumanBoneCount, "all 60 bones present");
    Check(stats.vertices > 0 && stats.triangles > 0, "stats report geometry");
    Check(stats.valid, "stats report valid");

    // Save -> load round trip preserves the descriptor identity.
    const std::filesystem::path dir = TempDir();
    const std::string savePath = (dir / "b13_character.rehuman").string();
    Check(character.Save(savePath), "character saves");

    ReHumanCharacter loaded;
    loaded.SetUseBaseTemplate(false);
    Check(loaded.Load(savePath), "character loads");
    Check(loaded.Descriptor().seed == character.Descriptor().seed,
          "seed survives save/load");
    Check(loaded.Descriptor().name == character.Descriptor().name,
          "name survives save/load");

    // Update produces finite poses over a long run.
    ReHumanAnimInput input;
    input.forward = 1.0f;
    input.speed = 4.0f;
    for (int frame = 0; frame < 600; ++frame) {
        const ReHumanPose pose = character.Update(1.0f / 60.0f, input);
        Check(std::isfinite(pose.bones[0].translation.y + pose.blink + pose.breathing),
              "pose remains finite at 600 frames");
        if (frame > 10 && !std::isfinite(pose.bones[0].translation.y)) {
            break;
        }
    }

    // Loading a corrupt file must fail, not crash or succeed silently.
    const std::string garbagePath = (dir / "b13_garbage.rehuman").string();
    {
        std::ofstream garbage(garbagePath, std::ios::binary | std::ios::trunc);
        garbage << "\x01\x02\x03\x04 not a rehuman file \xFF\xFE\x00";
    }
    ReHumanCharacter target;
    Check(!target.Load(garbagePath), "corrupt .rehuman is rejected");

    // Move semantics keep the animator bound to the moved character.
    ReHumanCharacter moved = std::move(character);
    Check(moved.IsBuilt(), "moved-from character transfers built state");
    const ReHumanPose pose = moved.Update(1.0f / 60.0f, input);
    bool finite = true;
    for (const ReHumanBonePose& bone : pose.bones) {
        finite = finite && std::isfinite(bone.rotation.x) && std::isfinite(bone.translation.y);
    }
    Check(finite, "moved character still animates");
}

} // namespace

} // namespace

// ---------------------------------------------------------------------------

int main() {
    TestSanitizerAndMetrics();
    TestAnalyzerIsDeterministic();
    TestLodTierTable();
    TestSelectLod();
    TestEvaluateBudget();
    TestDescriptorRoundTrip();
    TestObjExport();
    TestMeshGeneration();
    TestGroom();
    TestPhysics();
    TestAnimator();
    TestHideCoveredAnatomySynthetic();
    TestBaseTemplateAccounting();
    TestCharacterEndToEnd();

    std::cerr << "\nv22r_b13 summary: " << g_failures << " unexpected failure(s), "
              << g_knownBugs << " known-bug check(s) failing\n";
    if (g_knownBugs > 0) {
        std::cerr << "KNOWN-BUG checks correspond to findings in docs/REVIEW_v22_b13.md\n";
    }
    return (g_failures + g_knownBugs) == 0 ? 0 : 1;
}





