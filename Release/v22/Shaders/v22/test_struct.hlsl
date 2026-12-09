struct VSOut {
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float2 uv : TEXCOORD1;
};

VSOut out;