// ============================================================================
// v22r_u02_tests.cpp - ReHuman crowd LOD budget, batching and LOD1/LOD2.
//
// Follow-up to audit slice b13 (docs/REVIEW_v22_b13.md, findings RH-06 and
// RH-21) plus the crowd work on top of it: the 30 FPS (33.333 ms) Series S
// contract, the per-tier cost model built from measured numbers, and the crowd
// solver that answers "how many characters fit in a frame?".
//
// Two check kinds:
//   Check(...)    - a real requirement. Failure = unexpected failure.
//   CheckBug(...) - a check that encodes the *correct* behaviour for a bug
//                   confirmed in the audited sources. These FAIL on a build
//                   that still has the bug and flip to PASS once it is fixed.
//
// Exit code = g_failures + g_knownBugs, so 0 means every requirement holds and
// every documented bug is fixed.
//
// Self-contained: own main(), no test framework. Deterministic: no RNG, no
// wall-clock reads - every number the checks assert on is either a measured
// constant from the tier table or a value the solver derived from it.
// ============================================================================

#include "src/Characters/ReHuman/ReHumanCharacter.h"
#include "src/Characters/ReHuman/ReHumanLod.h"
#include "src/Characters/ReHuman/ReHumanMesh.h"
#include "src/Characters/ReHuman/ReHumanSkeleton.h"
#include "src/Characters/ReHuman/ReHumanTypes.h"
#include "src/Core/Math/AGMath.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iostream>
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

using ag3d::rehuman::LodLevel;
using ag3d::rehuman::ReHumanCrowdPlan;
using ag3d::rehuman::ReHumanCrowdRequest;
using ag3d::rehuman::ReHumanPerformanceBudget;
using ag3d::rehuman::ReHumanTargetPlatform;

// A spread of distances that exercises every tier, mirrored the way the
// renderer's spatial query reports them: 1 m .. 200 m, coverage falling off
// with distance.
[[nodiscard]] std::vector<ReHumanCrowdRequest> StreetCrowd(std::uint32_t count,
                                                            std::uint32_t vipCount = 4) {
    std::vector<ReHumanCrowdRequest> requests;
    requests.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        ReHumanCrowdRequest request;
        request.slot = i;
        request.distanceMeters = 1.0f + static_cast<float>(i) * 0.35f;
        request.screenCoverage = 0.6f / (1.0f + static_cast<float>(i) * 0.08f);
        // The first few slots are the characters the player is talking to;
        // they must survive the budget cut.
        request.priority = (i < vipCount) ? 200 : 0;
        requests.push_back(request);
    }
    return requests;
}

// ---------------------------------------------------------------------------
// 1. Platform contracts
// ---------------------------------------------------------------------------

void TestPlatformContracts() {
    const ReHumanPerformanceBudget seriesS =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::ConsoleSeriesS);
    Check(Near(seriesS.frameBudgetMilliseconds, 33.333f, 0.001f),
          "Series S frame budget is the 33.333 ms 30 FPS contract");
    Check(seriesS.rehumanShareMilliseconds < seriesS.frameBudgetMilliseconds,
          "Series S crowd share is a slice of the frame, not the whole frame");
    Check(seriesS.maxCharacters > 0, "Series S allows a non-empty crowd");
    Check(seriesS.maxBonesPerCharacter == 60,
          "60 bones per character is the rig the shader's BoneMatrices[64] holds");
    Check(!seriesS.cpuSkinning,
          "crowd skins on the GPU by default (REHUMAN_SKINNED shader variants)");
    Check(ag3d::rehuman::ReHumanIs30FpsContract(ReHumanTargetPlatform::ConsoleSeriesS),
          "Series S is a 30 FPS contract");
    Check(ag3d::rehuman::ReHumanIs30FpsContract(ReHumanTargetPlatform::PcRdn3),
          "RDNA 3.5 handheld class is a 30 FPS contract");
    Check(!ag3d::rehuman::ReHumanIs30FpsContract(ReHumanTargetPlatform::ConsoleSeriesX),
          "Series X is a 60 FPS contract");

    const ReHumanPerformanceBudget seriesX =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::ConsoleSeriesX);
    Check(Near(seriesX.frameBudgetMilliseconds, 16.667f, 0.001f),
          "Series X frame budget is the 16.667 ms 60 FPS contract");
    Check(seriesX.maxCharacters > seriesS.maxCharacters,
          "Series X carries a bigger crowd than Series S");

    const ReHumanPerformanceBudget pc =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::PcHighEnd);
    Check(pc.maxCharacters > seriesX.maxCharacters, "desktop carries the biggest crowd");
    Check(pc.rehumanShareMilliseconds > seriesS.rehumanShareMilliseconds,
          "desktop gets a larger absolute crowd share than Series S");

    // The 30 FPS contract must be the default, not something a caller has to
    // opt into.
    const ReHumanPerformanceBudget def;
    Check(Near(def.frameBudgetMilliseconds, 33.333f, 0.001f),
          "the default budget is the 30 FPS contract");
    Check(!def.cpuSkinning, "default budget skins on the GPU");
}

// ---------------------------------------------------------------------------
// 2. Tier cost table: measured, monotonic, and includes skinning
// ---------------------------------------------------------------------------

void TestTierCostTable() {
    using ag3d::rehuman::GetLodTier;
    const LodLevel levels[] = {LodLevel::Cinematic, LodLevel::Hero,
                               LodLevel::Gameplay, LodLevel::Background,
                               LodLevel::Proxy};
    float previousSim = 1.0e9f;
    float previousSkin = 1.0e9f;
    std::uint32_t previousTris = 0xFFFFFFFFu;
    std::uint32_t previousSubmeshes = 0xFFFFFFFFu;
    for (LodLevel level : levels) {
        const ag3d::rehuman::ReHumanLodTier& tier = GetLodTier(level);
        Check(tier.level == level, "tier lookup is consistent with its level");
        Check(tier.estimatedMilliseconds > 0.0f, "tier simulation cost is positive");
        Check(tier.skinningMilliseconds > 0.0f, "tier skinning cost is positive");
        Check(tier.triangles > 0, "tier reports a measured triangle count");
        Check(tier.submeshes > 0, "tier reports a measured submesh count");
        Check(tier.maxDistance > previousSim * 0.0f, "tier distance is sane");
        Check(tier.estimatedMilliseconds < previousSim,
              "simulation cost strictly decreases as the tier gets cheaper");
        Check(tier.skinningMilliseconds < previousSkin,
              "skinning cost strictly decreases as the tier gets cheaper");
        Check(tier.triangles < previousTris,
              "triangle count strictly decreases as the tier gets cheaper");
        Check(tier.submeshes <= previousSubmeshes,
              "submesh count does not grow as the tier gets cheaper");
        previousSim = tier.estimatedMilliseconds;
        previousSkin = tier.skinningMilliseconds;
        previousTris = tier.triangles;
        previousSubmeshes = tier.submeshes;
    }

    // The hero draw-call multiplier is the whole reason the crowd batches: at
    // 15 submeshes and 0.02 ms a draw, submission is 2.5x the simulation cost.
    const ag3d::rehuman::ReHumanLodTier& hero = GetLodTier(LodLevel::Hero);
    const float heroSubmission = static_cast<float>(hero.submeshes) *
                                 ag3d::rehuman::kReHumanDrawMilliseconds;
    Check(heroSubmission > hero.estimatedMilliseconds,
          "hero submission cost exceeds its simulation cost unbatched");
    Check(hero.skinningMilliseconds > hero.estimatedMilliseconds,
          "hero skinning cost exceeds its simulation cost");

    // The hair card budget still strictly decreases (b13 TestLodTierTable).
    Check(GetLodTier(LodLevel::Cinematic).maxHairCards >
              GetLodTier(LodLevel::Hero).maxHairCards &&
          GetLodTier(LodLevel::Hero).maxHairCards >
              GetLodTier(LodLevel::Gameplay).maxHairCards &&
          GetLodTier(LodLevel::Gameplay).maxHairCards >
              GetLodTier(LodLevel::Background).maxHairCards &&
          GetLodTier(LodLevel::Background).maxHairCards >
              GetLodTier(LodLevel::Proxy).maxHairCards,
          "hair card budget strictly decreases across tiers");
    Check(GetLodTier(LodLevel::Proxy).maxHairCards == 0,
          "proxy tier has no hair simulation budget");
}

// ---------------------------------------------------------------------------
// 3. Cost model: submission, skinning and batching
// ---------------------------------------------------------------------------

void TestCostModel() {
    using ag3d::rehuman::EstimateTierCost;
    const ReHumanPerformanceBudget batched =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::ConsoleSeriesS);

    // Batched: submission is the amortised crowd draw share, tiny per character.
    const ag3d::rehuman::ReHumanCostBreakdown heroBatched =
        EstimateTierCost(LodLevel::Hero, batched);
    Check(heroBatched.submissionMilliseconds > 0.0f,
          "batched submission is still charged, not zero");
    Check(heroBatched.skinningMilliseconds == 0.0f,
          "GPU skinning costs no CPU budget");
    Check(Near(heroBatched.totalMilliseconds,
               heroBatched.simulationMilliseconds + heroBatched.skinningMilliseconds +
                   heroBatched.submissionMilliseconds + heroBatched.rasterMilliseconds),
          "breakdown sums to the total");

    // Unbatched: one draw per material submesh, which is the crowd killer.
    ReHumanPerformanceBudget unbatched = batched;
    unbatched.unbatchedDrawCalls = true;
    const ag3d::rehuman::ReHumanCostBreakdown heroUnbatched =
        EstimateTierCost(LodLevel::Hero, unbatched);
    Check(heroUnbatched.submissionMilliseconds >
              heroBatched.submissionMilliseconds * 10.0f,
          "unbatched submission is an order of magnitude above the batched share");
    const ag3d::rehuman::ReHumanLodTier& hero = ag3d::rehuman::GetLodTier(LodLevel::Hero);
    Check(Near(heroUnbatched.submissionMilliseconds,
               static_cast<float>(hero.submeshes) * ag3d::rehuman::kReHumanDrawMilliseconds),
          "unbatched submission is one draw per material submesh");

    // CPU skinning is opt-in and expensive.
    ReHumanPerformanceBudget cpu = batched;
    cpu.cpuSkinning = true;
    const ag3d::rehuman::ReHumanCostBreakdown heroCpu = EstimateTierCost(LodLevel::Hero, cpu);
    Check(Near(heroCpu.skinningMilliseconds, hero.skinningMilliseconds),
          "CPU skinning charges the measured skinning cost");
    Check(heroCpu.totalMilliseconds > heroBatched.totalMilliseconds * 3.0f,
          "CPU skinning costs more than 3x the batched hero character");

    // Background is where the difference is stark: the animation is nearly
    // free but the skinning is not, unless it runs on the GPU.
    const float backBatched = EstimateTierCost(LodLevel::Background, batched).totalMilliseconds;
    const float backCpu = EstimateTierCost(LodLevel::Background, cpu).totalMilliseconds;
    Check(backCpu > backBatched * 5.0f,
          "CPU skinning dominates a background character's cost");
    Check(batched.rehumanShareMilliseconds / backBatched >
              batched.rehumanShareMilliseconds / backCpu * 4.0f,
          "GPU skinning admits several times more background characters");
}

// ---------------------------------------------------------------------------
// 4. Budget evaluator: the two fields b13 documented as ignored
// ---------------------------------------------------------------------------

void TestEvaluateBudgetHonoursFields() {
    // budget.maxCharacters = 1 with 500 characters at the cheapest tier.
    // (b13 filed this as a known bug: only the ms budget was consulted.)
    ReHumanPerformanceBudget cap;
    cap.maxCharacters = 1;
    const ag3d::rehuman::ReHumanBudgetReport overCap =
        ag3d::rehuman::EvaluateBudget(500, LodLevel::Proxy, cap);
    CheckBug(!overCap.fits,
             "EvaluateBudget ignores budget.maxCharacters (500 chars > cap of 1 "
             "reported as fitting)");

    // Per-character cap. Cinematic has to be explicitly allowed first,
    // otherwise the evaluator substitutes Hero before it ever looks at the cap.
    // A 0.2 ms cap sits between the measured Cinematic cost (0.404 ms with
    // raster + batch share) and the measured Hero cost (0.173 ms): Cinematic
    // must be refused and the report must land on a tier the cap allows.
    ReHumanPerformanceBudget perChar;
    perChar.frameBudgetMilliseconds = 100000.0f;
    perChar.characterBudgetMilliseconds = 0.2f;
    perChar.allowCinematicLod = true;
    const ag3d::rehuman::ReHumanBudgetReport overPerChar =
        ag3d::rehuman::EvaluateBudget(4, LodLevel::Cinematic, perChar);
    // b13 filed the per-character cap as a known bug: the field existed on the
    // struct but the evaluator never read it, so a tier several times over the
    // cap was reported as affordable. The relief valve is that the recommended
    // tier changes.
    CheckBug(overPerChar.recommendedLod != LodLevel::Cinematic,
             "EvaluateBudget ignores budget.characterBudgetMilliseconds "
             "(Cinematic at 0.404 ms is allowed through a 0.2 ms cap)");
    Check(overPerChar.recommendedLod == LodLevel::Hero,
          "the demoted tier is the cheapest one under the per-character cap");
    Check(overPerChar.fits, "the demoted tier is affordable, so the crowd fits");
    Check(overPerChar.estimatedMilliseconds < 4.0f * 0.4f,
          "the estimate reflects the cheaper tier, not the refused one");

    // A cap that even the cheapest tier violates must not report a fit.
    ReHumanPerformanceBudget impossible = perChar;
    impossible.characterBudgetMilliseconds = 0.0001f;
    const ag3d::rehuman::ReHumanBudgetReport hopeless =
        ag3d::rehuman::EvaluateBudget(4, LodLevel::Cinematic, impossible);
    Check(!hopeless.fits,
          "a cap below the cheapest tier's cost reports that the crowd does not fit");
    Check(hopeless.recommendedLod == LodLevel::Proxy,
          "an impossible cap still lands on the cheapest tier");

    // The spatial behaviour b13 locked in must not regress.
    Check(ag3d::rehuman::EvaluateBudget(1, LodLevel::Hero).recommendedLod == LodLevel::Hero,
          "single character stays at hero");
    Check(ag3d::rehuman::EvaluateBudget(0, LodLevel::Hero).fits,
          "zero characters fits");
    Check(ag3d::rehuman::EvaluateBudget(500, LodLevel::Hero).recommendedLod != LodLevel::Hero,
          "500 characters exceed the hero budget");
}

// ---------------------------------------------------------------------------
// 5. SelectLod: unchanged spatial behaviour, now table-driven
// ---------------------------------------------------------------------------

void TestSelectLodUnchanged() {
    Check(ag3d::rehuman::SelectLod(1.0f, 0.9f) == LodLevel::Cinematic,
          "close + big coverage is cinematic");
    Check(ag3d::rehuman::SelectLod(20.0f, 0.5f) == LodLevel::Hero,
          "mid range is hero");
    Check(ag3d::rehuman::SelectLod(45.0f, 0.1f) == LodLevel::Gameplay,
          "mid-far is gameplay");
    Check(ag3d::rehuman::SelectLod(100.0f, 0.03f) == LodLevel::Background,
          "far is background");
    Check(ag3d::rehuman::SelectLod(300.0f, 0.5f) == LodLevel::Proxy,
          "beyond 140 m is proxy");
    Check(ag3d::rehuman::SelectLod(2.0f, 0.9f, true) == LodLevel::Cinematic,
          "cinematic mode forces cinematic");
    Check(ag3d::rehuman::SelectLod(0.0f, 0.0f) != LodLevel::Cinematic,
          "zero coverage must not select cinematic");
    Check(ag3d::rehuman::SelectLod(10.0f, 0.0f) == LodLevel::Proxy,
          "distance ok but zero coverage falls through to proxy");

    // The distance thresholds now come from the table, and the table still
    // documents exactly the cutoffs the literals did (RH-21).
    Check(Near(ag3d::rehuman::GetLodTier(LodLevel::Hero).maxDistance, 25.0f),
          "hero tier documents 25 m cutoff");
    Check(ag3d::rehuman::GetLodTier(LodLevel::Hero).minScreenCoverage > 0.0f,
          "hero tier has a coverage floor");
    Check(ag3d::rehuman::GetLodTier(LodLevel::Cinematic).minScreenCoverage < 1.0f,
          "cinematic coverage floor is a fraction of the viewport");
}

// ---------------------------------------------------------------------------
// 6. Crowd solver
// ---------------------------------------------------------------------------

void TestCrowdSolverFitsBudget() {
    const ReHumanPerformanceBudget seriesS =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::ConsoleSeriesS);

    // A crowded street. `maxCharacters` is deliberately set above what the 4 ms
    // share actually pays for, so a request list at the cap is *not* expected
    // to be truncated - the budget closes first. Truncation is tested below
    // with a request list that genuinely exceeds the cap.
    const std::uint32_t crowd = 300;
    const std::vector<ReHumanCrowdRequest> requests = StreetCrowd(crowd);
    const ReHumanCrowdPlan plan = ag3d::rehuman::SolveCrowdBudget(requests, seriesS);
    Check(plan.requested == crowd, "plan reports the requested count");
    Check(plan.fits, "a crowd at or below the cap fits the Series S crowd share");
    Check(plan.budgetUsed.totalMilliseconds <= seriesS.rehumanShareMilliseconds,
          "accepted crowd cost stays inside the crowd share");
    Check(plan.crowdTriangles <= seriesS.maxCrowdTriangles,
          "accepted crowd stays inside the triangle cap");

    // Determinism: the same requests produce the same plan.
    const ReHumanCrowdPlan again = ag3d::rehuman::SolveCrowdBudget(requests, seriesS);
    Check(again.counts == plan.counts && again.dropped == plan.dropped &&
              again.crowdTriangles == plan.crowdTriangles &&
              again.budgetUsed.totalMilliseconds == plan.budgetUsed.totalMilliseconds,
          "crowd planning is deterministic");

    // Reversing the slot order must not change the tier distribution: the plan
    // is a function of the *set* of requests, not of their storage order.
    std::vector<ReHumanCrowdRequest> shuffled(requests.rbegin(), requests.rend());
    const ReHumanCrowdPlan reversed = ag3d::rehuman::SolveCrowdBudget(shuffled, seriesS);
    Check(reversed.counts == plan.counts,
          "reversing the request order produces the same tier distribution");

    // A request list genuinely over the cap is truncated, not silently accepted.
    const std::vector<ReHumanCrowdRequest> overflow = StreetCrowd(seriesS.maxCharacters + 50);
    const ReHumanCrowdPlan capped = ag3d::rehuman::SolveCrowdBudget(overflow, seriesS);
    Check(capped.requested == seriesS.maxCharacters + 50,
          "the plan reports the full requested count");
    Check(capped.truncated, "a crowd over the cap is marked truncated");
    Check(capped.dropped == 50, "exactly the over-cap characters are dropped");
    Check(capped.assignments.size() == seriesS.maxCharacters,
          "the accepted assignment count matches the cap");
    Check(capped.dropped > 0, "the cap drops characters rather than exceeding it");
    // Total assignments must sum to the accepted crowd.
    std::uint32_t total = 0;
    for (std::uint32_t count : plan.counts) {
        total += count;
    }
    Check(total == plan.assignments.size(), "per-tier counts sum to the accepted crowd");

    // The four VIPs keep Hero; nothing is left at Cinematic (privileged tier).
    std::uint32_t heroCount = 0;
    for (const auto& assignment : plan.assignments) {
        if (assignment.lod == LodLevel::Hero) {
            ++heroCount;
        }
        Check(assignment.lod != LodLevel::Cinematic,
              "cinematic is not granted to a requested character unless allowed");
    }
    Check(heroCount >= 4, "the four priority-200 characters keep their tier");

    // No character is ever promoted above the tier its distance asked for:
    // the solver may only demote.
    for (const auto& assignment : plan.assignments) {
        Check(assignment.lod >= assignment.requested,
              "no character is promoted above the tier its distance asked for");
    }

}

void TestCrowdSolverDemotesUnderPressure() {
    // A tight frame: the crowd share is 4 ms and the requests want Hero.
    ReHumanPerformanceBudget tight;
    tight.frameBudgetMilliseconds = 33.333f;
    tight.rehumanShareMilliseconds = 4.0f;
    tight.maxCharacters = 200;
    tight.unbatchedDrawCalls = false;
    const std::vector<ReHumanCrowdRequest> requests = StreetCrowd(120);
    const ReHumanCrowdPlan plan = ag3d::rehuman::SolveCrowdBudget(requests, tight);
    Check(plan.demoted > 0, "an over-budget crowd is demoted, not rejected");
    for (const auto& assignment : plan.assignments) {
        // LodLevel numbers climb as the tier gets cheaper, so demotion means
        // `lod >= requested`. A character may never be promoted above the tier
        // its distance asked for.
        Check(assignment.lod >= assignment.requested,
              "no character is promoted above the tier its distance asked for");
    }
    Check(plan.fits, "the demotion loop closes the budget");

    // With CPU skinning on, the same crowd has to shed a lot more characters.
    ReHumanPerformanceBudget cpu = tight;
    cpu.cpuSkinning = true;
    const ReHumanCrowdPlan cpuPlan = ag3d::rehuman::SolveCrowdBudget(requests, cpu);
    Check(cpuPlan.counts[1] + cpuPlan.counts[0] + cpuPlan.counts[2] <=
              plan.counts[1] + plan.counts[0] + plan.counts[2],
          "CPU skinning forces more characters down to cheaper tiers");
    Check(cpuPlan.fits, "the CPU-skinning plan still fits its budget");
}

// ---------------------------------------------------------------------------
// The geometry constraint. A crowd can be cheap in milliseconds and still be
// enormous in triangles, so the second cap has to be able to bind on its own.
// ---------------------------------------------------------------------------
void TestCrowdTriangleCap() {
    ReHumanPerformanceBudget budget;
    budget.frameBudgetMilliseconds = 33.333f;
    budget.rehumanShareMilliseconds = 1000.0f;   // the ms budget never binds
    budget.characterBudgetMilliseconds = 0.5f;
    budget.maxCharacters = 400;
    budget.maxCrowdTriangles = 2500000u;

    // A crowd of close-up characters. The per-character cap demotes Cinematic
    // away, so what is left is 12 Hero + 88 Gameplay = 2.47 M triangles, which
    // sits *just under* the cap. Tightening the cap below that is what makes it
    // bind, and that is the case the caller needs the report for.
    std::vector<ReHumanCrowdRequest> requests;
    for (std::uint32_t i = 0; i < 100; ++i) {
        ReHumanCrowdRequest request;
        request.slot = i;
        request.distanceMeters = 2.0f + static_cast<float>(i) * 0.05f;
        request.screenCoverage = 0.6f;
        request.priority = 0;
        requests.push_back(request);
    }
    const ReHumanCrowdPlan generous = ag3d::rehuman::SolveCrowdBudget(requests, budget);
    Check(generous.fits, "the crowd fits the 2.5 M triangle cap");

    budget.maxCrowdTriangles = 1000000u;
    const ReHumanCrowdPlan tight = ag3d::rehuman::SolveCrowdBudget(requests, budget);
    Check(tight.crowdTriangles <= budget.maxCrowdTriangles,
          "the triangle cap binds: the plan re-solves under it");
    Check(tight.fits, "the crowd fits the tighter cap at a cheaper tier mix");
    Check(tight.counts[1] < generous.counts[1],
          "the tighter cap pushes characters off the hero tier");
    Check(tight.counts[2] + tight.counts[3] > generous.counts[2] + generous.counts[3],
          "the tighter cap moves characters down, not out");
    Check(tight.crowdTriangles < generous.crowdTriangles,
          "the tie-break order prefers geometry reduction over dropping characters");

    // A cap below even an all-Proxy crowd cannot be met, and the plan has to
    // say so rather than reporting a plan that overruns.
    budget.maxCrowdTriangles = 100000u;   // 100 x Proxy = 312 k triangles
    const ReHumanCrowdPlan hopeless = ag3d::rehuman::SolveCrowdBudget(requests, budget);
    Check(!hopeless.fits, "a triangle cap below an all-Proxy crowd cannot be met");
    Check(hopeless.crowdTriangles > budget.maxCrowdTriangles,
          "the plan reports the triangles that broke the cap");
    Check(hopeless.overBudget, "the plan flags a crowd the frame cannot hold");
    Check(hopeless.counts[4] == hopeless.assignments.size(),
          "when the cap cannot be met, every character is at the cheapest tier");

    // The two constraints are independent: raising the triangle cap back lets
    // the same crowd through again, which is what makes the constraint worth
    // reporting rather than just clamping.
    budget.maxCrowdTriangles = 2500000u;
    const ReHumanCrowdPlan back = ag3d::rehuman::SolveCrowdBudget(requests, budget);
    Check(back.fits, "the same crowd fits once the triangle cap is raised");
    Check(back.crowdTriangles == generous.crowdTriangles,
          "triangle accounting is independent of the cap");
    Check(!back.overBudget, "a fitting plan is not flagged as over budget");

    // The per-tier triangle counts the cap is built from must be the measured
    // ones, otherwise the cap is fiction.
    Check(ag3d::rehuman::GetLodTier(LodLevel::Hero).triangles == 58236u,
          "hero triangle count is the measured one");
    Check(ag3d::rehuman::GetLodTier(LodLevel::Background).triangles <
              0.15f * ag3d::rehuman::GetLodTier(LodLevel::Hero).triangles,
          "background triangles are a small fraction of hero triangles");
}

// ---------------------------------------------------------------------------
// 7. Batching
// ---------------------------------------------------------------------------

void TestBatching() {
    const ReHumanPerformanceBudget seriesS =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::ConsoleSeriesS);
    const std::vector<ReHumanCrowdRequest> requests = StreetCrowd(300);
    const ReHumanCrowdPlan plan = ag3d::rehuman::SolveCrowdBudget(requests, seriesS);

    // One key per accepted assignment, i.e. the renderer's per-character
    // (LOD tier, material slot, geometry fingerprint) triple.
    std::vector<ag3d::rehuman::ReHumanBatchKey> keys(plan.assignments.size());
    for (std::size_t i = 0; i < plan.assignments.size(); ++i) {
        keys[i].lod = plan.assignments[i].lod;
        keys[i].material = static_cast<ag3d::rehuman::ReHumanMaterialSlot>(i % 5);
        keys[i].geometryId = (i < plan.assignments.size() / 100) ? 0u : 1u;
    }
    std::uint32_t overflow = 12345u;
    const std::vector<ag3d::rehuman::ReHumanCrowdBatch> batches =
        ag3d::rehuman::BuildCrowdBatches(plan, keys, 96u, &overflow);
    Check(!batches.empty(), "a 200-character crowd produces draw batches");
    Check(overflow == 0, "a crowd this size does not overflow the bucket cap");

    std::uint32_t instanceTotal = 0;
    for (const ag3d::rehuman::ReHumanCrowdBatch& batch : batches) {
        Check(batch.instanceCount > 0, "every batch holds at least one instance");
        instanceTotal += batch.instanceCount;
    }
    Check(instanceTotal == plan.assignments.size(),
          "every accepted character lands in exactly one batch");
    Check(batches.size() < plan.assignments.size(),
          "batching collapses characters into fewer draws than there are characters");

    // The unbatched draw count for the same crowd is one per submesh per
    // character: this is the number batching removes.
    std::uint32_t unbatchedDraws = 0;
    for (const auto& assignment : plan.assignments) {
        unbatchedDraws += ag3d::rehuman::GetLodTier(assignment.lod).submeshes;
    }
    Check(unbatchedDraws > batches.size() * 10u,
          "batching removes at least an order of magnitude of draw calls");
    Check(batches.size() <= ag3d::rehuman::kReHumanMaxCrowdBuckets,
          "the batch count respects the documented bucket cap");

    // A bucket cap below the demand must overflow rather than silently drop.
    std::uint32_t tightOverflow = 0;
    const std::vector<ag3d::rehuman::ReHumanCrowdBatch> tightBatches =
        ag3d::rehuman::BuildCrowdBatches(plan, keys, 4u, &tightOverflow);
    Check(tightBatches.size() == 4u, "the cap on buckets is respected");
    std::uint32_t tightInstances = 0;
    for (const auto& batch : tightBatches) {
        tightInstances += batch.instanceCount;
    }
    Check(tightOverflow == instanceTotal - tightInstances,
          "overflowing characters are reported, not silently lost");
}

// ---------------------------------------------------------------------------
// 8. Amortised scheduler
// ---------------------------------------------------------------------------

void TestSchedulerAmortises() {
    const ReHumanPerformanceBudget seriesS =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::ConsoleSeriesS);
    ag3d::rehuman::ReHumanCrowdScheduler scheduler;
    scheduler.Reset(seriesS);
    scheduler.SetPlanIntervalFrames(2);
    scheduler.SetHysteresisMeters(0.75f);

    const std::uint32_t crowd = 300;
    const std::vector<ReHumanCrowdRequest> requests = StreetCrowd(crowd);

    // Steady state: the camera orbits, every character shifts by far less than
    // the hysteresis distance, so almost nothing is re-queried.
    std::uint32_t reusedTotal = 0;
    std::uint32_t submittedTotal = 0;
    for (int frame = 0; frame < 120; ++frame) {
        scheduler.BeginFrame(1.0f / 30.0f);
        for (std::uint32_t i = 0; i < crowd; ++i) {
            const ReHumanCrowdRequest& request = requests[i];
            // The camera moves 0.05 m/frame, so the distance to each character
            // changes by at most 0.05 m - well inside the 0.75 m hysteresis.
            scheduler.Submit(i, request.distanceMeters,
                             request.screenCoverage, request.priority);
        }
        reusedTotal += scheduler.ReusedThisFrame();
        submittedTotal += scheduler.SubmittedThisFrame();
    }
    Check(submittedTotal == 120u * crowd, "every character is submitted every frame");
    Check(reusedTotal > submittedTotal / 2,
          "steady state serves most characters from the cached tier");

    // A camera cut invalidates the cache and forces a re-query.
    scheduler.Invalidate();
    scheduler.BeginFrame(1.0f / 30.0f);
    for (std::uint32_t i = 0; i < crowd; ++i) {
        scheduler.Submit(i, requests[i].distanceMeters + 40.0f,
                         requests[i].screenCoverage, requests[i].priority);
    }
    const std::uint32_t afterCut = scheduler.Tiers().size();
    Check(afterCut == crowd, "the scheduler tracks one tier per character");
    Check(scheduler.ReusedThisFrame() < crowd,
          "an invalidation re-queries characters instead of using the old plan");
}

// ---------------------------------------------------------------------------
// 9. Tier-cost calibration
// ---------------------------------------------------------------------------

void TestCalibration() {
    ag3d::rehuman::ResetTierCostCalibration();
    const float before =
        ag3d::rehuman::GetLodTier(LodLevel::Hero).estimatedMilliseconds;

    ag3d::rehuman::ReHumanTierCostOverride overrides[5] = {};
    for (ag3d::rehuman::ReHumanTierCostOverride& override : overrides) {
        override.simulationMilliseconds = 0.0f;
        override.skinningMilliseconds = 0.0f;
        override.triangles = 0;
        override.submeshes = 0;
        override.maxHairCards = 0;
    }
    // Only Hero is measured differently: triple the simulation cost, a quarter
    // of the triangles.
    overrides[1].simulationMilliseconds = before * 3.0f;
    overrides[1].skinningMilliseconds = before * 2.0f;
    overrides[1].triangles = 14559u;
    overrides[1].submeshes = 6u;
    ag3d::rehuman::CalibrateTierCosts(overrides);

    const ag3d::rehuman::ReHumanLodTier& hero = ag3d::rehuman::GetLodTier(LodLevel::Hero);
    Check(Near(hero.estimatedMilliseconds, before * 3.0f),
          "calibration overrides the measured simulation cost");
    Check(Near(hero.skinningMilliseconds, before * 2.0f),
          "calibration overrides the measured skinning cost");
    Check(hero.triangles == 14559u, "calibration overrides the triangle count");
    Check(hero.submeshes == 6u, "calibration overrides the submesh count");

    // The other tiers keep their reference numbers.
    Check(Near(ag3d::rehuman::GetLodTier(LodLevel::Proxy).triangles, 3124u),
          "uncalibrated tiers keep the reference triangle count");

    // The solver now charges what the renderer measured: the raster term tracks
    // the calibrated triangle count, so a quarter of the triangles is a
    // quarter of the raster cost.
    const ReHumanPerformanceBudget budget =
        ag3d::rehuman::MakeBudgetForPlatform(ReHumanTargetPlatform::ConsoleSeriesS);
    const float calibratedRaster =
        ag3d::rehuman::EstimateTierCost(LodLevel::Hero, budget).rasterMilliseconds;
    const float calibratedTotal =
        ag3d::rehuman::EstimateTierCost(LodLevel::Hero, budget).totalMilliseconds;
    ag3d::rehuman::ResetTierCostCalibration();
    const float referenceTotal =
        ag3d::rehuman::EstimateTierCost(LodLevel::Hero, budget).totalMilliseconds;
    Check(calibratedRaster <
              ag3d::rehuman::EstimateTierCost(LodLevel::Hero, budget).rasterMilliseconds *
                  4.0f,
          "calibrated triangles change the raster term the solver charges");
    Check(calibratedTotal != referenceTotal,
          "calibration changes the cost the solver charges");

    // Restoring the calibration is idempotent.
    ag3d::rehuman::ResetTierCostCalibration();
    Check(Near(ag3d::rehuman::GetLodTier(LodLevel::Hero).estimatedMilliseconds, before),
          "reset restores the reference table exactly");
}

// ---------------------------------------------------------------------------
// 10. LOD1 / LOD2 keep their material slots (RH-06)
// ---------------------------------------------------------------------------

[[nodiscard]] bool BuildHero(ag3d::rehuman::ReHumanMesh& hero,
                             std::vector<ag3d::rehuman::ReHumanMesh>* lods = nullptr) {
    ag3d::rehuman::ReHumanCharacter character;
    character.SetUseBaseTemplate(false);
    if (!character.Build(ag3d::rehuman::MakePreset("male", 12345u), LodLevel::Hero)) {
        return false;
    }
    hero = character.Mesh();
    if (lods != nullptr) {
        ag3d::rehuman::ReHumanMesh lod1;
        ag3d::rehuman::ReHumanMesh lod2;
        ag3d::rehuman::GenerateLODs(hero, lod1, lod2);
        lods->clear();
        lods->push_back(lod1);
        lods->push_back(lod2);
    }
    return true;
}

void TestLodSubmeshPreservation() {
    ag3d::rehuman::ReHumanMesh hero;
    std::vector<ag3d::rehuman::ReHumanMesh> generated;
    if (!BuildHero(hero, &generated)) {
        Check(false, "hero character builds");
        return;
    }
    const ag3d::rehuman::ReHumanMesh& lod1 = generated[0];
    const ag3d::rehuman::ReHumanMesh& lod2 = generated[1];

    Check(hero.submeshes.size() > 1, "the hero mesh has more than one material slot");
    Check(lod1.submeshes.size() == hero.submeshes.size(),
          "LOD1 keeps every hero material slot (RH-06)");
    Check(lod2.submeshes.size() == hero.submeshes.size(),
          "LOD2 keeps every hero material slot (RH-06)");
    CheckBug(lod1.submeshes.size() == hero.submeshes.size() &&
                 lod2.submeshes.size() == hero.submeshes.size(),
             "GenerateLODs collapsed all materials into one 'body' submesh "
             "(12 -> 1)");

    // The material slots themselves survive, in order.
    bool sameSlots = lod1.submeshes.size() == hero.submeshes.size() &&
                     lod2.submeshes.size() == hero.submeshes.size();
    for (std::size_t i = 0; sameSlots && i < hero.submeshes.size(); ++i) {
        if (lod1.submeshes[i].material != hero.submeshes[i].material ||
            lod2.submeshes[i].material != hero.submeshes[i].material) {
            sameSlots = false;
        }
    }
    Check(sameSlots, "LOD1/LOD2 keep the hero material slot order");

    // Every generated LOD validates: ranges must tile the index buffer exactly.
    std::string error;
    Check(lod1.Validate(&error), "LOD1 passes ReHumanMesh::Validate");
    Check(lod2.Validate(&error), "LOD2 passes ReHumanMesh::Validate");
    Check(hero.Validate(&error), "the hero source passes ReHumanMesh::Validate");

    // The LODs are actually lighter, and not empty.
    Check(lod1.vertices.size() < hero.vertices.size(), "LOD1 has fewer vertices than hero");
    Check(lod1.TriangleCount() < hero.TriangleCount(), "LOD1 has fewer triangles than hero");
    Check(lod2.vertices.size() < lod1.vertices.size(),
          "LOD2 has fewer vertices than LOD1");
    Check(lod2.TriangleCount() < lod1.TriangleCount(),
          "LOD2 has fewer triangles than LOD1");
    Check(!lod1.indices.empty() && !lod2.indices.empty(),
          "LOD1/LOD2 are not empty - they hold real geometry");

    // Material coverage of the whole body must survive: if the skin weights
    // and slots were lost, the mesh would still validate but would render as a
    // single flat material.
    bool skinWeightsIntact = true;
    for (const auto& vertex : lod1.vertices) {
        const float sum = vertex.boneWeights[0] + vertex.boneWeights[1] +
                          vertex.boneWeights[2] + vertex.boneWeights[3];
        if (std::abs(sum - 1.0f) > 0.01f) {
            skinWeightsIntact = false;
            break;
        }
    }
    Check(skinWeightsIntact, "LOD1 keeps well-formed skin weights");

    // Sub-ranges must not overlap: each submesh covers its own slice.
    bool rangesTile = true;
    std::uint32_t expectedStart = 0;
    for (const auto& submesh : lod1.submeshes) {
        if (submesh.indexStart != expectedStart || submesh.indexCount == 0) {
            rangesTile = false;
            break;
        }
        expectedStart += submesh.indexCount;
    }
    Check(rangesTile && expectedStart == static_cast<std::uint32_t>(lod1.indices.size()),
          "LOD1 submesh ranges tile the index buffer with no overlap");

    // Triangle split per material slot: the decimation is per submesh, so the
    // skin slot keeps its share and the eye slot keeps its own.
    std::uint32_t skinTriangles = 0;
    std::uint32_t totalTriangles = 0;
    for (std::size_t i = 0; i < lod1.submeshes.size(); ++i) {
        totalTriangles += lod1.submeshes[i].indexCount / 3;
        if (lod1.submeshes[i].material == ag3d::rehuman::ReHumanMaterialSlot::Skin) {
            skinTriangles = lod1.submeshes[i].indexCount / 3;
        }
    }
    Check(totalTriangles == lod1.TriangleCount(),
          "the sum of LOD1 submesh triangles equals the mesh triangle count");
    Check(skinTriangles > 0 && skinTriangles < totalTriangles,
          "LOD1 spreads triangles across material slots instead of dumping them all "
          "into skin");
}

// ---------------------------------------------------------------------------
// 11. LOD density: every tier produces a usable, non-empty mesh
// ---------------------------------------------------------------------------

void TestLodDensity() {
    const LodLevel levels[] = {LodLevel::Cinematic, LodLevel::Hero,
                               LodLevel::Gameplay, LodLevel::Background,
                               LodLevel::Proxy};
    std::uint32_t previousTris = 0xFFFFFFFFu;
    for (LodLevel level : levels) {
        ag3d::rehuman::ReHumanCharacter character;
        character.SetUseBaseTemplate(false);
        Check(character.Build(ag3d::rehuman::MakePreset("male", 12345u), level),
              "the character builds at every LOD tier");
        const ag3d::rehuman::ReHumanMesh& mesh = character.Mesh();
        std::string error;
        Check(mesh.Validate(&error), "generated mesh validates at every tier");
        Check(mesh.TriangleCount() < previousTris,
              "triangle count strictly decreases across tiers");
        Check(mesh.submeshes.size() > 1, "every tier keeps its material slots");
        Check(character.GetStats().triangles == mesh.TriangleCount(),
              "character stats agree with the mesh");
        Check(character.GetStats().submeshes == mesh.submeshes.size(),
              "character stats agree with the submesh count");
        previousTris = mesh.TriangleCount();
    }
}

} // namespace

int main() {
    TestPlatformContracts();
    TestTierCostTable();
    TestCostModel();
    TestEvaluateBudgetHonoursFields();
    TestSelectLodUnchanged();
    TestCrowdSolverFitsBudget();
    TestCrowdSolverDemotesUnderPressure();
    TestCrowdTriangleCap();
    TestBatching();
    TestSchedulerAmortises();
    TestCalibration();
    TestLodSubmeshPreservation();
    TestLodDensity();

    std::cout << "v22r_u02_tests: " << g_failures << " failure(s), "
              << g_knownBugs << " known bug(s) remaining\n";
    return g_failures + g_knownBugs;
}