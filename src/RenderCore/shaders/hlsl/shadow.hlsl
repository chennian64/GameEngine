#include "common.hlsli"

// Depth-only shadow pass vertex shader (simple pos+normal mesh layout; only POSITION is consumed).
cbuffer CB : register(b0) {
    column_major float4x4 uLightVP;
    column_major float4x4 uModel;
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
};

struct VSOut {
    float4 pos : SV_Position;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    float4 p = mul(uLightVP, mul(uModel, float4(i.aPos, 1.0)));
    p.z = p.z * 0.5 + p.w * 0.5;
    o.pos = p;
    return o;
}