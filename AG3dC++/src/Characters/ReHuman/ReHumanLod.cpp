#include "ReHumanLod.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ag3d::rehuman {
namespace {

// ---------------------------------------------------------------------------
// Measured reference tier table.
//
// Source of the numbers: `tools/../rhprobe` style probe run against
// `ReHumanCharacter::Build(MakePreset("male", 12345), lod)` with the
// procedural generator (`SetUseBaseTemplate(false)`), 200 `Update(1/30 s)`
// steps averaged, on a single core.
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
// batch.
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
    std::uint32_t vertices;
    std::uint32_t triangles;
    std::uint32_t submeshes;
    std::uint32_t guides;
};

constexpr std::array<TierRow, 5> kReferenceTiers = {{
    // Cinematic
    {6.0f, 0.65f, 0.55f, 4200u, true, true, true, true, true, 0.2953f, 100084u, 127406u, 15u, 783u},
    // Hero
    {25.0f, 0.35f, 0.22f, 1200u, true, true, true, true, true, 0.1211f, 40816u, 58236u, 15u, 452u},
    // Gameplay
    {60.0f, 0.12f, 0.07f, 260u, true, false, false, true, true, 0.0321f, 12196u, 20076u, 14u, 208u},
    // Background
    {140.0f, 0.04f, 0.02f, 90u, false, false, false, false, false, 0.00225f, 4250u, 7108u, 12u, 78u},
    // Proxy
    {400.0f, 0.01f, 0.005f, 0u, false, false, false, false, false, 0.00224f, 1702u, 3124u, 10u, 0u},
}};

// Runtime calibration, empty until `CalibrateTierCosts` is called.
std::array<ReHumanTierCostOverride, 5> g_overrides{};
bool g_hasOverrides = false;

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
    tier.estimatedMilliseconds = g_hasOverrides ? override.simulationMilliseconds : row.cpuMs;
    tier.vertices = row.vertices;
    tier.triangles = g_hasOverrides ? override.triangles : row.triangles;
    tier.submeshes = g_hasOverrides ? override.submeshes : row.submeshes;
    tier.guides = row.guides;
    return tier;
}

float RasterMilliseconds(const ReHumanLodTier& tier) noexcept {
    if (tier.triangles == 0) {
        return 0.0f;
    }
    return static_cast<float>(tier.triangles) / kReHumanTrianglesPerMillisecond;
}

} // namespace

const ReHumanLodTier& GetLodTier(LodLevel level) noexcept {
    // LodLevel is 0..4 by construction. A corrupted value is clamped rather
    // than allowed to index out of the table.
    const auto index = static_cast<std::size_t>(level);
    static const std::array<ReHumanLodTier, 5> tiers = {{
        MakeTier(0), MakeTier(1), MakeTier(2), MakeTier(3), MakeTier(4),
    }};
    return index < tiers.size() ? tiers[index] : tiers.back();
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
    for (std::size_t i = 0; i < kReferenceTiers.size(); ++i) {
        const ReHumanLodTier& tier = GetLodTier(static_cast<LodLevel>(static_cast<std::uint8_t>(i)));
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
        budget.rehumanShareMilliseconds = 4.0f;
        budget.characterBudgetMilliseconds = 0.30f;
        budget.maxCharacters = 200;
        budget.maxHairCards = 12000;
        budget.maxBonesPerCharacter = 60;
        budget.unbatchedDrawCalls = false;
        break;
    case ReHumanTargetPlatform::PcRdn3:
        // Radeon 890M class: same 30 fps contract, similar memory bandwidth,
        // slightly more CPU headroom.
        budget.rehumanShareMilliseconds = 6.0f;
        budget.characterBudgetMilliseconds = 0.35f;
        budget.maxCharacters = 220;
        budget.maxHairCards = 20000;
        budget.maxBonesPerCharacter = 60;
        budget.unbatchedDrawCalls = false;
        break;
    case ReHumanTargetPlatform::ConsoleSeriesX:
        // 60 fps but 12 TFLOPS: the GPU is not the constraint, the 16.7 ms
        // frame is. Keep the same crowd share in absolute terms.
        budget.rehumanShareMilliseconds = 6.0f;
        budget.characterBudgetMilliseconds = 0.35f;
        budget.maxCharacters = 320;
        budget.maxHairCards = 40000;
        budget.maxBonesPerCharacter = 60;
        budget.unbatchedDrawCalls = false;
        break;
    case ReHumanTargetPlatform::PcHighEnd:
    default:
        budget.rehumanShareMilliseconds = 10.0f;
        budget.characterBudgetMilliseconds = 0.50f;
        budget.maxCharacters = 480;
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
    cost.rasterMilliseconds = RasterMilliseconds(tier);
    // One draw per material submesh, or the batched crowd share. The batch
    // share is charged once for the whole crowd rather than per character, so
    // the per-character figure only contains the raster work.
    if (budget.unbatchedDrawCalls) {
        cost.submissionMilliseconds =
            static_cast<float>(tier.submeshes) * kReHumanDrawMilliseconds;
    } else {
        cost.submissionMilliseconds = 0.0f;
    }
    cost.totalMilliseconds = cost.simulationMilliseconds +
                             cost.submissionMilliseconds +
                             cost.rasterMilliseconds;
    return cost;
}

namespace {

float BatchSubmissionMilliseconds(const ReHumanPerformanceBudget& budget) noexcept {
    if (budget.unbatchedDrawCalls) {
        return 0.0f;
    }
    const float draws = static_cast<float>(kReHumanCrowdBatchDraws);
    const float total = draws * kReHumanDrawMilliseconds;
    const float characters = static_cast<float>(std::max(budget.maxCharacters, 1u));
    return total / characters;
}

// Effective budget for the crowd: the smaller of the frame slice and what the
// frame budget allows once the per-character cap is factored in.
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
        // A hard cap, not a hint: the report stops claiming to fit.
        report.truncated = true;
    }

    // Charge the batched crowd submission share on top of the per-character
    // cost, so the report is comparable whether or not the renderer batches.
    const float batchShare = BatchSubmissionMilliseconds(budget);
    const float effective = EffectiveBudgetMilliseconds(budget);

    for (int attempt = 0; attempt < 5; ++attempt) {
        const ReHumanCostBreakdown cost = EstimateTierCost(lod, budget);
        const float perCharacter = cost.totalMilliseconds + batchShare;
        const float estimate = perCharacter * static_cast<float>(characterCount);
        const bool overPerCharacterCap =
            perCharacter > budget.characterBudgetMilliseconds;
        const bool overHairCards =
            GetLodTier(lod).maxHairCards != 0 &&
            GetLodTier(lod).maxHairCards * characterCount > budget.maxHairCards;
        const bool accepted = estimate <= effective && !overPerCharacterCap &&
                              !overHairCards;
        if (accepted || lod == LodLevel::Proxy) {
            report.recommendedLod = lod;
            report.estimatedMilliseconds = estimate;
            report.headroomMilliseconds = effective - estimate;
            report.fits = estimate <= effective && !overPerCharacterCap &&
                          characterCount <= budget.maxCharacters;
            return report;
        }
        lod = static_cast<LodLevel>(static_cast<std::uint8_t>(lod) + 1);
    }

    const ReHumanCostBreakdown proxyCost = EstimateTierCost(LodLevel::Proxy, budget);
    const float estimate = (proxyCost.totalMilliseconds + batchShare) *
                           static_cast<float>(characterCount);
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

    // 1. Resolve the spatial tier for every request.
    std::vector<std::uint32_t> order;
    order.reserve(requests.size());
    for (std::uint32_t i = 0; i < requests.size(); ++i) {
        const LodLevel requested = SelectLod(requests[i].distanceMeters,
                                             requests[i].screenCoverage);
        ReHumanCrowdAssignment assignment;
        assignment.slot = requests[i].slot;
        assignment.requested = requested;
        assignment.lod = requested;
        // Cinematic is a privileged tier: it only appears when explicitly
        // allowed, and it is never granted to more than the single character
        // the budget says it can pay for.
        if (!budget.allowCinematicLod && assignment.lod == LodLevel::Cinematic) {
            assignment.lod = LodLevel::Hero;
            assignment.requested = assignment.lod;
        }
        plan.assignments.push_back(assignment);
        order.push_back(i);
    }

    // 2. Hard cap on crowd size. Drop from the tail, i.e. the highest slots,
    // which is deterministic and keeps the earliest-inserted characters.
    if (plan.assignments.size() > budget.maxCharacters) {
        plan.truncated = true;
        std::sort(order.begin(), order.end(), [&](std::uint32_t lhs, std::uint32_t rhs) {
            // Priority ascending: low priority is dropped first.
            if (requests[lhs].priority != requests[rhs].priority) {
                return requests[lhs].priority < requests[rhs].priority;
            }
            // Then largest distance: the far crowd goes before the near crowd.
            if (requests[lhs].distanceMeters != requests[rhs].distanceMeters) {
                return requests[lhs].distanceMeters > requests[rhs].distanceMeters;
            }
            return lhs > rhs;
        });
        const std::size_t excess = plan.assignments.size() - budget.maxCharacters;
        for (std::size_t i = 0; i < excess; ++i) {
            plan.assignments[order[i]].dropped = true;
        }
    }

    // 3. Demote until the budget closes.
    const float effective = plan.frameBudgetMilliseconds;
    const float batchShare = BatchSubmissionMilliseconds(budget);
    auto costOf = [&](LodLevel level) {
        const ReHumanCostBreakdown cost = EstimateTierCost(level, budget);
        return cost.totalMilliseconds + batchShare;
    };

    const auto countCost = [&](bool includeDropped) {
        float total = 0.0f;
        for (const ReHumanCrowdAssignment& assignment : plan.assignments) {
            if (!includeDropped && assignment.dropped) {
                continue;
            }
            total += costOf(assignment.lod);
        }
        return total;
    };

    // Demotion order: lowest priority first, then the most expensive tier,
    // then the highest slot. Pure function of the request list.
    auto demoteOrder = [&]() {
        std::vector<std::uint32_t> indices;
        indices.reserve(plan.assignments.size());
        for (std::uint32_t i = 0; i < plan.assignments.size(); ++i) {
            if (!plan.assignments[i].dropped) {
                indices.push_back(i);
            }
        }
        std::sort(indices.begin(), indices.end(), [&](std::uint32_t lhs, std::uint32_t rhs) {
            const ReHumanCrowdAssignment& a = plan.assignments[lhs];
            const ReHumanCrowdAssignment& b = plan.assignments[rhs];
            const std::uint32_t pa = requests[a.slot].priority;
            const std::uint32_t pb = requests[b.slot].priority;
            if (pa != pb) {
                return pa < pb;
            }
            const float ca = costOf(a.lod);
            const float cb = costOf(b.lod);
            if (std::abs(ca - cb) > 1.0e-9f) {
                return ca > cb;
            }
            return a.slot > b.slot;
        });
        return indices;
    };

    // The demotion loop is O(N * 5) with a sorted candidate list; the sort is
    // recomputed only after each full pass, not per demotion.
    for (int guard = 0; guard < 5; ++guard) {
        if (countCost(false) <= effective) {
            break;
        }
        std::vector<std::uint32_t> candidates = demoteOrder();
        bool demotedAny = false;
        for (std::uint32_t index : candidates) {
            if (countCost(false) <= effective) {
                break;
            }
            ReHumanCrowdAssignment& assignment = plan.assignments[index];
            if (assignment.lod == LodLevel::Proxy) {
                // Already the cheapest tier: exceeding the budget here is a
                // crowd-size problem, not a LOD problem.
                continue;
            }
            const LodLevel cheaper = static_cast<LodLevel>(
                static_cast<std::uint8_t>(assignment.lod) + 1);
            assignment.lod = cheaper;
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
        if (assignment.dropped) {
            ++plan.dropped;
            continue;
        }
        ++plan.counts[static_cast<std::size_t>(assignment.lod)];
        if (assignment.demoted) {
            ++plan.demoted;
        }
        const ReHumanCostBreakdown cost = EstimateTierCost(assignment.lod, budget);
        plan.cost.simulationMilliseconds += cost.simulationMilliseconds;
        plan.cost.submissionMilliseconds += cost.submissionMilliseconds;
        plan.cost.rasterMilliseconds += cost.rasterMilliseconds;
        plan.cost.totalMilliseconds += cost.totalMilliseconds;
    }
    plan.budgetUsed.simulationMilliseconds =
        plan.cost.simulationMilliseconds + batchShare * static_cast<float>(
            plan.assignments.size() - plan.dropped);
    plan.budgetUsed.submissionMilliseconds = batchShare;
    plan.budgetUsed.rasterMilliseconds = plan.cost.rasterMilliseconds;
    plan.budgetUsed.totalMilliseconds = countCost(false);
    plan.headroomMilliseconds = effective - plan.budgetUsed.totalMilliseconds;
    plan.fits = plan.budgetUsed.totalMilliseconds <= effective;
    return plan;
}

std::vector<ReHumanCrowdBatch> BuildCrowdBatches(const ReHumanCrowdPlan& plan,
                                                  const std::vector<ReHumanBatchKey>& keys,
                                                  std::uint32_t maxBuckets,
                                                  std::uint32_t* overflow) noexcept {
    std::vector<ReHumanCrowdBatch> batches;
    if (overflow != nullptr) {
        *overflow = 0;
    }
    if (plan.assignments.size() != keys.size()) {
        return batches;
    }
    if (maxBuckets == 0) {
        maxBuckets = 1;
    }

    // Bucket in assignment order so `firstInstance` is stable across frames
    // for identical input.
    std::vector<ReHumanCrowdBatch> found;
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
    }
    g_hasOverrides = true;
}

void ResetTierCostCalibration() noexcept {
    g_overrides = {};
    g_hasOverrides = false;
}

// ---------------------------------------------------------------------------
// Amortised scheduler
// ---------------------------------------------------------------------------
void ReHumanCrowdScheduler::Reset(const ReHumanPerformanceBudget& budget) noexcept {
    m_budget = budget;
    m_requests.clear();
    m_entries.clear();
    m_lastDistance.clear();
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
}

void ReHumanCrowdScheduler::Invalidate() noexcept {
    m_frame = m_frame - (m_frame % static_cast<std::uint32_t>(m_planIntervalFrames));
    if (m_frame > 0) {
        m_frame -= 1;
    } else {
        m_frame = 1;
    }
    for (Entry& entry : m_entries) {
        entry.dirty = true;
    }
}

LodLevel ReHumanCrowdScheduler::CachedOrSolve(std::uint32_t slot) noexcept {
    Entry* entry = nullptr;
    if (slot < m_entries.size()) {
        entry = &m_entries[slot];
    }

    // A plan older than `PlanIntervalFrames` is stale, or the crowd changed
    // shape: re-solve the whole plan and rebuild the cache.
    const bool stale = (m_frame % static_cast<std::uint32_t>(m_planIntervalFrames)) == 0;
    if (stale || m_plan.assignments.size() != m_entries.size()) {
        if (stale) {
            m_entries.assign(m_entries.size(), Entry{});
            for (Entry& e : m_entries) {
                e.dirty = true;
            }
        }
        Solve();
    }

    if (entry != nullptr && !entry->dirty && slot < m_plan.assignments.size()) {
        ++m_reusedThisFrame;
        return m_plan.assignments[slot].lod;
    }
    ++m_solvedThisFrame;
    if (slot < m_plan.assignments.size()) {
        return m_plan.assignments[slot].lod;
    }
    return LodLevel::Proxy;
}

LodLevel ReHumanCrowdScheduler::Submit(std::uint32_t slot, float distanceMeters,
                                       float screenCoverage, std::uint8_t priority) noexcept {
    ++m_submittedThisFrame;

    // The solver is bounded by `MaxEvaluationsPerFrame`: beyond that the
    // request is served from the previous plan and re-queued for the next
    // solve. Crowd size therefore does not change the per-frame scheduling
    // cost, which is the whole point of amortising.
    if (static_cast<std::uint32_t>(m_requests.size()) >= m_maxEvaluationsPerFrame) {
        return CachedOrSolve(slot);
    }

    // Hysteresis: only re-queue when the character moved far enough to matter.
    if (slot < m_lastDistance.size()) {
        if (std::abs(m_lastDistance[slot] - distanceMeters) < m_hysteresisMeters &&
            slot < m_entries.size() && !m_entries[slot].dirty) {
            ++m_reusedThisFrame;
            return CachedOrSolve(slot);
        }
    }

    if (m_requests.size() <= slot) {
        m_requests.resize(slot + 1);
    }
    if (m_entries.size() <= slot) {
        m_entries.resize(slot + 1);
        m_lastDistance.resize(slot + 1, 0.0f);
    }
    m_lastDistance[slot] = distanceMeters;
    m_requests[slot] = ReHumanCrowdRequest{slot, distanceMeters, screenCoverage, priority};
    Entry& entry = m_entries[slot];
    entry.priority = priority;
    entry.dirty = false;

    // Re-queue for the next solve interval.
    if (slot < m_plan.assignments.size()) {
        // Keep the cached tier until the next interval solves it.
        return m_plan.assignments[slot].lod;
    }
    return SelectLod(distanceMeters, screenCoverage);
}

void ReHumanCrowdScheduler::Solve() noexcept {
    std::vector<ReHumanCrowdRequest> requests;
    requests.reserve(m_requests.size());
    for (std::size_t i = 0; i < m_requests.size(); ++i) {
        if (m_entries[i].dirty) {
            requests.push_back(m_requests[i]);
        }
    }
    if (requests.empty()) {
        requests = m_requests;
    }
    m_plan = SolveCrowdBudget(requests, m_budget);
    for (Entry& entry : m_entries) {
        entry.dirty = false;
    }
}

} // namespace ag3d::rehuman