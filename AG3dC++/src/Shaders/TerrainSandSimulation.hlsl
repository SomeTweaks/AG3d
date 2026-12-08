#pragma pack_matrix(row_major)

#define SAND_SIMULATION_SIZE 256
#define SAND_MAX_INTERACTIONS 64

cbuffer Simulation : register(b1)
{
    float4 SimParams;   // dt, cell size, window size, reset
    float4 SimCenters;  // current xz, previous xz
    float4 SimWorld;    // time, terrain size, water level, water enabled
    float4 SimFlags;    // first substep
};

cbuffer Interaction : register(b2)
{
    float4 InteractCenters[SAND_MAX_INTERACTIONS]; // x, y, z, radius
    float4 InteractParams[SAND_MAX_INTERACTIONS];  // x = height change, yz = footprint half-size, w = mode
    float4 InteractCount;
};

Texture2D<float2> PreviousState : register(t0);
Texture2D<float4> TerrainPaintMap : register(t1);
Texture2D<float> TerrainHeightMap : register(t2);
SamplerState LinearSampler : register(s0);

struct VSOut
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VSOut VSMain(uint vertexID : SV_VertexID)
{
    VSOut output;
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    output.uv = p;
    output.position = float4(p * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f),
                             0.0f, 1.0f);
    return output;
}

float2 ReadPreviousState(float2 uv)
{
    if (any(uv < 0.0f) || any(uv > 1.0f))
        return 0.0f;
    return PreviousState.SampleLevel(LinearSampler, uv, 0.0f);
}

float2 PSMain(VSOut input) : SV_TARGET
{
    if (SimParams.w > 0.5f)
        return 0.0f;

    const float windowSize = SimParams.z;
    const float2 texel = 1.0f / float(SAND_SIMULATION_SIZE);
    const float2 worldXZ = SimCenters.xy + (input.uv - 0.5f) * windowSize;
    const float2 previousUV = (worldXZ - SimCenters.zw) / windowSize + 0.5f;
    const float2 state = ReadPreviousState(previousUV);
    const float2 fromCenter = worldXZ - SimCenters.xy;
    const float activeRadius = windowSize * 0.5f;
    if (dot(fromCenter, fromCenter) > activeRadius * activeRadius)
        return state;

    const float2 terrainExtent = float2(SimWorld.y, max(SimFlags.y, 1.0f));
    const float2 terrainUV = worldXZ / terrainExtent + 0.5f;
    if (any(terrainUV < 0.0f) || any(terrainUV > 1.0f))
        return 0.0f;

    const float4 paint = TerrainPaintMap.SampleLevel(LinearSampler, terrainUV, 0.0f);
    const float sandMask = smoothstep(0.20f, 0.48f, paint.b * paint.a);
    if (sandMask <= 0.001f)
        return 0.0f;

    float height = state.x;
    if (SimFlags.x > 0.5f)
    {
        const int interactionCount =
            min((int)InteractCount.x, SAND_MAX_INTERACTIONS);
        [loop]
        for (int i = 0; i < interactionCount; ++i)
        {
            const float4 center = InteractCenters[i];
            const float2 offset = worldXZ - center.xz;
            const float radius = max(center.w, 0.15f);
            const float2 halfSize = InteractParams[i].yz;
            const float footprintRadius =
                max(min(halfSize.x, halfSize.y), 0.35f);
            const float reposeSlope = 0.6745085f;
            const float rimRun = min(0.35f, 0.18f / reposeSlope);
            const float normalizedDistance =
                all(halfSize > 0.001f)
                    ? length(offset / halfSize)
                    : length(offset) / radius;
            float footprint;
            if (InteractParams[i].w > 1.5f)
            {
                footprint = exp(-normalizedDistance * normalizedDistance * 4.5f);
            }
            else if (InteractParams[i].w > 0.5f)
            {
                const float depression =
                    -exp(-normalizedDistance * normalizedDistance * 5.2f);
                const float rimDistance =
                    ((normalizedDistance - 1.0f) * footprintRadius - 0.07f) /
                    rimRun;
                footprint = depression +
                            0.46f * exp(-rimDistance * rimDistance * 4.0f);
            }
            else
            {
                const float depression =
                    -exp(-normalizedDistance * normalizedDistance * 10.0f);
                const float rimDistance =
                    ((normalizedDistance - 1.0f) * footprintRadius - 0.07f) /
                    rimRun;
                const float rim =
                    0.72f * exp(-rimDistance * rimDistance * 4.0f);
                footprint = depression + rim;
            }
            height += footprint * InteractParams[i].x * sandMask;
        }
    }

    height = clamp(height, -0.35f / 0.45f, 0.18f / 0.45f);
    return float2(height, 0.0f);
}
