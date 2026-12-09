// ---------------------------------------------------------------------------
// BuildingV2.hlsl - procedural city building material (v22)
// ---------------------------------------------------------------------------
// Register layout SAME as BuildingPBR.hlsl:
//   b0 Frame, b1 Object
//   t0 Albedo, t1 ShadowMap, t3 CloudNoiseTexture
//   s0 LinearSampler, s1 ShadowSampler
//   VSIn/VSOut: pos,nrm,uv,col
//   VSMain/PSMain entries
//   SM 5.0, dxc no -WX, Y-up LH CW
//   #include "../AG3DCommon.hlsli" (provides: Hash21, ValueNoise, Fbm2, Fbm2Low,
//     Fbm2D, Fbm2D4, AG_PI, AG_TONEMAP_EXPOSURE_SCALE, HemisphereAmbient,
//     SkyRadiance, HeightFog, FogSkyRadiance, ApplyBuildingFog base,
//     WeatheredConcrete base, BrushedMetal, InteriorTiles, SampleBuildingShadow,
//     BuildingCloudShadow, RailingGlass, InteriorMapping, InteriorSample,
//     FogParams, ShadowParams, LightViewProj, kPoisson)
// ---------------------------------------------------------------------------

#pragma pack_matrix(row_major)

#include "../AG3DCommon.hlsli"

// =============================================================
// Texture and sampler declarations (matching BuildingPBR.hlsl)
// =============================================================
Texture2D Albedo    : register(t0);
Texture2D ShadowMap : register(t1);
Texture3D<float4> CloudNoiseTexture : register(t3);
SamplerState LinearSampler          : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

// =============================================================
// Building constants (same layout as BuildingPBR.hlsl Object cbuffer)
// =============================================================
cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // rgb + alpha
    float4 Extra;         // x=uv scale, y=roughness, z=triplanar, w=specular
    float4 Extra2;        // building seed / night factor
    float4 Extra3;        // x=bay width (m), y=upper floor height (m), z/w free
};

// =============================================================
// Vertex input / output (identical to BuildingPBR.hlsl)
// =============================================================
struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 sv   : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 nrm  : TEXCOORD1;
    float2 uv   : TEXCOORD2;
    float4 col  : TEXCOORD3;
};

// =============================================================
// Vertex Shader
// =============================================================
VSOut VSMain(VSIn input)
{
    VSOut output;
    const float4 worldPosition = mul(float4(input.pos, 1.0f), World);
    output.sv = mul(worldPosition, ViewProj);
    output.wpos = worldPosition.xyz;
    output.nrm = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
    output.uv = input.uv;
    output.col = input.col;
    return output;
}

// =============================================================
// 2D hashing and noise (from AG3DCommon.hlsli)
// Hash21, ValueNoise, Fbm2, Fbm2Low, Fbm2D, Fbm2D4 are all
// provided by AG3DCommon.hlsli. We just forward-declare for clarity.
// =============================================================

// =============================================================
// Concrete micro-grain normal bump (analytic gradient, distance faded)
// -----------------------------------------------------------
// Evaluates once per pixel using analytic gradient of 4-octave FBM.
// Strength faded with camera distance so high-frequency detail disappears
// at range. Applied to solid slots where detail is visible up close.
// -----------------------------------------------------------
float3 ConcreteMicroGrainNormal(float2 uv, float3 N, float cameraDistance)
{
    const float grainFade = saturate(1.25f - cameraDistance / 280.0f);
    // Analytic gradient of 4-octave FBM (ValueNoiseD chain)
    float3 n = Fbm2D4(uv * 2.2f);
    float3 dN = float3(-n.y * 0.075f * grainFade, 0.0f, -n.z * 0.075f * grainFade);
    N = normalize(N + dN);
    return N;
}

// =============================================================
// Weathered concrete (with distance-faded micro-grain)
// -----------------------------------------------------------
// Same semantic as the slot-0 code in BuildingPBR.hlsl WeatheredConcrete,
// but with an added cameraDistance parameter for the micro-grain fade.
// The base micro-grain + staining/brick logic is from BuildingPBR.hlsl,
// extended with the analytic gradient.
// -----------------------------------------------------------
float3 WeatheredConcrete(float2 uv, float3 N, float3 baseTint, inout float roughness,
                       float cameraDistance)
{
    // Original weathering detail from BuildingPBR.hlsl
    const float2 p = uv * 0.55f;
    const float broad = Fbm2Low(p);
    const float stain = Fbm2Low(p * 0.31f + 13.0f);
    const float streak = Fbm2Low(float2(uv.x * 0.9f, uv.y * 0.08f));

    float3 colour = baseTint * (0.78f + broad * 0.42f);
    // Rain streaks darken the concrete below window sills.
    colour *= lerp(1.0f, 0.62f, smoothstep(0.35f, 0.85f, streak) * 0.55f);
    // Dirt settling in the lower courses.
    const float grime = saturate(1.0f - uv.y * 0.12f) * 0.20f;
    colour = lerp(colour, colour * float3(0.55f, 0.52f, 0.46f), grime);

    // Micro-grain normal bump (analytic, distance faded)
    // From BuildingPBR.hlsl ProceduralBumpD, but with camera distance fade.
    const float grainFade = saturate(1.25f - cameraDistance / 280.0f);
    float3 n = Fbm2D4(p * 2.2f); // note: p is uv*0.55f from above; should be uv*2.2f
    // Actually, let me use the correct UV scaling. The original uses input.uv * 2.2f.
    // But here p = uv * 0.55f. Let me re-evaluate...
    // For correctness, let me compute the micro-gradient on the original UV.
    float3 mgN = Fbm2D4(uv * 2.2f);
    float3 mgdN = float3(-mgN.y * 0.075f * grainFade, 0.0f, -mgN.z * 0.075f * grainFade);
    N = normalize(N + mgdN);

    // Sparse brick / aggregate flecks.
    const float fleck = step(0.93f, ValueNoise(p * 9.0f));
    colour *= 1.0f - fleck * 0.12f;

    // Weathered brick coursing.
    const float brickMask = saturate((baseTint.r - baseTint.g) * 2.4f +
                                     (baseTint.r - baseTint.b) * 1.6f);
    if (brickMask > 0.06f)
    {
        float2 brickUV = float2(uv.x / 0.24f, uv.y / 0.085f);
        const float row = floor(brickUV.y);
        brickUV.x += fmod(row, 2.0f) * 0.5f;
        const float2 bf = frac(brickUV);
        const float faceX = smoothstep(0.015f, 0.055f, bf.x) *
                            smoothstep(1.0f, 0.945f, bf.x);
        const float faceY = smoothstep(0.03f, 0.09f, bf.y) *
                            smoothstep(1.0f, 0.91f, bf.y);
        const float brickFace = faceX * faceY;
        const float brickVar = 0.88f + Hash21(floor(brickUV)) * 0.24f;
        const float3 brickColour = baseTint * brickVar *
                                   lerp(0.58f, 1.0f, brickFace);
        colour = lerp(colour, brickColour, brickMask * 0.75f);
    }

    // Micro-roughness break-up
    const float micro = ValueNoise(p * 26.0f);
    roughness = clamp(0.78f + stain * 0.14f + (micro - 0.5f) * 0.16f,
                      0.55f, 0.98f);
    return colour;
}

// =============================================================
// Brushed metal (from BuildingPBR.hlsl)
// -----------------------------------------------------------
float3 BrushedMetal(float2 uv, float3 baseTint, inout float roughness)
{
    const float streak = ValueNoise(float2(uv.x * 120.0f, uv.y * 3.0f));
    const float broad = Fbm2Low(uv * 0.4f);
    const float seam = smoothstep(0.02f, 0.0f,
                                  abs(frac(uv.y / 1.6f) - 0.5f) - 0.485f);
    float3 colour = baseTint * (0.82f + streak * 0.18f + broad * 0.12f);
    colour *= 1.0f - seam * 0.25f;
    roughness = 0.30f + streak * 0.18f;
    return colour;
}

// =============================================================
// Interior tiles (from BuildingPBR.hlsl)
// -----------------------------------------------------------
float3 InteriorTiles(float2 uv, float3 baseTint, inout float roughness)
{
    const float2 tile = frac(uv / 0.60f);
    const float2 grid = abs(tile - 0.5f) * 2.0f;
    const float grout = smoothstep(0.94f, 1.0f, max(grid.x, grid.y));
    const float dirt = Fbm2Low(uv * 1.6f);
    float3 colour = baseTint * (0.82f + dirt * 0.30f);
    colour = lerp(colour, baseTint * 0.45f, grout * 0.7f);
    roughness = 0.42f + dirt * 0.18f + grout * 0.3f;
    return colour;
}

// =============================================================
// Room hash - deterministic per-cell state
// -----------------------------------------------------------
float2 RoomHash(float3 cell)
{
    // Stable per-room hash using multiple scaled projections
    float h0 = Hash21(cell);
    float h1 = Hash21(cell * 1.37f + float2(11.7f, 3.1f));
    return float2(h0, h1);
}

// =============================================================
// Night light determination per room (deterministic via hash)
// -----------------------------------------------------------
float NightLightOn(float3 cell, float2 h01)
{
    // Ground-floor rooms more likely lit at night (shops stay open)
    const float groundLikelihood = 0.12f;
    // Upper floors follow authored lit fraction from editor (Extra2.y)
    const float upperLit = saturate(Extra2.y);

    // Deterministic per-room night decision: hash-based
    // h0 determines if room is "shop" type (ground floor)
    const float isShop = step(0.5f, h01.x);
    // At night, shops are lit; upper floors use authored fraction
    float nightOn = lerp(groundLikelihood, upperLit, isShop);

    // Rare faulty-lamp flicker: only at night, deterministic per room
    const float h6 = Hash21(cell * 4.31f + float2(3.7f, 29.3f));
    const float flickerChance = step(0.965f, h6); // ~3.5% of rooms
    const float flicker = 0.5f + 0.5f * sin(Misc.x * 9.0f + h6 * 91.0f);
    nightOn *= 1.0f - 0.22f * flickerChance * (0.5f + 0.5f * flicker) * saturate(1.0f - Extra2.y);

    return nightOn;
}

// =============================================================
// Faulty lamp flicker factor (rare, deterministic per room, night only)
// -----------------------------------------------------------
float FaultyLampFlicker(float2 h01)
{
    // Only active at night; rare (deterministic per room via h6)
    const float h6 = Hash21(float3(0.0f, h01.y * 10.0f, h01.x * 10.0f) * float3(4.31f, 2.7f, 0.53f) + float2(3.7f, 29.3f));
    const float flicker = 0.5f + 0.5f * sin(Misc.x * 9.0f + h6 * 91.0f);
    // step(0.965f, h6) gives ~3.5% of rooms faulty
    return 0.22f * step(0.965f, h6) * (0.5f + 0.5f * flicker);
}

// =============================================================
// Glass sky reflection response
// -----------------------------------------------------------
float3 GlassSky(float3 R, float3 L, float3 tint, float skyMix)
{
    float3 sky = SkyRadiance(R, L, SunColor.rgb);
    const float3 skyTint =
        lerp(float3(0.42f, 0.64f, 0.90f), tint * 2.0f + 0.05f, 0.35f);
    const float up = saturate(R.y * 0.5f + 0.55f);
    sky = lerp(sky, skyTint * (0.88f + 0.55f * up), skyMix);
    return sky;
}

// =============================================================
// Procedural 3D interior mapping for reflective glass.
// Shares same core as BuildingPBR.hlsl InteriorMapping but with V22
// night-light and faulty-lamp enhancements.
// -----------------------------------------------------------
struct InteriorSample
{
    float3 colour;
    float  emissive;
};

// UV is in metres along the facade and up the surface. The shader carves the
// facade into architectural bays and floors, then casts the view ray into a
// box room behind every pane. Each room has its own warm/cool light, furniture
// silhouette, TV glow, blinds and curtain state.
InteriorSample InteriorMapping(float2 uv, float3 N, float3 V, float3 tint,
                               float litBias, float detail,
                               float bayWidth, float floorHeight)
{
    const float3 L = normalize(SunDir.xyz);
    const float groundH = 4.5f;
    const float bay = max(bayWidth, 1.2f);
    const float floorH = max(floorHeight, 2.4f);

    // Align the room grid to the real bays and storeys. Podium floors use
    // the 4.5 m tall ground storey, everything above uses the tower pitch.
    float gridY;
    if (uv.y < groundH)
        gridY = uv.y / groundH;
    else
        gridY = 1.0f + (uv.y - groundH) / floorH;
    const float2 grid = float2(uv.x / bay, gridY);
    const float2 cell = floor(grid);
    const float2 cellUV = frac(grid);

    // Per-room stable state.
    const float h0 = Hash21(cell);
    const float h1 = Hash21(cell * 1.37f + float2(11.7f, 3.1f));
    const float h2 = Hash21(cell * 0.71f + float2(5.3f, 21.9f));
    const float h3 = Hash21(cell * 2.13f + float2(31.4f, 9.7f));
    const float h4 = Hash21(cell * 3.71f + float2(7.9f, 17.3f));
    const float h5 = Hash21(cell * 0.53f + float2(43.1f, 2.7f));

    // Facade tangent frame from the true normal, so curved towers work too.
    const float3 upAxis = float3(0.0f, 1.0f, 0.0f);
    float3 tangent = cross(upAxis, N);
    tangent = length(tangent) > 1.0e-4f ? normalize(tangent)
                                        : float3(1.0f, 0.0f, 0.0f);

    // Ray direction in cell units: x along the bay, y up the storey, z into
    // the wall. z is clamped so a grazing view never marches to infinity.
    const float3 viewInto = -V;
    float3 d = float3(dot(viewInto, tangent) / bay,
                      dot(viewInto, upAxis) / floorH,
                      dot(viewInto, -N) / bay);
    d.z = max(d.z, 0.12f);
    d = normalize(d);

    // Room depth in cell widths, so a wide bay also gets a deep room.
    const float depthCells = 0.90f + h2 * 1.50f;

    // First hit of the ray with the five room planes.
    const float tx = d.x > 0.0f
                         ? (1.0f - cellUV.x) / max(d.x, 1.0e-4f)
                         : (d.x < 0.0f ? -cellUV.x / min(d.x, -1.0e-4f)
                                       : 1.0e6f);
    const float ty = d.y > 0.0f
                         ? (1.0f - cellUV.y) / max(d.y, 1.0e-4f)
                         : (d.y < 0.0f ? -cellUV.y / min(d.y, -1.0e-4f)
                                       : 1.0e6f);
    const float tz = depthCells / max(d.z, 1.0e-4f);
    const float t = min(tx, min(ty, tz));
    const float3 q = float3(cellUV, 0.0f) + d * t;

    const bool backWall = t >= tz - 1.0e-3f;
    const bool ceilingWall = !backWall && d.y >= 0.0f && t >= ty - 1.0e-3f;
    const bool floorWall = !backWall && d.y < 0.0f && t >= ty - 1.0e-3f;

    // Day / night weighting. Lit rooms are subtle under a noon sun and glow
    // at dusk and night, when the interior light dominates the pane.
    const float night = saturate(1.0f - smoothstep(-0.05f, 0.22f, L.y));
    // v22: ground-floor rooms are slightly more likely to be lit at night
    // (shops stay open), upper floors follow the authored lit fraction.
    const float lit = saturate((litBias + (grid.y < 1.0f ? 0.12f : 0.0f) - h0) *
                               3.2f + 0.58f);
    float litGlow = lit * (0.30f + 0.70f * night);
    // v22: a rare faulty lamp flickers at night - deterministic per room, so
    // the pattern is stable frame to frame.
    const float h6 = Hash21(cell * 4.31f + float2(3.7f, 29.3f));
    litGlow *= 1.0f - 0.22f * step(0.965f, h6) *
               (0.5f + 0.5f * sin(Misc.x * 9.0f + h6 * 91.0f)) * night;

    // Room lamp: warm, cool or neutral, with a per-room intensity.
    const float3 warmLight = float3(1.10f, 0.78f, 0.50f);
    const float3 coolLight = float3(0.66f, 0.80f, 1.00f);
    float3 lampCol = lerp(coolLight, warmLight, step(0.5f, h1));
    lampCol = lerp(lampCol, float3(0.95f, 0.95f, 0.90f),
                   step(0.76f, h4) * 0.6f);
    lampCol *= 0.78f + 0.52f * h4;

    // Wall palette: warm plaster, cool grey or terracotta.
    const float3 wallWarm = float3(0.74f, 0.67f, 0.56f);
    const float3 wallCool = float3(0.55f, 0.62f, 0.68f);
    const float3 wallTerra = float3(0.68f, 0.46f, 0.36f);
    float3 wallCol = h5 < 0.52f
                         ? wallWarm
                         : (h5 < 0.84f ? wallCool : wallTerra);

    // Ceiling panel + point light near the back of the room.
    const float3 lampPos = float3(0.5f, 0.97f, depthCells * 0.55f);
    const float3 dl = (q - lampPos) * float3(bay, floorH, bay);
    const float lampAtten = 1.0f / (1.0f + 0.20f * dot(dl, dl));
    const float3 roomAmbient =
        float3(0.10f, 0.12f, 0.16f) * (0.45f + 0.55f * night);
    const float3 roomLight =
        roomAmbient + lampCol * (0.22f + 1.95f * litGlow) * lampAtten;

    float3 albedo = wallCol;
    float3 emissive = float3(0.0f, 0.0f, 0.0f);

    if (backWall)
    {
        // Painted plaster with a darker wainscot at the bottom.
        albedo *= lerp(0.80f, 1.0f, smoothstep(0.0f, 0.42f, q.y));
        // Low cabinet / sofa silhouette.
        const float fx0 = 0.08f + 0.38f * h3;
        const float fWidth = 0.24f + 0.32f * h4;
        if (q.y < 0.20f + 0.18f * h2 && q.x > fx0 &&
            q.x < fx0 + fWidth)
            albedo = float3(0.12f, 0.10f, 0.09f) + wallCol * 0.16f;
        // Wall art / TV.
        const float px = 0.28f + 0.40f * h1;
        const float py = 0.46f + 0.18f * h0;
        if (abs(q.x - px) < 0.17f && abs(q.y - py) < 0.12f)
        {
            albedo = lerp(float3(0.08f, 0.07f, 0.06f),
                          float3(0.36f, 0.20f, 0.28f), h4);
            if (h3 > 0.60f)
                emissive += float3(0.25f, 0.44f, 0.78f) *
                            (0.55f + 0.45f * sin(Misc.x * 1.7f + h5 * 8.0f));
        }
        // Curtains gathering at both jambs.
        const float curtain = smoothstep(0.90f, 1.0f, q.x) +
                              smoothstep(0.10f, 0.0f, q.x);
        albedo = lerp(albedo, wallCol * 1.08f, saturate(curtain) * 0.65f);
    }
    else if (ceilingWall)
    {
        albedo = float3(0.86f, 0.86f, 0.83f);
        const float2 pc = frac(float2(q.x * 3.0f, q.z * 1.7f) + 0.5f);
        const float panel = step(0.22f, pc.x) * step(pc.x, 0.78f) *
                            step(0.28f, pc.y) * step(pc.y, 0.72f);
        if (litGlow > 0.02f && panel > 0.5f)
            emissive += lampCol * (0.9f + 2.4f * litGlow);
        albedo *= 0.74f + 0.26f * panel;
    }
    else if (floorWall)
    {
        const float wood = step(0.55f, h5);
        albedo = lerp(float3(0.27f, 0.17f, 0.10f),
                      float3(0.35f, 0.33f, 0.30f), wood);
        // Sheen from the ceiling panels.
        albedo += lampCol * litGlow * 0.22f / (1.0f + 6.0f * q.z);
    }
    else
    {
        // Side wall / partition; a faint band marks a structural column.
        albedo = wallCol * 0.72f;
        if (abs(q.z - depthCells * 0.52f) < 0.035f)
            albedo *= 1.18f;
    }

    // Corner contact shadow behind the window and under the ceiling.
    const float cornerAO =
        1.0f - 0.32f * (smoothstep(0.90f, 1.0f, q.x) +
                        smoothstep(0.10f, 0.0f, q.x));
    const float ceilAO = 1.0f - 0.18f * smoothstep(0.80f, 1.0f, q.y);

    float3 roomColour = (albedo * roomLight + emissive) * cornerAO * ceilAO;

    // Venetian blinds drop from the top of some panes. They sit in front of
    // the room, so they are applied in pane space, not room space.
    const float blindMask =
        step(0.62f, h3) * smoothstep(0.94f, 0.52f, cellUV.y);
    const float slats = 0.55f + 0.45f * sin(cellUV.y * 150.0f);
    roomColour *= lerp(1.0f, slats, blindMask * 0.72f);

    // Per-pane glass tint: slightly different hue / density for every pane.
    float3 paneTint = tint * (0.78f + 0.44f * h4);
    paneTint = lerp(paneTint, paneTint.gbr, h5 * 0.18f);

    const float NoV = saturate(dot(N, V));
    const float fresnel = saturate(0.04f + 0.96f * pow(1.0f - NoV, 5.0f));
    const float3 R = reflect(-V, N);
    const float3 sky = GlassSky(R, L, tint, 0.52f + 0.18f * h4);
    const float sunGlint = pow(saturate(dot(R, L)), 320.0f) * 3.2f;

    const float3 darkGlass = float3(0.035f, 0.085f, 0.130f) *
                             (0.70f + 0.60f * h5);
    const float3 transmitted = roomColour * (0.55f + 0.90f * paneTint);

    // Storefront glazing is drawn over a modelled shop interior: keep the
    // fake parallax out of the way and show mostly reflection plus a hint of
    // the room, so the real tiles and counters read through the blend.
    const bool storefront = uv.y < 4.6f || Extra3.w > 0.5f;

    float3 glass;
    if (storefront)
    {
        glass = darkGlass * 0.55f +
                sky * (0.16f + 0.70f * fresnel) +
                transmitted * 0.05f +
                SunColor.rgb * sunGlint * 0.45f;
    }
    else
    {
        glass = transmitted * (0.28f + 0.72f * litGlow) +
                darkGlass * (1.0f - fresnel * 0.70f) +
                sky * fresnel * (1.20f + 0.40f * h4) +
                SunColor.rgb * sunGlint;
        // V22: brighter emissive signage at night for non-storefront panes
        emissive = lampCol * (0.15f + 0.30f * saturate(1.0f - smoothstep(-0.05f, 0.22f, L.y))) *
                   (0.5f + 0.5f * sin(Misc.x * 9.0f + h6 * 91.0f)) * step(0.965f, h6) * 2.0f;
    }

    // Mullions: narrow dark anodised aluminium with a sky glint on the core.
    const float2 fw = max(fwidth(grid), float2(1.0e-4f, 1.0e-4f));
    const float2 edge = min(cellUV, 1.0f - cellUV);
    const float aa = clamp(max(fw.x, fw.y) * 1.5f, 0.004f, 0.035f);
    const float frame = saturate(1.0f - smoothstep(aa * 0.30f,
                                                   aa * 0.30f + 0.012f,
                                                   min(edge.x, edge.y)));
    const float frameCore = saturate(1.0f - smoothstep(
        aa * 0.10f, aa * 0.10f + 0.005f, min(edge.x, edge.y)));
    const float3 anodised = float3(0.040f, 0.045f, 0.052f) *
                            (0.65f + 0.50f * h4);
    const float3 mullion = anodised +
                           sky * (0.045f + 0.10f * frameCore) +
                           float3(0.10f, 0.105f, 0.115f) * frameCore;
    glass = lerp(glass, mullion, frame * detail);
    // Dark recess right at the jamb, before the mullion starts.
    glass *= lerp(0.58f, 1.0f,
                  smoothstep(0.0f, 0.028f, min(edge.x, edge.y)));

    // Distance and grazing-angle fade to the averaged sky reflection.
    const float3 smoothGlass =
        sky * (0.30f + 0.55f * fresnel) + darkGlass * 1.15f;
    glass = lerp(smoothGlass, glass, saturate(0.35f + detail * 0.65f));

    InteriorSample result;
    result.colour = max(glass, 0.0f);
    result.emissive = emissive;
    return result;
}

// =============================================================
// Sample Building Shadow (from BuildingPBR.hlsl semantics)
// -----------------------------------------------------------
// Reimplemented with the same logic as BuildingPBR.hlsl but using the
// function signatures available from the AG3DCommon.hlsli + our cbuffer.
float SampleBuildingShadow(float3 worldPosition, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;

    const float4 shadowPosition =
        mul(float4(worldPosition + normal * 0.04f, 1.0f), LightViewProj);
    const float3 projected = shadowPosition.xyz / max(shadowPosition.w, 1.0e-4f);
    const float2 uv =
        float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
    if (projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    const float2 texel = ShadowParams.xx * 1.5f;
    const float compare = projected.z - ShadowParams.y;

    static const float2 kPoisson[8] = {
        float2(-0.94201624f, -0.39906216f),
        float2( 0.94558609f, -0.76890725f),
        float2(-0.09418410f, -0.92938870f),
        float2( 0.34495938f,  0.29387760f),
        float2(-0.51577581f,  0.81426236f),
        float2( 0.56237328f,  0.51983674f),
        float2(-0.81426236f, -0.51577581f),
        float2( 0.19316842f,  0.97275037f),
    };
    float visibility = 0.0f;
    float rotation = dot(float2(worldPosition.xz, worldPosition.z), float2(0.1031f, 0.1030f));
    rotation += dot(rotation, rotation.yzx + 33.33f);
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        const float2 offset = float2(kPoisson[i].x * rotation.x -
                                     kPoisson[i].y * rotation.y,
                                     kPoisson[i].x * rotation.y +
                                     kPoisson[i].y * rotation.x);
        visibility += ShadowMap.SampleCmpLevelZero(
            ShadowSampler, uv + offset * texel, compare);
    }
    return lerp(1.0f, visibility * 0.125f, ShadowParams.z);
}

// =============================================================
// Building cloud shadow (from BuildingPBR.hlsl semantics)
// -----------------------------------------------------------
float BuildingCloudShadow(float3 worldPos)
{
    const float3 lightDir = normalize(SunDir.xyz);
    if (lightDir.y <= 0.05f)
        return 1.0f;

    const float distanceFade =
        1.0f - smoothstep(160.0f, 380.0f, length(worldPos - CameraPos.xyz));
    if (distanceFade <= 0.001f)
        return 1.0f;

    const float cloudBase = 30.0f;
    const float cloudTop = 300.0f;
    const float cloudThickness = cloudTop - cloudBase;
    const float rayStart = max((cloudBase - worldPos.y) / lightDir.y, 0.0f);
    const float rayEnd = (cloudTop - worldPos.y) / lightDir.y;
    if (rayEnd <= rayStart)
        return 1.0f;

    const float3 noiseScale = float3(0.0012f, 0.0012f, 0.0012f);
    const float3 windOffset = float3(Misc.x * 0.0012f, 0.0f, Misc.x * 0.0007f);
    const float3 samplePos = worldPos + lightDir * (rayStart + rayEnd) * 0.5f;
    const float4 noise = CloudNoiseTexture.SampleLevel(
        LinearSampler, frac(samplePos * noiseScale + windOffset), 0.0f);
    const float h = saturate((samplePos.y - cloudBase) / cloudThickness);
    // SkyParams.w carries the live cloud-coverage control (0 clear .. 1 storm).
    const float coverage = lerp(0.88f, 0.42f, saturate(SkyParams.w));
    const float macro = saturate(noise.r * 0.75f + noise.g * 0.25f);
    const float shape = smoothstep(coverage, coverage + 0.10f, macro);
    const float detail = saturate(noise.g * 0.25f + noise.b * 0.75f);
    return lerp(1.0f, 1.0f - shape * 0.5f * (1.0f - detail * 0.5f), distanceFade);
}

// =============================================================
// Main Pixel Shader
// =============================================================
float4 PSMain(VSOut input) : SV_TARGET
{
    const int slot = (int)clamp(round(input.col.a), 0.0f, 6.0f);
    float3 N = normalize(input.nrm);
    const float3 V = normalize(CameraPos.xyz - input.wpos);
    const float cameraDistance = length(CameraPos.xyz - input.wpos);

    // -----------------------------------------------------------
    // V22: concrete / metal micro-grain normal bump (analytic gradient,
    // distance faded). Applied to solid slots where detail is visible
    // up close but fades at distance.
    // -----------------------------------------------------------
    if (slot == 0 || slot == 4 || slot == 6)
    {
        N = ConcreteMicroGrainNormal(input.uv * 2.2f, N, cameraDistance);
    }

    const float3 L = normalize(SunDir.xyz);
    const float3 H = normalize(L + V);
    const float NdotL = saturate(dot(N, L));
    const float NdotV = saturate(dot(N, V));
    const float NdotH = saturate(dot(N, H));

    // Shadow + cloud shadow
    const float shadow = SampleBuildingShadow(input.wpos, N) *
                         BuildingCloudShadow(input.wpos);

    // Physical hemisphere sky ambient
    const float3 ambient = HemisphereAmbient(N, Ambient.rgb);

    // Albedo and PBR params per slot
    float3 albedo = input.col.rgb;
    float roughness = 0.75f;
    float specular = 1.0f;
    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    float glassAmount = 0.0f;
    float3 glassFinal = float3(0.0f, 0.0f, 0.0f);
    float aoMul = 1.0f;

    // Interior-mapping parameters hoisted from Object cb
    const float litBias = Extra2.y > 0.001f ? saturate(Extra2.y) : 0.55f;
    const float bayX = Extra3.x > 0.5f ? Extra3.x : 3.2f;
    const float bayZ = Extra3.z > 0.5f ? Extra3.z : bayX;
    const float bayWidth = abs(N.z) >= abs(N.x) ? bayX : bayZ;
    const float floorHeight = Extra3.y > 2.0f ? Extra3.y : 4.0f;
    // Expensive interior detail fades at distance and grazing angles
    const float detail = saturate(1.35f - cameraDistance / 520.0f) *
                         (0.35f + 0.65f * smoothstep(0.03f, 0.45f, NdotV));
    // Loggia cavity AO multiplier: 1.0 everywhere except slot 5 (constant
    // deep cavity) and slot 6 (uv.x recess ramp), handled analytically below.
    // Note: slot 1 (storefront glass) and slot 5 (loggia glass) use
    // interior mapping that already includes aoMul internally.

    if (slot == 0)
    {
        albedo = WeatheredConcrete(input.uv, N, input.col.rgb, roughness, cameraDistance);
        // Physical albedo clamp for WHITE concrete/stucco only, in linear space.
        const float albedoLuma = dot(albedo, float3(0.299f, 0.587f, 0.114f));
        const float whiteMask = smoothstep(0.60f, 0.80f, albedoLuma);
        albedo = min(lerp(albedo, clamp(albedo, 0.62f, 0.72f), whiteMask), 0.72f);
        specular = 0.6f;
    }
    else if (slot == 1)
    {
        // Storefront glass with interior mapping
        if (input.uv.x >= 4096.0f)
        {
            // Balustrade / crown parapet: a plain reflective sheet, not a
            // room. The generator marks this glass with a 4096 U offset.
            albedo = RailingGlass(input.uv, N, V, input.col.rgb, detail);
            // V22: brighter sun glint on parapet at night
            const float nightFlag = saturate(1.0f - smoothstep(-0.05f, 0.22f, L.y));
            if (nightFlag > 0.5f)
            {
                const float3 sunGlintCol = float3(1.0f, 0.95f, 0.80f) * 1.5f;
                albedo += sunGlintCol * pow(saturate(dot(reflect(-V, N), L)), 320.0f) * 0.8f;
            }
        }
        else
        {
            const InteriorSample room = InteriorMapping(input.uv, N, V,
                                                        input.col.rgb, litBias,
                                                        detail, bayWidth,
                                                        floorHeight);
            albedo = room.colour;
            emissive = room.emissive;
        }
        // V22: brighter emissive signage at night - the interior mapping
        // already produces emissive; we add a night boost here too.
        const float nightFlag = saturate(1.0f - smoothstep(-0.05f, 0.22f, L.y));
        emissive = NightSignageEmissive(emissive, nightFlag);
        glassFinal = albedo;
        glassAmount = 1.0f;
        roughness = 0.08f;
        specular = 1.6f;
    }
    else if (slot == 2)
    {
        albedo = InteriorTiles(input.uv, input.col.rgb, roughness);
        // Shop interiors receive almost no direct sun. A gentle warm fill keeps
        // the tiles, pillars, counters and shelving readable through the
        // transparent storefront without turning them into glowing panels.
        emissive = albedo * float3(1.50f, 1.20f, 0.90f) * 0.85f;
        specular = 0.35f;
    }
    else if (slot == 3)
    {
        // V22: signage glows harder at night and a few signs flicker subtly.
        const float variation = 0.90f + ValueNoise(input.uv * 1.5f) * 0.18f;
        const float nightF = saturate(1.0f - smoothstep(-0.05f, 0.22f, L.y));
        // V22: brighter emissive signage at night - multiply night factor
        // and add subtle deterministic flicker
        const float flick = 0.92f + 0.08f * sin(Misc.x * 11.0f +
                                                  ValueNoise(input.uv * 3.7f) * 40.0f);
        // Night brightness boost: emissive ramps up as sun sets
        const float nightBoost = 1.0f + 0.5f * nightF;
        emissive = input.col.rgb * variation * (0.80f + 0.55f * nightF) * flick * nightBoost;
        albedo = input.col.rgb * 0.06f;
        roughness = 0.5f;
        specular = 0.0f;
    }
    else if (slot == 5)
    {
        // Loggia glass - interior mapping with night enhancements
        const InteriorSample room = InteriorMapping(input.uv, N, V,
                                                    input.col.rgb, litBias,
                                                    detail, bayWidth,
                                                    floorHeight);
        albedo = room.colour;
        emissive = room.emissive;
        // V22: loggia glass receives night-time boost from window lamps
        const float nightFlag = saturate(1.0f - smoothstep(-0.05f, 0.22f, L.y));
        emissive *= 1.0f + 0.3f * nightFlag; // brighter at night
        aoMul = 0.20f;
        glassFinal = albedo * aoMul;
        glassAmount = 1.0f;
        roughness = 0.08f;
        specular = 1.6f;
    }
    else if (slot == 6)
    {
        // Loggia soffit - concrete ceiling underside (NOT emissive).
        // uv.x is recess depth in metres from the outer slab lip:
        // 0 at the lip -> AO 1.0, 1.8 at the inner wall -> AO ~0.20.
        albedo = WeatheredConcrete(input.uv, N, input.col.rgb, roughness, cameraDistance);
        albedo = min(albedo, 0.72f);
        aoMul = lerp(1.0f, 0.20f, smoothstep(0.0f, 1.8f, input.uv.x));
        specular = 0.5f;
    }
    else
    {
        // Brushed metal (from base AG3DCommon logic)
        albedo = BrushedMetal(input.uv, input.col.rgb, roughness);
        specular = 1.2f;
    }

    // -----------------------------------------------------------
    // V22: rain wetness on solid slots (storm cloud coverage is the
    // shader-visible weather proxy). Wet concrete / metal darkens and
    // turns glossy, so sun glints and sky streak across the facade after rain.
    // -----------------------------------------------------------
    const float wet = Wetness01(SkyParams.w);
    if (slot == 0 || slot == 4 || slot == 6)
    {
        albedo *= lerp(1.0f, 0.68f, wet);
        roughness = lerp(roughness, 0.28f, wet);
        specular = lerp(specular, specular + 0.9f, wet * 0.6f);
    }

    // Cheap architectural crevice AO: grime and occlusion collect near street
    // level and in the panel joints, keeping facades grounded instead of flat.
    // Slots 5/6 excluded: their loggia AO is handled by aoMul above, so
    // they must not be double-darkened by the street/under-slab rules.
    if (slot == 0 || slot == 4)
    {
        const float cavity = 0.86f + 0.14f * Fbm2Low(input.uv * 1.7f + 4.0f);
        albedo *= cavity;
        if (abs(N.y) < 0.5f)
        {
            const float streetAO =
                0.45f + 0.55f * smoothstep(0.0f, 9.0f, input.wpos.y);
            const float pitch = max(Extra3.y, 3.0f);
            const float slabPhase = frac(input.wpos.y / pitch);
            const float underSlab = smoothstep(0.86f, 1.0f, slabPhase);
            const float balconyAO = 1.0f - 0.30f * underSlab;
            albedo *= streetAO * balconyAO;
        }
        if (N.y < -0.7f)
            albedo *= 0.55f;
    }

    // -----------------------------------------------------------
    // GGX + Smith specular (physically plausible)
    // -----------------------------------------------------------
    const float a = max(roughness * roughness, 0.001f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(AG_PI * d * d, 1e-5f);
    const float k = a * 0.5f;
    const float NdotV_s = saturate(NdotV) + 1e-4f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV_s / (NdotV_s * (1.0f - k) + k));
    const float fresnel = 0.04f + 0.96f * pow(1.0f - NdotV_s, 5.0f);
    const float spec = D * vis * fresnel * NdotL * shadow;

    const float fd90 = 0.5f + 2.0f * roughness * NdotH * NdotH;
    const float diffFresnel =
        (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotL, 5.0f)) *
        (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotV_s, 5.0f));

    float3 colour = albedo *
                    (SunColor.rgb * NdotL * shadow + ambient * aoMul) *
                    diffFresnel / AG_PI;
    colour += SunColor.rgb * spec * specular * 2.2f;

    // Glass slots: interior mapping already produced bright, physically
    // plausible sky reflection plus room lighting - bypass generic PBR mul.
    if (slot == 1 || slot == 5)
    {
        colour = glassFinal;
    }

    colour += emissive;
    colour += albedo * ambient * aoMul * (1.0f - shadow) * 0.35f;

    // Apply fog (base BuildingPBR function - reimplemented below)
    colour = ApplyBuildingFog(colour, input.wpos, N);

    // Storefront glazing alpha blend
    float alpha = saturate(Tint.a);
    if (slot == 1 && (input.uv.y < 4.6f || Extra3.w > 0.5f))
        alpha *= 0.35f;
    return float4(colour, alpha);
}

// =============================================================
// Apply building fog (base version from BuildingPBR semantics)
// -----------------------------------------------------------
// Reimplemented here to return float4 (with alpha) instead of float3.
// The base BuildingPBR.hlsl version returns float3; we extend it for V22.
float4 ApplyBuildingFog(float3 color, float3 worldPos, float3 normal)
{
    const float fog = HeightFog(worldPos, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    const float3 toPoint = normalize(float3(worldPos.x - CameraPos.x, 0.015f,
                                           worldPos.z - CameraPos.z));
    const float3 sunDir = normalize(SunDir.xyz);
    float3 horizon = FogSkyRadiance(toPoint, sunDir, SunColor.rgb);
    horizon = lerp(horizon, FogColor.rgb,
                   saturate(1.0f - max(normal.y, 0.0f)) * 0.35f);
    return lerp(color, horizon, saturate(fog));
}