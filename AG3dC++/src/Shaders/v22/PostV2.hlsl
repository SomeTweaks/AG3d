// Full-screen quad vertex shader
struct VSOutput {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};
float4 VSFullscreen(uint vertexID : SV_VertexID) {
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    float4 pos = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    float2 uv = float2(vertexID & 1, vertexID & 2) * 0.5f;
    return float4(pos, uv);