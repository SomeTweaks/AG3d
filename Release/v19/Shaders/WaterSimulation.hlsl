#pragma pack_matrix(row_major)

#define WATER_SIMULATION_SIZE 256
#define WATER_MAX_INTERACTIONS 64

cbuffer Simulation : register(b1)
{
    float4 SimParams;   // dt, cell size, window size, reset
    float4 SimCenters;  // current xz, previous xz
    float4 SimTime;     // time, wave speed, damping, impulse scale
};

cbuffer Interaction : register(b2)
{
    float4 InteractCenters[WATER_MAX_INTERACTIONS];
    float4 InteractParams[WATER_MAX_INTERACTIONS];
    float4 InteractCount;
};

Texture2D<float2> PreviousState : register(t0);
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
    const float2 texel = 1.0f / float(WATER_SIMULATION_SIZE);
    const float2 currentCenter = SimCenters.xy;
    const float2 previousCenter = SimCenters.zw;
    const float2 worldXZ = currentCenter + (input.uv - 0.5f) * windowSize;
    const float2 previousUV = (worldXZ - previousCenter) / windowSize + 0.5f;

    float2 state = ReadPreviousState(previousUV);
    const float2 fromCenter = worldXZ - currentCenter;
    const float activeRadius = windowSize * 0.5f;
    if (dot(fromCenter, fromCenter) > activeRadius * activeRadius)
        return state;

    float heightLeft = ReadPreviousState(previousUV - float2(texel.x, 0.0f)).x;
    float heightRight = ReadPreviousState(previousUV + float2(texel.x, 0.0f)).x;
    float heightDown = ReadPreviousState(previousUV - float2(0.0f, texel.y)).x;
    float heightUp = ReadPreviousState(previousUV + float2(0.0f, texel.y)).x;
    float neighborAverage = 0.25f *
                            (heightLeft + heightRight + heightDown + heightUp);

    float dt = SimParams.x;
    float cellSize = SimParams.y;
    float waveSpeed = SimTime.y;
    float velocity = state.y + (neighborAverage - state.x) *
                     (4.0f * waveSpeed * waveSpeed * dt /
                      (cellSize * cellSize));

    int interactionCount = min((int)InteractCount.x, WATER_MAX_INTERACTIONS);
    [loop]
    for (int i = 0; i < interactionCount; ++i)
    {
        float4 center = InteractCenters[i];
        float4 params = InteractParams[i];
        float distanceToSource = length(worldXZ - center.xz);
        float radius = max(center.w, 0.2f);
        float attenuation = exp(-distanceToSource * distanceToSource /
                                (radius * radius * 2.0f));
        float wave = sin(distanceToSource * 7.0f - SimTime.x * 4.2f + params.z);
        float impulseProfile = wave * attenuation;
        if (params.w > 0.5f)
        {
            float ringPosition = distanceToSource / radius;
            float ring = exp(-pow((ringPosition - 0.65f) * 4.0f, 2.0f));
            float core = exp(-ringPosition * ringPosition * 5.0f);
            impulseProfile = ring - 0.35f * core;
        }
        velocity += impulseProfile * params.x * SimTime.w;
    }

    float wind = sin(dot(worldXZ, normalize(float2(0.82f, 0.57f)) * 0.11f) -
                     SimTime.x * 0.72f);
    velocity += wind * 0.035f * dt;
    velocity *= 0.985f;
    float height = clamp(state.x + velocity * dt, -1.0f, 1.0f);

    float edgeDistance = min(min(input.uv.x, 1.0f - input.uv.x),
                             min(input.uv.y, 1.0f - input.uv.y)) * windowSize;
    edgeDistance = min(edgeDistance, activeRadius - length(fromCenter));
    float edgeFade = smoothstep(0.0f, 5.0f, edgeDistance);
    return float2(height * edgeFade, velocity * edgeFade);
}
