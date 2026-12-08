// =============================================================================
//  v22/BridgeGenerator.cpp
//  Implementation of the deterministic bridge / overpass generator.
//
//  The deck is emitted from one station list per LOD:
//      [ start-ramp stations (ground -> start) | main span | end-ramp stations ]
//  Stations carry the top-centre point and the lateral direction; consecutive
//  stations share vertices through the index buffer, so the deck surface is
//  watertight across the ramp/span joints. Pylons / towers / cables are added
//  under the main span only.
// =============================================================================

#include "PCG/v22/BridgeGenerator.h"

#include <algorithm>
#include <cmath>

namespace ag3d::pcg::v22 {
namespace {

struct Station {
    Vector3 centre;   // deck TOP centreline point
    Vector3 lateral;  // unit lateral (right) direction at this station
    float   arc;      // cumulative arc length from the start-ramp ground point
};

// -----------------------------------------------------------------------------
//  Quad / box emission (same winding contract as InteriorGenerator):
//  stored normal = cross(upFull, rightFull); corners CW seen from that side.
// -----------------------------------------------------------------------------
template <class Mesh>
void EmitQuad(Mesh& m, const Vector3& centre, const Vector3& rightFull,
              const Vector3& upFull, const float color[4], float uScale,
              float vScale) {
    const Vector3 n = Normalize(Cross(upFull, rightFull), {0.0f, 1.0f, 0.0f});
    const Vector3 r = rightFull * 0.5f;
    const Vector3 u = upFull * 0.5f;
    const Vector3 corners[4] = {
        centre - r - u, centre - r + u, centre + r + u, centre + r - u};
    const float us[4] = {0.0f, 0.0f, uScale, uScale};
    const float vs[4] = {0.0f, vScale, vScale, 0.0f};
    const std::uint32_t base = static_cast<std::uint32_t>(m.vertices.size());
    for (int i = 0; i < 4; ++i) {
        typename Mesh::VertexType v{};
        v.pos[0] = corners[i].x;
        v.pos[1] = corners[i].y;
        v.pos[2] = corners[i].z;
        v.normal[0] = n.x;
        v.normal[1] = n.y;
        v.normal[2] = n.z;
        v.uv[0] = us[i];
        v.uv[1] = vs[i];
        v.color[0] = color[0];
        v.color[1] = color[1];
        v.color[2] = color[2];
        v.color[3] = color[3];
        m.vertices.push_back(v);
    }
    const std::uint32_t idx[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
    m.indices.insert(m.indices.end(), idx, idx + 6);
}

template <class Mesh>
void EmitBox(Mesh& m, const Vector3& centre, const Vector3& uHalf,
             const Vector3& vHalf, const Vector3& wHalf, const float color[4]) {
    const Vector3 u = uHalf * 2.0f;
    const Vector3 v = vHalf * 2.0f;
    const Vector3 w = wHalf * 2.0f;
    EmitQuad(m, centre + uHalf, w, v, color, Length(vHalf), Length(wHalf));
    EmitQuad(m, centre - uHalf, v, w, color, Length(wHalf), Length(vHalf));
    EmitQuad(m, centre + vHalf, u, w, color, Length(uHalf), Length(wHalf));
    EmitQuad(m, centre - vHalf, w, u, color, Length(wHalf), Length(uHalf));
    EmitQuad(m, centre + wHalf, v, u, color, Length(vHalf), Length(uHalf));
    EmitQuad(m, centre - wHalf, u, v, color, Length(uHalf), Length(vHalf));
}

// Four explicit corners in CW order seen from the stored-normal side.
template <class Mesh>
void EmitQuad4(Mesh& m, const Vector3& p0, const Vector3& p1, const Vector3& p2,
               const Vector3& p3, const Vector3& normal, const float color[4]) {
    const std::uint32_t base = static_cast<std::uint32_t>(m.vertices.size());
    const Vector3 corners[4] = {p0, p1, p2, p3};
    for (int i = 0; i < 4; ++i) {
        typename Mesh::VertexType v{};
        v.pos[0] = corners[i].x;
        v.pos[1] = corners[i].y;
        v.pos[2] = corners[i].z;
        v.normal[0] = normal.x;
        v.normal[1] = normal.y;
        v.normal[2] = normal.z;
        v.uv[0] = (i == 2 || i == 3) ? 1.0f : 0.0f;
        v.uv[1] = (i == 1 || i == 2) ? 1.0f : 0.0f;
        v.color[0] = color[0];
        v.color[1] = color[1];
        v.color[2] = color[2];
        v.color[3] = color[3];
        m.vertices.push_back(v);
    }
    const std::uint32_t idx[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
    m.indices.insert(m.indices.end(), idx, idx + 6);
}

// Tapered mast: base rect (halfLat0 x halfFwd0) to top rect (halfLat1 x
// halfFwd1) rising `height` from baseCentre, plus a top cap.
template <class Mesh>
void EmitTaperedMast(Mesh& m, const Vector3& baseCentre, const Vector3& lat,
                     const Vector3& fwd, float halfLat0, float halfFwd0,
                     float halfLat1, float halfFwd1, float height,
                     const float color[4]) {
    const Vector3 up{0.0f, height, 0.0f};
    const Vector3 B[4] = {
        baseCentre - lat * halfLat0 - fwd * halfFwd0,
        baseCentre - lat * halfLat0 + fwd * halfFwd0,
        baseCentre + lat * halfLat0 + fwd * halfFwd0,
        baseCentre + lat * halfLat0 - fwd * halfFwd0};
    const Vector3 T[4] = {
        baseCentre - lat * halfLat1 - fwd * halfFwd1 + up,
        baseCentre - lat * halfLat1 + fwd * halfFwd1 + up,
        baseCentre + lat * halfLat1 + fwd * halfFwd1 + up,
        baseCentre + lat * halfLat1 - fwd * halfFwd1 + up};
    const float hl = std::max(halfLat0, halfLat1);
    const float hf = std::max(halfFwd0, halfFwd1);
    // Face corner orders verified CW from their outward normals.
    EmitQuad4(m, B[3], T[3], T[2], B[2], lat, color);                 // +lat
    EmitQuad4(m, B[1], T[1], T[0], B[0], lat * -1.0f, color);         // -lat
    EmitQuad4(m, B[2], T[2], T[1], B[1], fwd, color);                 // +fwd
    EmitQuad4(m, B[0], T[0], T[3], B[3], fwd * -1.0f, color);         // -fwd
    EmitQuad4(m, T[0], T[1], T[2], T[3], Vector3{0.0f, 1.0f, 0.0f}, color);  // cap
    (void)hl;
    (void)hf;
}

Vector3 LateralOf(const Vector3& forward) {
    return Normalize(Vector3{forward.z, 0.0f, -forward.x}, {1.0f, 0.0f, 0.0f});
}

}  // namespace

// -----------------------------------------------------------------------------
//  Result queries
// -----------------------------------------------------------------------------
float BridgeResult::DeckY(float t) const {
    t = std::clamp(t, 0.0f, 1.0f);
    const float base = startHeight + (endHeight - startHeight) * t;
    return base + camber * 4.0f * t * (1.0f - t);
}

void BridgeResult::SampleCenterline(float t, float out[3]) const {
    t = std::clamp(t, 0.0f, 1.0f);
    out[0] = s0[0] + (s1[0] - s0[0]) * t;
    out[2] = s0[2] + (s1[2] - s0[2]) * t;
    out[1] = DeckY(t);
}

// -----------------------------------------------------------------------------
//  Generate
// -----------------------------------------------------------------------------
BridgeResult BridgeGenerator::Generate(const BridgeParams& paramsIn) {
    BridgeParams p = paramsIn;
    p.deckWidth     = std::clamp(p.deckWidth, 4.0f, 30.0f);
    p.deckThickness = std::clamp(p.deckThickness, 0.4f, 3.0f);
    p.clearance     = std::clamp(p.clearance, 2.0f, 30.0f);
    p.maxGrade      = std::clamp(p.maxGrade, 0.02f, 0.15f);
    p.pylons        = std::clamp(p.pylons, 0, 8);

    BridgeResult res;
    res.params = p;
    for (int i = 0; i < 3; ++i) {
        res.s0[i] = p.start[i];
        res.s1[i] = p.end[i];
    }
    res.s0[1] = std::max(res.s0[1], 0.0f);
    res.s1[1] = std::max(res.s1[1], 0.0f);

    float dx = res.s1[0] - res.s0[0];
    float dz = res.s1[2] - res.s0[2];
    float planLen = std::sqrt(dx * dx + dz * dz);
    if (planLen < 1.0f) {
        // Degenerate span: enforce a minimal span along startYaw.
        res.s1[0] = res.s0[0] + std::sin(p.startYaw) * 1.0f;
        res.s1[2] = res.s0[2] + std::cos(p.startYaw) * 1.0f;
        dx = res.s1[0] - res.s0[0];
        dz = res.s1[2] - res.s0[2];
        planLen = 1.0f;
    }
    const float y0 = res.s0[1];
    const float y1 = res.s1[1];
    res.length = planLen;
    res.startHeight = y0;
    res.endHeight = y1;

    DeterministicRng rng(HashCombine(p.seed, 0xB11D3u));
    const float minCamber = std::max(0.35f, p.clearance - 0.5f * (y0 + y1));
    const float camber = minCamber * (1.0f + 0.25f * rng.NextFloat01());
    res.camber = camber;
    auto deckY = [&](float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return y0 + (y1 - y0) * t + camber * 4.0f * t * (1.0f - t);
    };

    const float grade = p.maxGrade;
    res.rampStartLength = (p.ramps && y0 > 0.55f) ? std::min(y0 / grade, 80.0f) : 0.0f;
    res.rampEndLength = (p.ramps && y1 > 0.55f) ? std::min(y1 / grade, 80.0f) : 0.0f;

    const float invPlan = 1.0f / planLen;
    const Vector3 chord{dx * invPlan, 0.0f, dz * invPlan};
    const Vector3 latMain = LateralOf(chord);
    const Vector3 fwd0{std::sin(p.startYaw), 0.0f, std::cos(p.startYaw)};
    const Vector3 lat0 = LateralOf(fwd0);
    const Vector3 fwd1{std::sin(p.endYaw), 0.0f, std::cos(p.endYaw)};
    const Vector3 lat1 = LateralOf(fwd1);
    const float hw = p.deckWidth * 0.5f;

    const float deckTop[4] = {0.60f, 0.60f, 0.61f, 0.0f};
    const float deckSide[4] = {0.45f, 0.45f, 0.46f, 0.0f};
    const float railingCol[4] = {0.30f, 0.32f, 0.35f, 4.0f};
    const float pylonCol[4] = {0.52f, 0.52f, 0.53f, 0.0f};
    const float cableCol[4] = {0.22f, 0.22f, 0.24f, 4.0f};

    for (int lod = 0; lod < 2; ++lod) {
        const float segTarget = (lod == 0) ? 4.0f : 8.0f;
        const int nSeg = std::clamp(static_cast<int>(planLen / segTarget), 4, 40);
        const int nR0 = res.rampStartLength > 0.0f
                            ? std::clamp(static_cast<int>(res.rampStartLength / segTarget), 2, 24)
                            : 0;
        const int nR1 = res.rampEndLength > 0.0f
                            ? std::clamp(static_cast<int>(res.rampEndLength / segTarget), 2, 24)
                            : 0;

        std::vector<Station> st;
        st.reserve(static_cast<std::size_t>(nR0 + nSeg + 1 + nR1));

        // Start ramp: j = 0 is exactly at grade 0, the joint at s = 0 is the
        // first main-span station (never duplicated).
        for (int j = 0; j < nR0; ++j) {
            const float s = -res.rampStartLength +
                            res.rampStartLength * static_cast<float>(j) /
                                static_cast<float>(nR0);
            const float fy = y0 * (1.0f + s / res.rampStartLength);
            Station station{};
            station.centre = Vector3{res.s0[0] + fwd0.x * s, fy,
                                     res.s0[2] + fwd0.z * s};
            station.lateral = lat0;
            station.arc = res.rampStartLength + s;
            st.push_back(station);
        }
        // Main span.
        for (int i = 0; i <= nSeg; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(nSeg);
            Station station{};
            station.centre = Vector3{res.s0[0] + dx * t, deckY(t),
                                     res.s0[2] + dz * t};
            station.lateral = latMain;
            station.arc = res.rampStartLength + t * planLen;
            st.push_back(station);
        }
        // End ramp: the last station is exactly at grade 0.
        for (int j = 0; j < nR1; ++j) {
            const float s = res.rampEndLength * static_cast<float>(j + 1) /
                            static_cast<float>(nR1);
            const float fy = y1 * (1.0f - s / res.rampEndLength);
            Station station{};
            station.centre = Vector3{res.s1[0] + fwd1.x * s, fy,
                                     res.s1[2] + fwd1.z * s};
            station.lateral = lat1;
            station.arc = res.rampStartLength + planLen + s;
            st.push_back(station);
        }

        BridgeMeshData& m = res.lod[lod];
        m.Clear();

        const std::size_t n = st.size();
        for (std::size_t i = 0; i + 1 < n; ++i) {
            const Station& A = st[i];
            const Station& B = st[i + 1];
            const Vector3 fwd = B.centre - A.centre;
            const float segLen = Length(fwd);
            if (segLen < 1.0e-4f) continue;

            const Vector3 cLA = A.centre - A.lateral * hw;
            const Vector3 cRA = A.centre + A.lateral * hw;
            const Vector3 cLB = B.centre - B.lateral * hw;
            const Vector3 cRB = B.centre + B.lateral * hw;
            const Vector3 bA = A.centre - Vector3{0.0f, p.deckThickness, 0.0f};
            const Vector3 bB = B.centre - Vector3{0.0f, p.deckThickness, 0.0f};
            const Vector3 bLA = bA - A.lateral * hw;
            const Vector3 bRA = bA + A.lateral * hw;
            const Vector3 bLB = bB - B.lateral * hw;
            const Vector3 bRB = bB + B.lateral * hw;

            // Top surface (two strips), normal +Y-ish: cross(fwd, lat).
            EmitQuad(m, (cLA + A.centre + cLB + B.centre) * 0.25f, A.lateral * hw,
                     fwd, deckTop, hw, segLen);
            EmitQuad(m, (A.centre + cRA + B.centre + cRB) * 0.25f, A.lateral * hw,
                     fwd, deckTop, hw, segLen);
            // Bottom surface, normal -Y: cross(lat, fwd).
            EmitQuad(m, (bLA + bA + bLB + bB) * 0.25f, fwd, A.lateral * hw,
                     deckSide, segLen, hw);
            EmitQuad(m, (bA + bRA + bB + bRB) * 0.25f, fwd, A.lateral * hw,
                     deckSide, segLen, hw);
            // Side skirts: left normal -lat, right normal +lat.
            EmitQuad(m, (bLA + cLA + bLB + cLB) * 0.25f,
                     Vector3{0.0f, p.deckThickness, 0.0f}, fwd, deckSide, segLen,
                     p.deckThickness);
            EmitQuad(m, (bRA + cRA + bRB + cRB) * 0.25f, fwd,
                     Vector3{0.0f, p.deckThickness, 0.0f}, deckSide, segLen,
                     p.deckThickness);

            // Parapet railings on both edges.
            if (p.railings) {
                const float rth = kBridgeRailingThickness;
                const float rh = kBridgeRailingHeight;
                const Vector3 latAvg = A.lateral;
                for (int edge = 0; edge < 2; ++edge) {
                    const Vector3 eA = (edge == 0) ? cLA : cRA;
                    const Vector3 eB = (edge == 0) ? cLB : cRB;
                    const Vector3 outDir = (edge == 0) ? latAvg * -1.0f : latAvg;
                    // Outer face: normal -lat (left) / +lat (right).
                    if (edge == 0) {
                        EmitQuad(m, (eA + eB) * 0.5f + outDir * (rth * 0.5f) +
                                        Vector3{0.0f, rh * 0.5f, 0.0f},
                                 Vector3{0.0f, rh, 0.0f}, fwd, railingCol, segLen,
                                 rh);
                    } else {
                        EmitQuad(m, (eA + eB) * 0.5f + outDir * (rth * 0.5f) +
                                        Vector3{0.0f, rh * 0.5f, 0.0f},
                                 fwd, Vector3{0.0f, rh, 0.0f}, railingCol, segLen,
                                 rh);
                    }
                    // Inner face (toward the deck).
                    if (edge == 0) {
                        EmitQuad(m, (eA + eB) * 0.5f - outDir * (rth * 0.5f) +
                                        Vector3{0.0f, rh * 0.5f, 0.0f},
                                 fwd, Vector3{0.0f, rh, 0.0f}, railingCol, segLen,
                                 rh);
                    } else {
                        EmitQuad(m, (eA + eB) * 0.5f - outDir * (rth * 0.5f) +
                                        Vector3{0.0f, rh * 0.5f, 0.0f},
                                 Vector3{0.0f, rh, 0.0f}, fwd, railingCol, segLen,
                                 rh);
                    }
                    // Top cap, normal +Y.
                    EmitQuad(m, (eA + eB) * 0.5f + Vector3{0.0f, rh, 0.0f},
                             latAvg * rth, fwd, railingCol, rth, segLen);
                }
            }
        }

        // LOD0 railing posts: proud dark quads every ~4 m of arc (emitted once
        // per station, outside the segment loop).
        if (p.railings && lod == 0) {
            for (std::size_t k = 0; k < n; ++k) {
                const int phase0 = static_cast<int>(st[k].arc / 4.0f);
                const int phase1 = (k == 0)
                                       ? phase0
                                       : static_cast<int>(st[k - 1].arc / 4.0f);
                if (k != 0 && phase0 == phase1) continue;
                const Station& S = st[k];
                const Vector3 fwdK = (k + 1 < n) ? st[k + 1].centre - S.centre
                                                 : S.centre - st[k - 1].centre;
                const Vector3 fwdU = Normalize(fwdK, {0.0f, 0.0f, 1.0f}) * 0.16f;
                const float hJitter =
                    1.0f + 0.1f * HashToFloat01(HashCombine(
                                      p.seed, static_cast<std::uint32_t>(k) * 7u + 1u));
                const Vector3 edge = S.centre - S.lateral * hw;
                EmitQuad(m, edge + Vector3{0.0f, kBridgeRailingHeight * 0.5f * hJitter,
                                           0.0f} -
                                S.lateral * 0.03f,
                         Vector3{0.0f, kBridgeRailingHeight * hJitter, 0.0f}, fwdU,
                         cableCol, 0.16f, kBridgeRailingHeight * hJitter);
                const Vector3 edgeR = S.centre + S.lateral * hw;
                EmitQuad(m, edgeR + Vector3{0.0f, kBridgeRailingHeight * 0.5f * hJitter,
                                            0.0f} +
                                S.lateral * 0.03f,
                         fwdU, Vector3{0.0f, kBridgeRailingHeight * hJitter, 0.0f},
                         cableCol, 0.16f, kBridgeRailingHeight * hJitter);
            }
        }

        // Substructure.
        if (p.style == BridgeStyle::BeamGirder) {
            const int nPyl = p.pylons > 0
                                 ? p.pylons
                                 : std::clamp(static_cast<int>(planLen / 30.0f + 0.5f), 1, 6);
            for (int i = 1; i <= nPyl; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(nPyl + 1);
                const float topY = deckY(t) - p.deckThickness;
                if (topY < 0.5f) continue;
                const Vector3 base{res.s0[0] + dx * t, 0.0f, res.s0[2] + dz * t};
                const float off = hw - 1.0f;
                for (int s2 = -1; s2 <= 1; s2 += 2) {
                    const Vector3 colCentre =
                        base + latMain * (off * static_cast<float>(s2));
                    EmitBox(m, Vector3{colCentre.x, topY * 0.5f, colCentre.z},
                            latMain * 0.6f, Vector3{0.0f, topY * 0.5f, 0.0f},
                            chord * 0.6f, pylonCol);
                }
                // Cap beam under the deck.
                EmitBox(m, Vector3{base.x, topY - 0.45f, base.z}, latMain * hw,
                        Vector3{0.0f, 0.45f, 0.0f}, chord * 0.8f, pylonCol);
            }
        } else {  // CableStayed
            const float towerH = std::clamp(planLen * 0.18f, 8.0f, 34.0f);
            const float towerT[2] = {planLen < 40.0f ? 0.5f : 0.3f,
                                     planLen < 40.0f ? -1.0f : 0.7f};
            for (int ti = 0; ti < 2; ++ti) {
                if (towerT[ti] < 0.0f) continue;
                const float t = towerT[ti];
                const Vector3 base{res.s0[0] + dx * t, 0.0f, res.s0[2] + dz * t};
                const float pierH = std::max(deckY(t) - p.deckThickness, 0.5f);
                EmitBox(m, Vector3{base.x, pierH * 0.5f, base.z}, latMain * 1.3f,
                        Vector3{0.0f, pierH * 0.5f, 0.0f}, chord * 1.3f, pylonCol);
                EmitTaperedMast(m, base, latMain, chord, 1.1f, 1.1f, 0.6f, 0.6f,
                                deckY(t) + towerH, pylonCol);
                // Stay cables fanning from the mast top to deck anchors.
                const Vector3 top{base.x, deckY(t) + towerH * 0.92f, base.z};
                for (int k = 1; k <= 4; ++k) {
                    for (int sgn = -1; sgn <= 1; sgn += 2) {
                        const float ta = std::clamp(
                            t + static_cast<float>(sgn * k) * 0.085f, 0.02f, 0.98f);
                        const Vector3 anchor{res.s0[0] + dx * ta, deckY(ta),
                                             res.s0[2] + dz * ta};
                        const Vector3 d = top - anchor;
                        const Vector3 perp =
                            Normalize(Vector3{-d.z, 0.0f, d.x}, {0.0f, 0.0f, 1.0f});
                        const Vector3 centre = (anchor + top) * 0.5f;
                        EmitQuad(m, centre, d, perp * 0.14f, cableCol, Length(d),
                                 0.14f);
                        EmitQuad(m, centre, d, Vector3{0.0f, 0.14f, 0.0f}, cableCol,
                                 Length(d), 0.14f);
                    }
                }
            }
        }
    }

    return res;
}

}  // namespace ag3d::pcg::v22
