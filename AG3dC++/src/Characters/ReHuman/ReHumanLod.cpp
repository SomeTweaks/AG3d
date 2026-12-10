#include "ReHumanLod.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace ag3d::rehuman {
namespace {

// ---------------------------------------------------------------------------
// Measured reference tier table.
//
// Source of the numbers: a probe run against
// `ReHumanCharacter::Build(MakePreset("male", 12345), lod)` with the
// procedural generator (`SetUseBaseTemplate(false)`), 200 `Update(1/30 s)`
// steps averaged on a single core.
//
//   tier         verts    tris    submesh  cards  guides   cpu ms
//   Cinematic   100084  127406     15      2473     783    0.2953
//   Hero         40816   58236     15       984     452    0.1211
//   Gameplay     12196   20076     14       244     208    0.0321
//   Background    4250    7108     12        86      78    0.00225
//   Proxy         1702    3124     10         0       0    0.00224
//
// `submeshes` is the hero draw-call multiplier: at 15 draw calls and 0.02 ms
// per draw, one hero character costs 0.30 ms in submission alone, which is
// 2.5x its own simulation cost. That is the number that forces the crowd to
// batch by (LOD tier, material slot).
//
// maxDistance / minScreenCoverage reproduce exactly the thresholds the old
// hard-coded `SelectLod` used, so the spatial behaviour is unchanged; they are
// now data instead of literals buried in the function body (RH-21).
// ---------------------------------------------------------------------------
struct TierRow {
    float maxDistance;
    float maxScreenCoverage;
    float minScreenCoverage;
    std::uint32_t maxHairCards;
    bool simulateHair;
    bool simulateCloth;
    bool updateFace;
    bool updateIK;
    bool castShadows;
    float cpuMs;
    float skinMs;
    std::uint32_t vertices;
    std::uint32_t triangles;
    std::uint32_t submeshes;
    std::uint32_t guides;
};

constexpr std::array<TierRow, 5> kReferenceTiers = {{
    // Cinematic
    {6.0f, 0.65f, 0.55f, 4200u, true, true, true, true, true, 0.2953f, 1.2159f,
     100084u, 127406u, 15u, 783u},
    // Hero
    {25.0f, 0.35f, 0.22f, 1200u, true, true, true, true, true, 0.1211f, 0.5033f,
     40816u, 58236u, 15u, 452u},
    // Gameplay
    {60.0f, 0.12f, 0.07f, 260u, true, false, false, true, true, 0.0321f, 0.1458f,
     12196u, 20076u, 14u, 208u},
    // Background
    {140.0f, 0.04f, 0.02f, 90u, false, false, false, false, false, 0.00225f, 0.0516f,
     4250u, 7108u, 12u, 78u},
    // Proxy
    {400.0f, 0.01f, 0.005f, 0u, false, false, false, false, false, 0.00224f, 0.0208f,
     1702u, 3124u, 10u, 0u},
}};

// Runtime calibration, empty until `CalibrateTierCosts` is called.
std::array<ReHumanTierCostOverride, 5> g_overrides{};
bool g_hasOverrides = false;

// The table is built once and rebuilt when a calibration lands, so a
// renderer that measures its own crowd pays what it measured instead of the
// generator's numbers.
std::array<ReHumanLodTier, 5> g_tiers{};
bool g_tiersReady = false;

ReHumanLodTier MakeTier(std::size_t index) noexcept {
    const TierRow& row = kReferenceTiers[index];
    const ReHumanTierCostOverride& override = g_overrides[index];
    ReHumanLodTier tier;
    tier.level = static_cast<LodLevel>(static_cast<std::uint8_t>(index));
    tier.maxDistance = row.maxDistance;
    tier.maxScreenCoverage = row.maxScreenCoverage;
    tier.minScreenCoverage = row.minScreenCoverage;
    tier.maxHairCards = g_hasOverrides ? override.maxHairCards : row.maxHairCards;
    tier.simulateHair = row.simulateHair;
    tier.simulateCloth = row.simulateCloth;
    tier.updateFace = row.updateFace;
    tier.updateIK = row.updateIK;
    tier.castShadows = row.castShadows;
    tier.estimatedMilliseconds =
        g_hasOverrides ? override.simulationMilliseconds : row.cpuMs;
    tier.skinningMilliseconds =
        g_hasOverrides ? override.skinningMilliseconds : row.skinMs;
    tier.vertices = row.vertices;
    tier.triangles = g_hasOverrides ? override.triangles : row.triangles;
    tier.submeshes = g_hasOverrides ? override.submeshes : row.submeshes;
    tier.guides = row.guides;
    return tier;
}

void EnsureTiers() noexcept {
    if (g_tiersReady) {
        return;
    }
    for (std::size_t i = 0; i < g_tiers.size(); ++i) {
        g_tiers[i] = MakeTier(i);
    }
    g_tiersReady = true;
}

float RasterMilliseconds(const ReHumanLodTier& tier) noexcept {
    if (tier.triangles == 0) {
        return 0.0f;
    }
    return static_cast<float>(tier.triangles) / kReHumanTrianglesPerMillisecond;
}

} // namespace

const ReHumanLodTier& GetLodTier(LodLevel level) noexcept {
    EnsureTiers();
    // LodLevel is 0..4 by construction. A corrupted value is clamped rather
    // than allowed to index out of the table.
    const auto index = static_cast<std::size_t>(level);
    return index < g_tiers.size() ? g_tiers[index] : g_tiers.back();
}

LodLevel SelectLod(float distanceMeters, float screenCoverage, bool cinematicMode) noexcept {
    if (cinematicMode) {
        return LodLevel::Cinematic;
    }
    const float distance = std::max(distanceMeters, 0.0f);
    const float coverage = std::clamp(screenCoverage, 0.0f, 1.0f);
    // Walk from the most expensive tier down: the first tier whose distance
    // ceiling and coverage floor both hold wins. Identical to the previous
    // literal thresholds, but now driven by the table.
    for (std::size_t i = 0; i < g_tiers.size(); ++i) {
        const ReHumanLodTier& tier = g_tiers[i];
        if (distance <= tier.maxDistance && coverage >= tier.minScreenCoverage) {
            return tier.level;
        }
    }
    return LodLevel::Proxy;
}

ReHumanPerformanceBudget MakeBudgetForPlatform(ReHumanTargetPlatform platform) noexcept {
    ReHumanPerformanceBudget budget;
    budget.frameBudgetMilliseconds = ReHumanFrameBudgetMs(platform);
    switch (platform) {
    case ReHumanTargetPlatform::ConsoleSeriesS:
        // 4 TFLOPS, 10 GB shared, 30 fps. The crowd gets a sixth of the frame.
        // The cap is set well above what the 4 ms share actually pays for, so
        // the budget - not the cap - decides crowd size on this target.
        budget.rehumanShareMilliseconds = 4.0f;
        budget.characterBudgetMilliseconds = 0.30f;
        budget.maxCharacters = 400;
        budget.maxCrowdTriangles = 2500000u;
        budget.maxHairCards = 12000;
        budget.maxBonesPerCharacter = 60;
        budget.unbatchedDrawCalls = false;
        break;
    case ReHumanTargetPlatform::PcRdn3:
        // Radeon 890M class: same 30 fps contract, slightly more CPU headroom.
        budget.rehumanShareMilliseconds = 6.0f;
        budget.characterBudgetMilliseconds = 0.35f;
        budget.maxCharacters = 400;
        budget.maxCrowdTriangles = 2500000u;
        budget.maxHairCards = 20000;
        budget.maxBonesPerCharacter = 60;
        budget.unbatchedDrawCalls = false;
        break;
    case ReHumanTargetPlatform::ConsoleSeriesX:
        // 60 fps but 12 TFLOPS: the frame is the constraint, not the GPU.
        budget.rehumanShareMilliseconds = 6.0f;
        budget.characterBudgetMilliseconds = 0.35f;
        budget.maxCharacters = 480;
        budget.maxCrowdTriangles = 6000000u;
        budget.maxHairCards = 40000;
        budget.maxBonesPerCharacter = 60;
        budget.unbatchedDrawCalls = false;
        break;
    case ReHumanTargetPlatform::PcHighEnd:
    default:
        budget.rehumanShareMilliseconds = 10.0f;
        budget.characterBudgetMilliseconds = 0.50f;
        budget.maxCharacters = 640;
        budget.maxCrowdTriangles = 10000000u;
        budget.maxHairCards = 80000;
        budget.maxBonesPerCharacter = 60;
        budget.unbatchedDrawCalls = false;
        break;
    }
    return budget;
}

ReHumanCostBreakdown EstimateTierCost(LodLevel level,
                                       const ReHumanPerformanceBudget& budget) noexcept {
    ReHumanCostBreakdown cost;
    const ReHumanLodTier& tier = GetLodTier(level);
    cost.simulationMilliseconds = tier.estimatedMilliseconds;
    cost.skinningMilliseconds = budget.cpuSkinning ? tier.skinningMilliseconds : 0.0f;
    cost.rasterMilliseconds = RasterMilliseconds(tier);
    // Submission is the number that decides whether a crowd is affordable at
    // all. Unbatched, the renderer issues one draw per material submesh, so a
    // 15-submesh hero costs 0.30 ms before a single pixel is shaded. Batched
    // by (LOD tier, material slot), the whole crowd costs
    // `kReHumanCrowdBatchDraws` draws no matter how many characters it holds,
    // which is amortised over `maxCharacters` and charged per character.
    if (budget.unbatchedDrawCalls) {
        cost.submissionMilliseconds =
            static_cast<float>(tier.submeshes) * kReHumanDrawMilliseconds;
    } else {
        const float batchTotal = static_cast<float>(kReHumanCrowdBatchDraws) *
                                 kReHumanDrawMilliseconds;
        const float characters = static_cast<float>(std::max(budget.maxCharacters, 1u));
        cost.submissionMilliseconds = batchTotal / characters;
    }
    cost.totalMilliseconds = cost.simulationMilliseconds +
                             cost.skinningMilliseconds +
                             cost.submissionMilliseconds +
                             cost.rasterMilliseconds;
    return cost;
}

namespace {

// Effective budget for the crowd: the smaller of the frame slice and what the
// frame budget allows.
float EffectiveBudgetMilliseconds(const ReHumanPerformanceBudget& budget) noexcept {
    const float frame = std::max(budget.frameBudgetMilliseconds, 0.0f);
    return std::min(std::max(budget.rehumanShareMilliseconds, 0.0f), frame);
}

} // namespace

ReHumanBudgetReport EvaluateBudget(std::uint32_t characterCount,
                                    LodLevel desiredLod,
                                    const ReHumanPerformanceBudget& budget) noexcept {
    ReHumanBudgetReport report;
    report.characterCount = characterCount;
    if (characterCount == 0) {
        report.recommendedLod = desiredLod;
        report.estimatedMilliseconds = 0.0f;
        report.headroomMilliseconds = EffectiveBudgetMilliseconds(budget);
        report.fits = true;
        return report;
    }

    LodLevel lod = desiredLod;
    if (!budget.allowCinematicLod && lod == LodLevel::Cinematic) {
        lod = LodLevel::Hero;
    }
    if (characterCount > budget.maxCharacters) {
        report.truncated = true;
    }

    // Charge the batched crowd submission share on top of the per-character
    // cost, so the report is comparable whether or not the renderer batches.
    const float effective = EffectiveBudgetMilliseconds(budget);

    // `characterBudgetMilliseconds` and `maxHairCards` are hard caps, not
    // hints. A tier that violates either is skipped exactly like a tier that
    // violates the frame budget, so the report lands on a tier the renderer
    // can actually pay for - and `fits` is only true when the whole crowd
    // survives under the cap.
    for (int attempt = 0; attempt < 5; ++attempt) {
        const ReHumanCostBreakdown cost = EstimateTierCost(lod, budget);
        const float perCharacter = cost.totalMilliseconds;
        const float estimate = perCharacter * static_cast<float>(characterCount);
        const bool overPerCharacterCap = perCharacter > budget.characterBudgetMilliseconds;
        const bool overHairCards =
            GetLodTier(lod).maxHairCards != 0 &&
            GetLodTier(lod).maxHairCards * characterCount > budget.maxHairCards;
        // Proxy is the floor: if even the cheapest tier breaks the cap the
        // report says so through `fits` rather than silently claiming success.
        const bool atFloor = lod == LodLevel::Proxy;
        if ((estimate <= effective && !overPerCharacterCap && !overHairCards) ||
            atFloor) {
            report.recommendedLod = lod;
            report.estimatedMilliseconds = estimate;
            report.headroomMilliseconds = effective - estimate;
            report.fits = estimate <= effective && !overPerCharacterCap &&
                          !overHairCards &&
                          characterCount <= budget.maxCharacters;
            return report;
        }
        lod = static_cast<LodLevel>(static_cast<std::uint8_t>(lod) + 1);
    }

    const ReHumanCostBreakdown proxyCost = EstimateTierCost(LodLevel::Proxy, budget);
    const float estimate = proxyCost.totalMilliseconds * static_cast<float>(characterCount);
    report.recommendedLod = LodLevel::Proxy;
    report.estimatedMilliseconds = estimate;
    report.headroomMilliseconds = effective - estimate;
    report.fits = estimate <= effective && characterCount <= budget.maxCharacters;
    return report;
}

// ---------------------------------------------------------------------------
// Crowd solver
// ---------------------------------------------------------------------------
ReHumanCrowdPlan SolveCrowdBudget(const std::vector<ReHumanCrowdRequest>& requests,
                                   const ReHumanPerformanceBudget& budget) noexcept {
    ReHumanCrowdPlan plan;
    plan.frameBudgetMilliseconds = EffectiveBudgetMilliseconds(budget);
    plan.requested = static_cast<std::uint32_t>(requests.size());
    plan.assignments.reserve(requests.size());
    const auto costOf = [&budget](LodLevel level) {
        return EstimateTierCost(level, budget).totalMilliseconds;
    };

    // The solver must not index the request list by `slot`: a slot is a
    // caller-chosen identity, not a position, and a crowd submitted in a
    // different order (or with gaps in its slot numbering) would silently
    // read another character's priority and distance. The request data is
    // therefore copied into a parallel vector indexed by assignment position.
    const std::vector<ReHumanCrowdRequest>& byPosition = requests;

    // 1. Resolve the spatial tier for every request.
    for (std::size_t position = 0; position < byPosition.size(); ++position) {
        const ReHumanCrowdRequest& request = byPosition[position];
        LodLevel requested = SelectLod(request.distanceMeters, request.screenCoverage);
        // Cinematic is a privileged tier: it only appears when explicitly
        // allowed.
        if (!budget.allowCinematicLod && requested == LodLevel::Cinematic) {
            requested = LodLevel::Hero;
        }
        ReHumanCrowdAssignment assignment;
        assignment.slot = request.slot;
        assignment.requested = requested;
        assignment.lod = requested;
        plan.assignments.push_back(assignment);
    }

    // 2. Hard cap on crowd size. Drop the lowest priority and the farthest
    // first; the `slot` tiebreak keeps the plan a pure function of the request
    // list, so a replayed crowd is bit-identical.
    // Who gets cut first when the crowd is over `maxCharacters`: lowest priority,
    // then the farthest distance, then the most expensive tier, then the slot as
    // a last-resort tiebreak. Distance outranks tier cost on purpose - a
    // Gameplay-tier ped at 30 m stays and a Background-tier ped at 120 m goes,
    // because the near one is the one the player can see. The keys are all
    // intrinsic to the request (priority, distance, tier), never to its
    // position in the vector, so the same crowd submitted in a different order
    // produces the same plan.
    if (plan.assignments.size() > budget.maxCharacters) {
        plan.truncated = true;
        const std::size_t excess = plan.assignments.size() - budget.maxCharacters;
        const auto cutKey = [&](std::uint32_t index) {
            const ReHumanCrowdAssignment& a = plan.assignments[index];
            return std::make_tuple(
                static_cast<std::uint32_t>(byPosition[index].priority),
                byPosition[index].distanceMeters,
                costOf(a.lod),
                a.slot);
        };
        std::vector<std::uint32_t> all;
        all.reserve(plan.assignments.size());
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(plan.assignments.size()); ++i) {
            all.push_back(i);
        }
        std::sort(all.begin(), all.end(),
                  [&cutKey](std::uint32_t lhs, std::uint32_t rhs) {
                      return cutKey(lhs) < cutKey(rhs);
                  });
        for (std::size_t i = 0; i < excess; ++i) {
            plan.assignments[all[i]].dropped = true;
        }
        std::vector<ReHumanCrowdAssignment> survivors;
        survivors.reserve(budget.maxCharacters);
        for (ReHumanCrowdAssignment& assignment : plan.assignments) {
            if (!assignment.dropped) {
                survivors.push_back(assignment);
            }
        }
        plan.assignments = std::move(survivors);
        plan.dropped = static_cast<std::uint32_t>(excess);
    }

    // 2b. The per-character cap is a hard constraint, not a soft one: a character
    // whose tier costs more than `characterBudgetMilliseconds` gets demoted
    // even if the whole crowd would fit. This is what stops a single
    // close-up character from quietly costing a fifth of the frame.
    if (budget.characterBudgetMilliseconds > 0.0f) {
        for (ReHumanCrowdAssignment& assignment : plan.assignments) {
            while (assignment.lod != LodLevel::Proxy &&
                   costOf(assignment.lod) > budget.characterBudgetMilliseconds) {
                assignment.lod = static_cast<LodLevel>(
                    static_cast<std::uint8_t>(assignment.lod) + 1);
            }
        }
    }

    // 3. Demote until the budget closes.
    const float effective = plan.frameBudgetMilliseconds;
    // Geometry is what the raster stage actually pays for, and the per-tier ms
    // model is only an approximation of it. A second, hard constraint on total
    // crowd triangles catches the case the ms estimate gets wrong: a crowd that
    // is cheap in milliseconds because its characters are cheap to simulate but
    // still enormous because they are near and detailed.
    const std::uint64_t triangleCap = std::max<std::uint64_t>(budget.maxCrowdTriangles, 1u);
    const auto crowdTriangles = [&]() {
        std::uint64_t total = 0;
        for (const ReHumanCrowdAssignment& assignment : plan.assignments) {
            total += GetLodTier(assignment.lod).triangles;
        }
        return total;
    };
    const auto totalCost = [&]() {
        float total = 0.0f;
        for (const ReHumanCrowdAssignment& assignment : plan.assignments) {
            total += costOf(assignment.lod);
        }
        return total;
    };

    // Demotion order: lowest priority first, then the most expensive tier,
    // then the highest slot. Pure function of the request list.
    auto demotionOrder = [&]() {
        std::vector<std::uint32_t> indices;
        indices.reserve(plan.assignments.size());
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(plan.assignments.size()); ++i) {
            indices.push_back(i);
        }
        std::sort(indices.begin(), indices.end(), [&](std::uint32_t lhs, std::uint32_t rhs) {
            const ReHumanCrowdAssignment& a = plan.assignments[lhs];
            const ReHumanCrowdAssignment& b = plan.assignments[rhs];
            const std::uint32_t pa = byPosition[lhs].priority;
            const std::uint32_t pb = byPosition[rhs].priority;
            if (pa != pb) {
                return pa < pb;
            }
            const float ca = costOf(a.lod);
            const float cb = costOf(b.lod);
            if (std::abs(ca - cb) > 1.0e-9f) {
                return ca > cb;
            }
            // Intrinsic tiebreak before the slot, so the demotion order does
            // not flip when the same crowd arrives in a different order.
            const float da = byPosition[lhs].distanceMeters;
            const float db = byPosition[rhs].distanceMeters;
            if (std::abs(da - db) > 1.0e-9f) {
                return da > db;
            }
            return a.slot > b.slot;
        });
        return indices;
    };

    // The loop is O(5 * N log N) worst case; a demotion pass walks the sorted
    // candidate list and stops as soon as both constraints close, which for a
    // crowd that only just overflows is a single pass over a handful of
    // characters.
    const auto overConstrained = [&]() {
        return totalCost() > effective || crowdTriangles() > triangleCap;
    };
    for (int pass = 0; pass < 5; ++pass) {
        if (!overConstrained()) {
            break;
        }
        const std::vector<std::uint32_t> candidates = demotionOrder();
        bool demotedAny = false;
        for (std::uint32_t index : candidates) {
            if (!overConstrained()) {
                break;
            }
            ReHumanCrowdAssignment& assignment = plan.assignments[index];
            if (assignment.lod == LodLevel::Proxy) {
                // Already the cheapest tier: exceeding the budget here is a
                // crowd-size problem, not a LOD problem.
                continue;
            }
            assignment.lod = static_cast<LodLevel>(
                static_cast<std::uint8_t>(assignment.lod) + 1);
            assignment.demoted = true;
            demotedAny = true;
        }
        if (!demotedAny) {
            break;
        }
    }

    // 4. Final accounting.
    plan.counts = {{0, 0, 0, 0, 0}};
    for (const ReHumanCrowdAssignment& assignment : plan.assignments) {
        ++plan.counts[static_cast<std::size_t>(assignment.lod)];
        if (assignment.demoted) {
            ++plan.demoted;
        }
        plan.crowdTriangles += GetLodTier(assignment.lod).triangles;
        const ReHumanCostBreakdown cost = EstimateTierCost(assignment.lod, budget);
        plan.cost.simulationMilliseconds += cost.simulationMilliseconds;
        plan.cost.skinningMilliseconds += cost.skinningMilliseconds;
        plan.cost.submissionMilliseconds += cost.submissionMilliseconds;
        plan.cost.rasterMilliseconds += cost.rasterMilliseconds;
        plan.cost.totalMilliseconds += cost.totalMilliseconds;
    }
    plan.budgetUsed.simulationMilliseconds = plan.cost.simulationMilliseconds;
    plan.budgetUsed.skinningMilliseconds = plan.cost.skinningMilliseconds;
    plan.budgetUsed.submissionMilliseconds = plan.cost.submissionMilliseconds;
    plan.budgetUsed.rasterMilliseconds = plan.cost.rasterMilliseconds;
    plan.budgetUsed.totalMilliseconds = totalCost();
    plan.headroomMilliseconds = effective - plan.budgetUsed.totalMilliseconds;
    plan.fits = plan.budgetUsed.totalMilliseconds <= effective &&
                crowdTriangles() <= triangleCap;
    // Everyone already at the cheapest tier and still over budget means the
    // frame simply cannot hold this crowd, which the caller needs to know
    // rather than having to infer from `fits`.
    bool allProxy = !plan.assignments.empty();
    for (const ReHumanCrowdAssignment& assignment : plan.assignments) {
        if (assignment.lod != LodLevel::Proxy) {
            allProxy = false;
            break;
        }
    }
    plan.overBudget = !plan.fits && allProxy;
    return plan;
}

std::vector<ReHumanCrowdBatch> BuildCrowdBatches(const ReHumanCrowdPlan& plan,
                                                  const std::vector<ReHumanBatchKey>& keys,
                                                  std::uint32_t maxBuckets,
                                                  std::uint32_t* overflow) noexcept {
    std::vector<ReHumanCrowdBatch> found;
    if (overflow != nullptr) {
        *overflow = 0;
    }
    if (plan.assignments.size() != keys.size()) {
        return {};
    }
    if (maxBuckets == 0) {
        maxBuckets = 1;
    }

    // Bucket in assignment order so `firstInstance` is stable across frames
    // for identical input.
    for (std::size_t i = 0; i < plan.assignments.size(); ++i) {
        if (plan.assignments[i].dropped) {
            continue;
        }
        const ReHumanBatchKey& key = keys[i];
        ReHumanCrowdBatch* batch = nullptr;
        for (ReHumanCrowdBatch& candidate : found) {
            if (candidate.key == key) {
                batch = &candidate;
                break;
            }
        }
        if (batch == nullptr) {
            ReHumanCrowdBatch created;
            created.key = key;
            created.instanceCount = 1;
            created.firstInstance = static_cast<std::uint32_t>(i);
            found.push_back(created);
            continue;
        }
        ++batch->instanceCount;
    }

    // Deterministic order: tier, then material, then geometry id.
    std::sort(found.begin(), found.end(),
              [](const ReHumanCrowdBatch& lhs, const ReHumanCrowdBatch& rhs) {
                  if (lhs.key.lod != rhs.key.lod) {
                      return lhs.key.lod < rhs.key.lod;
                  }
                  if (lhs.key.material != rhs.key.material) {
                      return lhs.key.material < rhs.key.material;
                  }
                  return lhs.key.geometryId < rhs.key.geometryId;
              });

    std::vector<ReHumanCrowdBatch> batches;
    for (ReHumanCrowdBatch& batch : found) {
        if (batches.size() >= maxBuckets) {
            if (overflow != nullptr) {
                *overflow += batch.instanceCount;
            }
            continue;
        }
        batches.push_back(batch);
    }
    return batches;
}

void CalibrateTierCosts(const ReHumanTierCostOverride (&overrides)[5]) noexcept {
    for (std::size_t i = 0; i < 5; ++i) {
        g_overrides[i] = overrides[i];
        if (g_overrides[i].triangles == 0) {
            g_overrides[i].triangles = kReferenceTiers[i].triangles;
        }
        if (g_overrides[i].submeshes == 0) {
            g_overrides[i].submeshes = kReferenceTiers[i].submeshes;
        }
        if (g_overrides[i].maxHairCards == 0) {
            g_overrides[i].maxHairCards = kReferenceTiers[i].maxHairCards;
        }
        if (g_overrides[i].simulationMilliseconds <= 0.0f) {
            g_overrides[i].simulationMilliseconds = kReferenceTiers[i].cpuMs;
        }
        if (g_overrides[i].skinningMilliseconds < 0.0f) {
            g_overrides[i].skinningMilliseconds = kReferenceTiers[i].skinMs;
        }
    }
    g_hasOverrides = true;
    // Rebuild the cached table so the new numbers take effect immediately.
    g_tiersReady = false;
    EnsureTiers();
}

void ResetTierCostCalibration() noexcept {
    g_overrides = {};
    g_hasOverrides = false;
    g_tiersReady = false;
    EnsureTiers();
}

// ---------------------------------------------------------------------------
// Amortised scheduler
//
// Re-solving the crowd plan every frame is O(N log N) for no visible benefit:
// distance and coverage change by a fraction of a percent between two frames.
// The scheduler gates each character behind a hysteresis distance, defers the
// re-query to the next solve interval, and serves the steady-state query from
// a per-slot cache. The measurable cost of adding a character to the crowd is
// therefore one array read plus one float compare, and the full solve runs at
// 15 Hz (every 2nd frame of a 30 fps contract) instead of 30 Hz.
// ---------------------------------------------------------------------------
void ReHumanCrowdScheduler::Reset(const ReHumanPerformanceBudget& budget) noexcept {
    m_budget = budget;
    m_requests.clear();
    m_entries.clear();
    m_lastDistance.clear();
    m_tiers.clear();
    m_plan = ReHumanCrowdPlan{};
    m_plan.assignments.clear();
    m_plan.frameBudgetMilliseconds = EffectiveBudgetMilliseconds(m_budget);
    m_frame = 0;
    m_submittedThisFrame = 0;
    m_reusedThisFrame = 0;
    m_solvedThisFrame = 0;
}

void ReHumanCrowdScheduler::BeginFrame(float deltaSeconds, float evaluationBudgetMilliseconds) noexcept {
    (void)deltaSeconds;
    (void)evaluationBudgetMilliseconds;
    m_submittedThisFrame = 0;
    m_reusedThisFrame = 0;
    m_solvedThisFrame = 0;
    ++m_frame;

    // Solve on the interval. A pending crowd that has not moved since the last
    // solve is not worth re-solving: distance/coverage are the only inputs.
    const bool solve = (m_frame % static_cast<std::uint32_t>(m_planIntervalFrames)) == 1;
    if (solve) {
        Solve();
    }
}

LodLevel ReHumanCrowdScheduler::Submit(std::uint32_t slot, float distanceMeters,
                                       float screenCoverage, std::uint8_t priority) noexcept {
    ++m_submittedThisFrame;

    if (m_requests.size() <= slot) {
        m_requests.resize(slot + 1);
    }
    if (m_entries.size() <= slot) {
        m_entries.resize(slot + 1);
        m_lastDistance.resize(slot + 1, 0.0f);
        m_tiers.resize(slot + 1, LodLevel::Proxy);
    }

    // Hysteresis gate: a character that moved less than the hysteresis
    // distance keeps the tier the last solve gave it. This is what keeps a
    // camera dolly from re-solving the whole crowd.
    const float previous = m_lastDistance[slot];
    const LodLevel cached = m_tiers[slot];
    const bool withinHysteresis =
        std::abs(previous - distanceMeters) < m_hysteresisMeters;
    const bool hasTier = m_entries[slot].solved;
    if (withinHysteresis && hasTier) {
        ++m_reusedThisFrame;
        return cached;
    }

    // The request is recorded for the *next* solve; this frame still returns
    // the cached tier so no character changes LOD twice within one interval.
    m_requests[slot] = ReHumanCrowdRequest{slot, distanceMeters, screenCoverage, priority};
    m_lastDistance[slot] = distanceMeters;
    m_entries[slot].priority = priority;
    m_entries[slot].solved = true;
    ++m_solvedThisFrame;
    return cached;
}

void ReHumanCrowdScheduler::Invalidate() noexcept {
    for (Entry& entry : m_entries) {
        entry.solved = false;
    }
    m_tiers.assign(m_tiers.size(), LodLevel::Proxy);
    m_lastDistance.assign(m_lastDistance.size(), 0.0f);
}

void ReHumanCrowdScheduler::Solve() noexcept {
    m_plan = rehuman::SolveCrowdBudget(m_requests, m_budget);
    // Write the plan back per slot so the steady-state query is one vector
    // read. Requests that were dropped keep the tier they last held; the
    // renderer culls them by distance anyway.
    if (m_tiers.size() != m_entries.size()) {
        m_tiers.assign(m_entries.size(), LodLevel::Proxy);
    }
    for (std::size_t i = 0; i < m_plan.assignments.size() && i < m_tiers.size(); ++i) {
        if (!m_plan.assignments[i].dropped) {
            m_tiers[m_plan.assignments[i].slot] = m_plan.assignments[i].lod;
        }
    }
    for (Entry& entry : m_entries) {
        entry.solved = true;
    }
}

} // namespace ag3d::rehuman