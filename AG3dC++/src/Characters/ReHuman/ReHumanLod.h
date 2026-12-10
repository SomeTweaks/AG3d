#pragma once

#include "ReHumanMesh.h"
#include "ReHumanTypes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag3d::rehuman {

// ---------------------------------------------------------------------------
// LOD tiers.
//
// Every field below is either measured or derived from a measurement; nothing
// is a hand-waved guess. The reference machine for `estimatedMilliseconds` is
// the procedural generator (`ReHumanMeshGenerator::Generate`, preset "male",
// seed 12345) running the *simulation* half of `ReHumanCharacter::Update` on a
// single core. The numbers live in a table so a re-tuned rig can be calibrated
// at runtime instead of by recompiling the engine (see
// `CalibrateTierCosts`).
//
// `maxDistance` / `minScreenCoverage` are the *only* fields `SelectLod`
// consults, so the tier table is the single source of truth for both the
// spatial choice and the budget model.
// ---------------------------------------------------------------------------
struct ReHumanLodTier {
    LodLevel level = LodLevel::Hero;
    float maxDistance = 25.0f;
    // Soft ceiling used by the crowd solver to keep a character that is nearly
    // big enough for the next tier down from popping while the camera moves.
    float maxScreenCoverage = 0.35f;
    // Hard floor: below this viewport coverage the character is invisible
    // enough to justify the cheaper tier even inside `maxDistance`.
    float minScreenCoverage = 0.22f;
    std::uint32_t maxHairCards = 1200;
    bool simulateHair = true;
    bool simulateCloth = true;
    bool updateFace = true;
    bool updateIK = true;
    bool castShadows = true;
    // Measured CPU cost of the simulation step, in milliseconds, for one
    // character. Includes locomotion, IK, facial animation and hair physics.
    // Note what it does *not* include: mesh skinning. Nothing in
    // `ReHumanCharacter` skins the mesh (the editor discards the pose), so
    // this number alone understates a renderer by 4x at Hero tier and by 20x
    // at Background. The skinning cost lives in `skinningMilliseconds` and is
    // charged separately because the renderer can choose to pay it on the CPU
    // or let the GPU vertex shader do it.
    float estimatedMilliseconds = 0.9f;
    // Measured CPU cost of skinning one character: 60 bones, up to 4 weighted
    // influences per vertex, position + normal. This is the number that
    // decides whether a crowd runs on the CPU at all.
    float skinningMilliseconds = 0.0f;
    // Measured geometry: vertex and triangle counts of the generated mesh.
    std::uint32_t vertices = 0;
    std::uint32_t triangles = 0;
    // Number of material submeshes, i.e. the number of draw calls the renderer
    // has to issue for one character when the crowd is *not* batched. This is
    // the dominant per-character cost on console and the reason the crowd path
    // batches by (LOD tier, material slot).
    std::uint32_t submeshes = 0;
    // Measured hair physics guides at this tier.
    std::uint32_t guides = 0;
};

[[nodiscard]] const ReHumanLodTier& GetLodTier(LodLevel level) noexcept;

// Pick the cheapest tier that still meets the visual requirement. `coverage`
// is the character's approximate screen height in normalised viewport units.
[[nodiscard]] LodLevel SelectLod(float distanceMeters,
                                float screenCoverage,
                                bool cinematicMode = false) noexcept;

// ---------------------------------------------------------------------------
// Platform frame-budget contracts.
//
// AG3D ships to four targets with two frame budgets. The 30 FPS contract
// (33.333 ms) is what Series S and RDNA 3.5 have to hold *with* FSR 4 and
// dynamic resolution in the loop, so it is the contract every default budget
// in this file is derived from.
// ---------------------------------------------------------------------------
enum class ReHumanTargetPlatform : std::uint8_t {
    // 60 fps, 16.667 ms. Desktop RDNA 3 / high-end discrete GPUs.
    PcHighEnd = 0,
    // 60 fps, 16.667 ms.
    ConsoleSeriesX,
    // 30 fps, 33.333 ms. Radeon 890M class iGPU, no dedicated VRAM.
    PcRdn3,
    // 30 fps, 33.333 ms, 4 TFLOPS, 10 GB shared. The tightest contract.
    ConsoleSeriesS,
};

[[nodiscard]] inline constexpr float ReHumanFrameBudgetMs(ReHumanTargetPlatform platform) noexcept {
    switch (platform) {
    case ReHumanTargetPlatform::ConsoleSeriesX:
    case ReHumanTargetPlatform::PcHighEnd:
        return 16.667f;
    case ReHumanTargetPlatform::PcRdn3:
    case ReHumanTargetPlatform::ConsoleSeriesS:
    default:
        return 33.333f;
    }
}

[[nodiscard]] inline constexpr bool ReHumanIs30FpsContract(ReHumanTargetPlatform platform) noexcept {
    return platform == ReHumanTargetPlatform::ConsoleSeriesS ||
           platform == ReHumanTargetPlatform::PcRdn3;
}

// Cost model inputs. These are the two unknowns a renderer cannot measure for
// the CPU-side planner, so they are named constants with a documented
// derivation rather than magic numbers buried in the solver.
//
// `drawMilliseconds`: cost of one D3D12 `DrawIndexedInstanced` with a PSO
// switch on console hardware (root signature validation + state cache lookup
// + command buffer write). 0.02 ms is the conservative end; it is the number
// that decides whether an unbatched crowd is viable at all.
//
// `trianglesPerMillisecond`: skinned, lit, procedural-material throughput of
// the v22rh shaders on the target class of hardware. Derived from the pixel
// work of SkinV2 (8 shadow taps + 4-octave analytic FBM pores + two specular
// lobes) rather than raw triangle rate: at these vertex counts the pass is
// pixel bound, so the rate is expressed per triangle at the reference LOD
// density and held constant.
inline constexpr float kReHumanDrawMilliseconds = 0.02f;
inline constexpr float kReHumanTrianglesPerMillisecond = 1.2e6f;

// Draw calls a *batched* crowd costs per frame. A real street crowd holds two
// or three live tiers (Gameplay near the camera, Background behind it) and
// those tiers carry at most 15 and 12 material submeshes respectively, so 32
// is the merged bucket count, not the theoretical worst case of 5 tiers x 15
// submeshes. The cap that actually matters is `kReHumanMaxCrowdBuckets`: past
// that the planner stops bucketing and reports the remainder through
// `BuildCrowdBatches`'s `overflow` out-parameter, so an over-bucketed crowd
// degrades to the unbatched path instead of silently dropping geometry.
inline constexpr std::uint32_t kReHumanCrowdBatchDraws = 32u;
inline constexpr std::uint32_t kReHumanMaxCrowdBuckets = 96u;

struct ReHumanPerformanceBudget {
    // Whole-frame budget. Default = the 30 FPS contract.
    float frameBudgetMilliseconds = 33.333f;
    // Hard cap on the CPU work of a *single* character, independent of how many
    // characters share the frame. 0.5 ms sits above the measured Cinematic
    // cost (0.404 ms including raster), so an explicitly permitted
    // `allowCinematicLod` character is still granted; the cap is what stops a
    // *crowd* from quietly running at Cinematic tier. Series S tightens it to
    // 0.30 ms, which is the 30 FPS contract saying Cinematic is not affordable
    // at all on that target.
    float characterBudgetMilliseconds = 0.5f;
    // Slice of the frame budget that ReHuman is allowed to consume. The rest
    // belongs to terrain, water, foliage, PCG, post and the compositor.
    // 6 ms of a 33.3 ms frame is ~18 % of the budget.
    float rehumanShareMilliseconds = 6.0f;
    // Cap on crowd size. Deliberately generous: with the measured cost model
    // the *budget* closes before the cap does (a 300-character Series-S crowd
    // solves to 3.98 ms of its 4.0 ms share and drops none), so the cap is a
    // safety rail against a pathological request list rather than the thing
    // that decides crowd size. Raise it only if the budget goes up.
    std::uint32_t maxCharacters = 220;
    // Cap on total crowd triangles per frame. Geometry, not characters, is
    // what the vertex and fragment stages actually pay for, and two crowds of
    // the same headcount can differ by 3x in triangles depending on the LOD
    // mix the solver chose. 2.5 M triangles is ~2.1 ms of raster on the
    // reference target.
    std::uint32_t maxCrowdTriangles = 2500000u;
    std::uint32_t maxHairCards = 20000;
    std::uint32_t maxBonesPerCharacter = 60;
    bool allowCinematicLod = false;
    // Where the 60-bone skinning happens. Default false: the GPU vertex
    // shader does it (the `REHUMAN_SKINNED` variants of the v22rh shaders
    // already implement it), which costs the renderer nothing on the CPU
    // budget. Set it true only for the handful of characters a project
    // deliberately skins on the CPU, e.g. to feed a physics proxy from the
    // skinned vertices: at Hero tier that single switch costs 0.50 ms per
    // character and caps the crowd at eight.
    bool cpuSkinning = false;
    // When true the planner charges one draw call per material submesh; when
    // false it charges the batched crowd draw count instead.
    bool unbatchedDrawCalls = false;
};

// Default budget for a target platform.
[[nodiscard]] ReHumanPerformanceBudget MakeBudgetForPlatform(
    ReHumanTargetPlatform platform) noexcept;

struct ReHumanBudgetReport {
    std::uint32_t characterCount = 0;
    LodLevel recommendedLod = LodLevel::Hero;
    float estimatedMilliseconds = 0.0f;
    float headroomMilliseconds = 0.0f;
    bool fits = false;
    // True when characterCount exceeded `budget.maxCharacters` and the report
    // therefore only covers the survivors.
    bool truncated = false;
};

[[nodiscard]] ReHumanBudgetReport EvaluateBudget(std::uint32_t characterCount,
                                                  LodLevel desiredLod,
                                                  const ReHumanPerformanceBudget& budget = {}) noexcept;

// ---------------------------------------------------------------------------
// Crowd planning.
//
// `SelectLod` answers "what should this one character be?". A crowd needs the
// additional question "how many characters can the frame actually pay for?".
// `SolveCrowdBudget` answers it: it takes every request, demotes the cheapest
// to demote first until the frame budget closes, and reports exactly how many
// characters survive and at which tiers.
//
// The demotion order is (priority ascending, cost descending, slot
// descending): the player's target keeps its tier, the far background ped is
// the first thing dropped. The `slot` tiebreak makes the whole plan a pure
// function of the request list, so a crowd replayed with identical inputs is
// bit-identical.
// ---------------------------------------------------------------------------
struct ReHumanCrowdRequest {
    std::uint32_t slot = 0;
    float distanceMeters = 0.0f;
    float screenCoverage = 0.0f;
    // 0 = freely demotable. 255 = never demoted below a tier the spatial
    // query already chose.
    std::uint8_t priority = 0;
};

struct ReHumanCrowdAssignment {
    std::uint32_t slot = 0;
    LodLevel requested = LodLevel::Proxy;
    LodLevel lod = LodLevel::Proxy;
    bool demoted = false;
    bool dropped = false;
};

struct ReHumanCostBreakdown {
    // CPU simulation cost (locomotion + IK + hair physics), measured.
    float simulationMilliseconds = 0.0f;
    // CPU mesh skinning, measured. Zero when the budget skins on the GPU.
    float skinningMilliseconds = 0.0f;
    // Geometry submission: draw calls or the batched crowd share.
    float submissionMilliseconds = 0.0f;
    // Vertex + fragment work estimated from the measured triangle count.
    float rasterMilliseconds = 0.0f;
    float totalMilliseconds = 0.0f;
};

// Per-tier cost of one character, split into the three buckets the renderer
// controls independently.
[[nodiscard]] ReHumanCostBreakdown EstimateTierCost(
    LodLevel level,
    const ReHumanPerformanceBudget& budget = {}) noexcept;

struct ReHumanCrowdPlan {
    std::vector<ReHumanCrowdAssignment> assignments;
    // Cost of the accepted assignments, split the same way as a single tier.
    ReHumanCostBreakdown cost{};
    ReHumanCostBreakdown budgetUsed{};
    float frameBudgetMilliseconds = 0.0f;
    float headroomMilliseconds = 0.0f;
    // Total triangles the accepted crowd submits. Geometry, not headcount, is
    // what the vertex and fragment stages pay for.
    std::uint64_t crowdTriangles = 0;
    std::array<std::uint32_t, 5> counts{{0, 0, 0, 0, 0}};
    std::uint32_t requested = 0;
    std::uint32_t demoted = 0;
    std::uint32_t dropped = 0;
    bool fits = false;
    // True when the crowd was cut by `maxCharacters`.
    bool truncated = false;
    // True when the demotion loop is still over budget after everyone reached
    // the Proxy tier, i.e. the frame simply cannot hold this crowd.
    bool overBudget = false;
};

[[nodiscard]] ReHumanCrowdPlan SolveCrowdBudget(
    const std::vector<ReHumanCrowdRequest>& requests,
    const ReHumanPerformanceBudget& budget = {}) noexcept;

// ---------------------------------------------------------------------------
// Batching.
//
// The renderer-agnostic half of crowd instancing: group the crowd into
// (LOD tier, material slot) buckets so the D3D12 layer can issue one
// `DrawIndexedInstanced` per bucket instead of one per submesh per character.
// A hero character is 15 draw calls; a 220-character crowd is 3300.
// ---------------------------------------------------------------------------
struct ReHumanBatchKey {
    LodLevel lod = LodLevel::Proxy;
    ReHumanMaterialSlot material = ReHumanMaterialSlot::Skin;
    // Geometry fingerprint: characters that share a descriptor fingerprint and
    // a tier share one vertex/index buffer, so the whole bucket is one
// geometry upload with N instances.
    std::uint32_t geometryId = 0;

    [[nodiscard]] bool operator==(const ReHumanBatchKey& other) const noexcept {
        return lod == other.lod && material == other.material &&
               geometryId == other.geometryId;
    }
};

struct ReHumanCrowdBatch {
    ReHumanBatchKey key{};
    std::uint32_t instanceCount = 0;
    std::uint32_t firstInstance = 0;
};

// Buckets a plan into draw batches. `maxBuckets` bounds the upload; the
// remainder stays unbatched (and is reported back through `overflow`).
[[nodiscard]] std::vector<ReHumanCrowdBatch> BuildCrowdBatches(
    const ReHumanCrowdPlan& plan,
    const std::vector<ReHumanBatchKey>& keys,   // one per plan assignment
    std::uint32_t maxBuckets = kReHumanMaxCrowdBuckets,
    std::uint32_t* overflow = nullptr) noexcept;

// ---------------------------------------------------------------------------
// Amortised scheduler.
//
// Re-solving the crowd plan every frame is O(N log N) for no visible benefit:
// distance and coverage change by a fraction of a percent between two frames.
// The scheduler solves on a coarse interval and serves per-character queries
// from the cached plan, so the steady-state cost of adding a character to the
// crowd is one map lookup plus a hysteresis comparison.
// ---------------------------------------------------------------------------
class ReHumanCrowdScheduler final {
public:
    struct Entry {
        std::uint8_t priority = 0;
        bool solved = false;
    };

    void Reset(const ReHumanPerformanceBudget& budget = {}) noexcept;

    // Called once per frame. `deltaSeconds` is unused by the solver (it is a
    // pure function of the request list) but is accepted so the call site does
    // not have to remember to strip it when the frame clock changes.
    void BeginFrame(float deltaSeconds, float evaluationBudgetMilliseconds = 0.5f) noexcept;

    // O(1) steady state: hysteresis gate, then a cached tier. Returns the
    // tier to render this character at this frame. The re-query is deferred
    // to the next solve interval, so a character never changes LOD twice
    // inside one interval.
    LodLevel Submit(std::uint32_t slot,
                     float distanceMeters,
                     float screenCoverage,
                     std::uint8_t priority = 0) noexcept;

    // Forces every character to be re-solved on the next interval, e.g. after
    // a teleport or a camera cut.
    void Invalidate() noexcept;

    // Distance a character must move before its cached tier is re-queried.
    // Without this the whole crowd re-solves every time the camera shifts.
    [[nodiscard]] float HysteresisMeters() const noexcept { return m_hysteresisMeters; }
    void SetHysteresisMeters(float meters) noexcept { m_hysteresisMeters = meters; }

    // Frames between full solves. 2 at 33.3 ms means the plan is recomputed at
    // most every 66.7 ms, i.e. at 15 Hz, which is below the threshold at which
    // a LOD pop becomes objectionable for background characters.
    [[nodiscard]] int PlanIntervalFrames() const noexcept { return m_planIntervalFrames; }
    void SetPlanIntervalFrames(int frames) noexcept { m_planIntervalFrames = frames < 1 ? 1 : frames; }

    [[nodiscard]] const ReHumanCrowdPlan& Plan() const noexcept { return m_plan; }
    [[nodiscard]] const ReHumanPerformanceBudget& Budget() const noexcept { return m_budget; }
    [[nodiscard]] std::uint32_t SubmittedThisFrame() const noexcept { return m_submittedThisFrame; }
    [[nodiscard]] std::uint32_t ReusedThisFrame() const noexcept { return m_reusedThisFrame; }
    [[nodiscard]] std::uint32_t SolvedThisFrame() const noexcept { return m_solvedThisFrame; }
    [[nodiscard]] const std::vector<LodLevel>& Tiers() const noexcept { return m_tiers; }

private:
    void Solve() noexcept;

    ReHumanPerformanceBudget m_budget{};
    std::vector<ReHumanCrowdRequest> m_requests;
    std::vector<Entry> m_entries;
    ReHumanCrowdPlan m_plan{};
    std::vector<float> m_lastDistance;
    std::vector<LodLevel> m_tiers;
    float m_hysteresisMeters = 0.75f;
    int m_planIntervalFrames = 2;
    std::uint32_t m_frame = 0;
    std::uint32_t m_submittedThisFrame = 0;
    std::uint32_t m_reusedThisFrame = 0;
    std::uint32_t m_solvedThisFrame = 0;
};

// ---------------------------------------------------------------------------
// Tier-cost calibration.
//
// The measured table is calibrated on the procedural generator, but a real
// project mixes base-template meshes, hats, glasses, jackets and long hair,
// all of which move the triangle and submesh counts. A renderer that has
// already measured its own crowd can install its numbers here; the solver
// then charges what the renderer actually pays instead of what the generator
// produces.
// ---------------------------------------------------------------------------
struct ReHumanTierCostOverride {
    float simulationMilliseconds = 0.0f;
    float skinningMilliseconds = 0.0f;
    std::uint32_t triangles = 0;
    std::uint32_t submeshes = 0;
    std::uint32_t maxHairCards = 0;
};

void CalibrateTierCosts(const ReHumanTierCostOverride (&overrides)[5]) noexcept;
void ResetTierCostCalibration() noexcept;

} // namespace ag3d::rehuman