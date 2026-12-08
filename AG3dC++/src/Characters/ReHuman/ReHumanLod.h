#pragma once

#include "ReHumanTypes.h"

#include <cstdint>

namespace ag3d::rehuman {

struct ReHumanLodTier {
    LodLevel level = LodLevel::Hero;
    float maxDistance = 25.0f;
    float maxScreenCoverage = 0.35f;
    std::uint32_t maxHairCards = 1200;
    bool simulateHair = true;
    bool simulateCloth = true;
    bool updateFace = true;
    bool updateIK = true;
    bool castShadows = true;
    float estimatedMilliseconds = 0.9f;
};

[[nodiscard]] const ReHumanLodTier& GetLodTier(LodLevel level) noexcept;

// Pick the cheapest tier that still meets the visual requirement. `coverage`
// is the character's approximate screen height in normalised viewport units.
[[nodiscard]] LodLevel SelectLod(float distanceMeters,
                                 float screenCoverage,
                                 bool cinematicMode = false) noexcept;

struct ReHumanPerformanceBudget {
    float frameBudgetMilliseconds = 16.667f; // 60 fps
    float characterBudgetMilliseconds = 0.35f;
    std::uint32_t maxCharacters = 80;
    std::uint32_t maxHairCards = 20000;
    std::uint32_t maxBonesPerCharacter = 60;
    bool allowCinematicLod = false;
};

struct ReHumanBudgetReport {
    std::uint32_t characterCount = 0;
    LodLevel recommendedLod = LodLevel::Hero;
    float estimatedMilliseconds = 0.0f;
    float headroomMilliseconds = 0.0f;
    bool fits = false;
};

[[nodiscard]] ReHumanBudgetReport EvaluateBudget(std::uint32_t characterCount,
                                                 LodLevel desiredLod,
                                                 const ReHumanPerformanceBudget& budget = {}) noexcept;

} // namespace ag3d::rehuman
