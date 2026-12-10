// ---------------------------------------------------------------------------
// OverlayV2.hlsl - editor overlay / UI v2 (Shader Model 5.0)
//
// New, standalone shader. Does not replace or patch Overlay.hlsl.
// World space: Y-up, left-handed, clockwise front faces.
// Input layout remains LineVertex-compatible:
//   float3 POSITION @ byte offset 0
//   float4 COLOR0   @ byte offset 12   (RGBA, per vertex, [0..1])
//   stride = 28 bytes
//
// Entry points: VSMain (vs_5_0), PSMain (ps_5_0).
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

// ---------------------------------------------------------------------------
// Constant buffer (register b0). Keep this layout 16-byte aligned in C++.
// ---------------------------------------------------------------------------
cbuffer OverlayV2CB : register(b0)
{
    float4x4 ViewProj;      // row-major world -> clip; XMMATRIX must be transposed for upload
    float4   CameraPos;     // xyz = camera world position, w unused
    float4   Viewport;      // x=width, y=height, z=1/width, w=1/height
    float4   PulseParams;   // x=speed, y=amount[0..1], z=phase, w=hoverBlend[0..1]
    float4   HoverColor;    // rgb=hover tint, a=hover alpha multiplier target
    float4   GridFade;      // minorStart, minorEnd, majorStart, majorEnd (world units)
    float4   LabelUVScale;  // atlas rectangle: xy=offset, zw=scale; optional
    float4   ExtraParams;   // x=lineWidthPx, y=alphaTest, z=depthBias, w=unused

    uint     Flags;         // OVERLAY_V2_FLAG_*
    uint     RenderMode;    // OVERLAY_V2_MODE_*
    uint     DepthTest;     // 0 = no shader-side scene-depth rejection, 1 = test
    uint     _Pad0;

    float    Time;          // seconds
    float    _Pad1;
    float    _Pad2;
    float    _Pad3;
};

// ---------------------------------------------------------------------------
// Render modes. All modes share per-vertex RGBA; no texture UVs are required.
// ---------------------------------------------------------------------------
#define OVERLAY_V2_MODE_SOLID              0u
#define OVERLAY_V2_MODE_SELECTION_OUTLINE  1u
#define OVERLAY_V2_MODE_HOVER              2u
#define OVERLAY_V2_MODE_GIZMO_TRANSLATE    3u
#define OVERLAY_V2_MODE_GIZMO_ROTATE       4u
#define OVERLAY_V2_MODE_GIZMO_SCALE        5u
#define OVERLAY_V2_MODE_BRUSH_CIRCLE       6u
#define OVERLAY_V2_MODE_CITY_BOUNDARY      7u
#define OVERLAY_V2_MODE_CITY_NODE_HANDLE   8u
#define OVERLAY_V2_MODE_ROAD_DRAFT         9u
#define OVERLAY_V2_MODE_GRID_MINOR         10u
#define OVERLAY_V2_MODE_GRID_MAJOR         11u
#define OVERLAY_V2_MODE_DISTANCE_LABEL     12u
#define OVERLAY_V2_MODE_LINE_AA_QUAD       13u

// ---------------------------------------------------------------------------
// Feature flags.
// ---------------------------------------------------------------------------
#define OVERLAY_V2_FLAG_DEPTH_TEST         0x00000001u
#define OVERLAY_V2_FLAG_PULSE              0x00000002u
#define OVERLAY_V2_FLAG_HOVER              0x00000004u
#define OVERLAY_V2_FLAG_ANTI_ALIAS         0x00000008u
#define OVERLAY_V2_FLAG_ALPHA_TEST         0x00000010u
#define OVERLAY_V2_FLAG_GRID_FADE          0x00000020u
#define OVERLAY_V2_FLAG_SELECTED          0x00000040u
#define OVERLAY_V2_FLAG_LABEL_ATLAS        0x00000080u  // optional future atlas sampling
#define OVERLAY_V2_FLAG_DEPTH_REVERSED     0x00000100u  // reverse-Z scene depth
#define OVERLAY_V2_FLAG_NODE_DISC          0x00000200u  // optional disc/ring in a quad

// ---------------------------------------------------------------------------
// Optional resources. Bind only when the matching flag is enabled.
//   SceneDepth : previous scene depth, read-only, same viewport and depth range.
//   LabelAtlas : optional RGBA text atlas for later DISTANCE_LABEL integration.
// ---------------------------------------------------------------------------
Texture2D    SceneDepth   : register(t0);
Texture2D    LabelAtlas   : register(t1);
SamplerState LabelSampler : register(s0); // clamp + linear recommended

// ---------------------------------------------------------------------------
// Vertex stage
// ---------------------------------------------------------------------------
struct OverlayV2VSIn
{
    float3 Position : POSITION;
    float4 Color    : COLOR0;
};

struct OverlayV2VSOut
{
    float4 Position : SV_POSITION;
    float4 Color    : COLOR0;
    float3 WorldPos : TEXCOORD0;
    float2 QuadUV   : TEXCOORD1; // synthesized per 6-vertex quad, when supplied that way
    float2 LineQ    : TEXCOORD2; // local quad coordinates for analytic line AA
};

// Convert SV_VertexID inside a six-vertex triangle-list quad:
//   [v0,v1,v2, v0,v2,v3], clockwise front faces, CullMode=NONE.
// Corners:
//   v0=(uv 0,0; lineQ 0,-1)
//   v1=(uv 1,0; lineQ 0,+1)
//   v2=(uv 1,1; lineQ 1,+1)
//   v3=(uv 0,1; lineQ 1,-1)
uint OverlayV2CornerIndex(uint vertexId)
{
    uint tri = vertexId % 6u;
    if (tri == 0u || tri == 3u) return 0u;
    if (tri == 1u)               return 1u;
    if (tri == 2u || tri == 4u)  return 2u;
    return 3u; // tri == 5
}

OverlayV2VSOut VSMain(OverlayV2VSIn input, uint vertexId : SV_VertexID)
{
    OverlayV2VSOut output;

    float4 world = float4(input.Position, 1.0f);
    output.Position = mul(world, ViewProj);
    output.Color    = input.Color; // per-vertex color + alpha, unmodified here
    output.WorldPos = input.Position;

    uint corner = OverlayV2CornerIndex(vertexId);

    if (corner == 0u)
    {
        output.QuadUV = float2(0.0f, 0.0f);
        output.LineQ  = float2(0.0f, -1.0f);
    }
    else if (corner == 1u)
    {
        output.QuadUV = float2(1.0f, 0.0f);
        output.LineQ  = float2(0.0f,  1.0f);
    }
    else if (corner == 2u)
    {
        output.QuadUV = float2(1.0f, 1.0f);
        output.LineQ  = float2(1.0f,  1.0f);
    }
    else
    {
        output.QuadUV = float2(0.0f, 1.0f);
        output.LineQ  = float2(1.0f, -1.0f);
    }

    return output;
}

// ---------------------------------------------------------------------------
// Small shading helpers
// ---------------------------------------------------------------------------
bool OverlayV2Flag(uint bit)
{
    return (Flags & bit) != 0u;
}

bool OverlayV2DepthTestEnabled()
{
    return DepthTest != 0u || OverlayV2Flag(OVERLAY_V2_FLAG_DEPTH_TEST);
}

// Analytic distance from p to segment [a,b]. Works in any 2D local space.
float OverlayV2DistanceToSegment(float2 p, float2 a, float2 b)
{
    float2 pa = p - a;
    float2 ba = b - a;
    float denom = max(dot(ba, ba), 1.0e-8f);
    float h = saturate(dot(pa, ba) / denom);
    return length(pa - ba * h);
}

// MODE_LINE_AA_QUAD local convention:
//   Q=(0,0)->(1,0) is the segment.
//   Q.y=-1/+1 are the two sides of the expanded quad.
//   Q.x=0/1 are segment ends.
// The caller expands the original segment into a quad; VS supplies Q from
// SV_VertexID when rendering six vertices per quad. Line width itself is
// applied when constructing those expanded quads.
float OverlayV2LineQuadCoverage(float2 q)
{
    float d = OverlayV2DistanceToSegment(q, float2(0.0f, 0.0f), float2(1.0f, 0.0f));
    float aa = max(fwidth(d), 1.0e-5f);

    // Smooth across the line edge at d==1. The quad must contain pixels on
    // both sides of that edge (usually a small expansion margin) for a full
    // symmetric fringe. The distance test itself remains analytic.
    float inside = 1.0f - smoothstep(1.0f - aa, 1.0f + aa, d);
    return saturate(inside);
}

float OverlayV2PulseWave()
{
    float speed = PulseParams.x;
    float phase = PulseParams.z;
    return 0.5f + 0.5f * sin(Time * speed + phase);
}

float OverlayV2PulseScale()
{
    float amount = saturate(PulseParams.y);
    float wave = OverlayV2PulseWave();
    return lerp(1.0f - amount, 1.0f + amount, wave);
}

float OverlayV2GridDistanceFade(float dist, float start, float end)
{
    end = max(end, start + 1.0e-4f);
    return 1.0f - smoothstep(start, end, dist);
}

void OverlayV2ApplySceneDepth(OverlayV2VSOut input)
{
    if (!OverlayV2DepthTestEnabled())
        return;

    // SV_Position.xy are pixel coordinates. Load avoids sampler requirements.
    int2 pixel = int2(input.Position.xy);
    float sceneDepth = SceneDepth.Load(int3(pixel, 0)).x;
    float fragmentDepth = input.Position.z;
    float bias = ExtraParams.z;

    bool occluded;
    if (OverlayV2Flag(OVERLAY_V2_FLAG_DEPTH_REVERSED))
    {
        // Reverse-Z: near=1, far=0; larger values are closer.
        occluded = sceneDepth > fragmentDepth + bias;
    }
    else
    {
        // Forward D3D12 depth: near=0, far=1; smaller values are closer.
        occluded = sceneDepth < fragmentDepth - bias;
    }

    if (occluded)
        discard;
}

// ---------------------------------------------------------------------------
// Pixel stage
// ---------------------------------------------------------------------------
float4 PSMain(OverlayV2VSOut input) : SV_TARGET
{
    uint mode = RenderMode;
    float4 color = input.Color; // preserve per-vertex color + alpha as base

    // 1) Optional shader-side scene-depth test. Normally expose this CB flag
    //    and let the matching D3D12 pipeline choose pipeline depth testing;
    //    do not enable both unless intentionally stricter occlusion is wanted.
    OverlayV2ApplySceneDepth(input);

    // 2) Pulsing selection outline / general pulse. Selection outline mode
    //    enables evaluation; PulseParams.y controls strength. FLAG_PULSE can
    //    request pulsing in any mode. Scale applies to RGBA, then output clamps.
    bool pulseEnabled =
        mode == OVERLAY_V2_MODE_SELECTION_OUTLINE ||
        OverlayV2Flag(OVERLAY_V2_FLAG_PULSE);
    if (pulseEnabled)
    {
        float pulseScale = OverlayV2PulseScale();
        color *= pulseScale;
    }

    // 3) Hover highlight. Works for hover mode, gizmos, handles, brushes,
    //    boundary/road/grid lines, or any other overlay when FLAG_HOVER is set.
    bool hoverEnabled =
        mode == OVERLAY_V2_MODE_HOVER ||
        OverlayV2Flag(OVERLAY_V2_FLAG_HOVER);
    if (hoverEnabled)
    {
        float hoverBlend = saturate(PulseParams.w);
        color.rgb = lerp(color.rgb, HoverColor.rgb, hoverBlend);
        color.a *= lerp(1.0f, HoverColor.a, hoverBlend);
    }

    // 4) Selected accent. Keeps per-vertex hue but brightens and slightly
    //    strengthens selected gizmo axes / handles / boundary nodes.
    if (OverlayV2Flag(OVERLAY_V2_FLAG_SELECTED))
    {
        color.rgb *= 1.12f;
        color.a *= 1.08f;
    }

    // 5) Gizmo modes. Geometry (translate shaft+head, rotate arc+ticks,
    //    scale shaft+box/cube/corner quads) is supplied by the editor using
    //    LineVertex packets. Per-vertex axis colors remain authoritative.
    //    Translate / rotate / scale share the low-cost overlay path; hover,
    //    selected, pulse, depth test and AA quads compose with it.

    // 6) Brush circle. Terrain / water / foliage brushes differ in per-vertex
    //    color and which world-space circle packets the editor emits. The
    //    shader provides shared hover, pulse, depth test, and AA-quad support.
    //    Brush radius and surface projection are editor responsibilities.

    // 7) City boundary + road draft polylines. Closed vs open boundary,
    //    node insertion/deletion, drag picking, and road width are editor-side.
    //    Hover / selected node tint uses the shared highlights above.
    //    Solid LineVertex packets need no special shader work.

    // Optional analytic disc + ring for draggable node handles rendered as
    // six-vertex quads. Off by default, so line-list node circles still work.
    if (mode == OVERLAY_V2_MODE_CITY_NODE_HANDLE &&
        OverlayV2Flag(OVERLAY_V2_FLAG_NODE_DISC))
    {
        float2 p = input.QuadUV * 2.0f - 1.0f;
        float r = length(p);
        float aa = max(fwidth(r), 1.0e-5f);

        float outer = 1.0f - smoothstep(1.0f - aa, 1.0f + aa, r);
        float ringInner = smoothstep(0.52f - aa, 0.52f + aa, r);
        float ringOuter = 1.0f - smoothstep(0.86f - aa, 0.86f + aa, r);
        float ring = ringInner * ringOuter;
        float discFill = outer * 0.18f;
        float shape = saturate(max(ring, discFill));
        color.a *= shape;
    }

    // 6) Distance-fading grid. Minor and major are separate draw calls /
    //    render modes, with independent distance ranges. Grid spacing and
    //    emitting which cells are minor/major remain editor responsibilities.
    if ((mode == OVERLAY_V2_MODE_GRID_MINOR ||
         mode == OVERLAY_V2_MODE_GRID_MAJOR) &&
        OverlayV2Flag(OVERLAY_V2_FLAG_GRID_FADE))
    {
        float3 toFragment = input.WorldPos - CameraPos.xyz;
        float dist = length(toFragment);

        float start;
        float end;
        if (mode == OVERLAY_V2_MODE_GRID_MINOR)
        {
            start = GridFade.x;
            end = GridFade.y;
        }
        else
        {
            start = GridFade.z;
            end = GridFade.w;
        }

        color.a *= OverlayV2GridDistanceFade(dist, start, end);
    }

    // 8) Analytic anti-aliased line quads. This is not hardware wide-line
    //    emulation: caller supplies expanded segment quads. PS computes
    //    analytic point-to-segment distance in quad-local space, then uses
    //    screen-space derivatives only for pixel-width anti-aliasing scale.
    if (mode == OVERLAY_V2_MODE_LINE_AA_QUAD)
    {
        color.a *= OverlayV2LineQuadCoverage(input.LineQ);
    }

    // 9) Distance-label quads. Input remains POSITION+COLOR0; QuadUV is
    //    synthesized for six-vertex quads. MODE_DISTANCE_LABEL is alpha-tested;
    //    FLAG_ALPHA_TEST can request alpha testing in any overlay mode.
    //    Label atlas sampling is optional and disabled unless FLAG_LABEL_ATLAS.
    if (mode == OVERLAY_V2_MODE_DISTANCE_LABEL &&
        OverlayV2Flag(OVERLAY_V2_FLAG_LABEL_ATLAS))
    {
        float2 atlasUV = LabelUVScale.xy + input.QuadUV * LabelUVScale.zw;
        float4 texel = LabelAtlas.Sample(LabelSampler, atlasUV);
        color.rgb *= texel.rgb;
        color.a *= texel.a;
    }

    if (mode == OVERLAY_V2_MODE_DISTANCE_LABEL ||
        OverlayV2Flag(OVERLAY_V2_FLAG_ALPHA_TEST))
    {
        clip(color.a - ExtraParams.y);
    }

    color.a = saturate(color.a);
    return saturate(color);
}
