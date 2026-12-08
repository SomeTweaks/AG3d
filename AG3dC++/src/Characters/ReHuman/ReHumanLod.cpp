#include "ReHumanLod.h"

#include <algorithm>
#include <array>

namespace ag3d::rehuman {
namespace {

constexpr std::array<ReHumanLodTier, 5> kTiers = {{
    {LodLevel::Cinematic, 6.0f, 0.65f, 4200, true, true, true, true, true, 2.40f},
    {LodLevel::Hero, 25.0f, 0.35f, 1200, true, true, true, true, true, 0.90f},
    {LodLevel::Gameplay, 60.0f, 0.12f, 260, true, false, false, true, true, 0.28f},
    {LodLevel::Background, 140.0f, 0.04f, 90, false, false, false, false, false, 0.08f},
    {LodLevel::Proxy, 400.0f, 0.01f, 0, false, false, false, false, false, 0.02f},
}};

} // namespace

const ReHumanLodTier& GetLodTier(LodLevel level) noexcept {
    return kTiers[static_cast<std::size_t>(level)];
}

LodLevel SelectLod(float distanceMeters, float screenCoverage, bool cinematicMode) noexcept {
    if (cinematicMode) {
        return LodLevel::Cinematic;
    }
    const float distance = std::max(distanceMeters, 0.0f);
    const float coverage = std::clamp(screenCoverage, 0.0f, 1.0f);
    if (distance <= 6.0f && coverage >= 0.55f) return LodLevel::Cinematic;
    if (distance <= 25.0f && coverage >= 0.22f) return LodLevel::Hero;
    if (distance <= 60.0f && coverage >= 0.07f) return LodLevel::Gameplay;
    if (distance <= 140.0f && coverage >= 0.02f) return LodLevel::Background;
    return LodLevel::Proxy;
}

ReHumanBudgetReport EvaluateBudget(std::uint32_t characterCount,
                                   LodLevel desiredLod,
                                   const ReHumanPerformanceBudget& budget) noexcept {
    ReHumanBudgetReport report;
    report.characterCount = characterCount;
    LodLevel lod = desiredLod;
    if (!budget.allowCinematicLod && lod == LodLevel::Cinematic) {
        lod = LodLevel::Hero;
    }

    for (int attempt = 0; attempt < 5; ++attempt) {
        const ReHumanLodTier& tier = GetLodTier(lod);
        const float estimate = tier.estimatedMilliseconds * static_cast<float>(characterCount);
        const bool cardsFit = tier.maxHairCards * characterCount <= budget.maxHairCards
                           || tier.maxHairCards == 0;
        if ((estimate <= budget.frameBudgetMilliseconds && cardsFit)
            || lod == LodLevel::Proxy) {
            report.recommendedLod = lod;
            report.estimatedMilliseconds = estimate;
            report.headroomMilliseconds = budget.frameBudgetMilliseconds - estimate;
            report.fits = estimate <= budget.frameBudgetMilliseconds;
            return report;
        }
        lod = static_cast<LodLevel>(static_cast<std::uint8_t>(lod) + 1);
    }

    const ReHumanLodTier& proxy = GetLodTier(LodLevel::Proxy);
    report.recommendedLod = LodLevel::Proxy;
    report.estimatedMilliseconds = proxy.estimatedMilliseconds * static_cast<float>(characterCount);
    report.headroomMilliseconds = budget.frameBudgetMilliseconds - report.estimatedMilliseconds;
    report.fits = report.estimatedMilliseconds <= budget.frameBudgetMilliseconds;
    return report;
}

} // namespace ag3d::rehuman
