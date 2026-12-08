// WaterQuads.h

#pragma once

#include <cstdint>

struct WaterQuad {
    float m_fDampening;
    float m_fAmplitude;
    float m_fXDir;
    float m_fYDir;
    int16_t minX, minY, maxX, maxY;
};

