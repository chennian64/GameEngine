#include "common.hlsli"

cbuffer CB : register(b0) {
    column_major float4x4 uVP;
    column_major float4x4 uModel;
    float4 uColor;
    float4 uParams;   // x=emissive
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
    VK_LOC(1) float3 aNorm : NORMAL;
};

struct VSOut {
    float4 pos : SV_Position;
    float3 vNorm : NORMAL;
    float3 vWorldPos : TEXCOORD0;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    float4 wp = mul(uModel, float4(i.aPos, 1.0));
    o.vWorldPos = wp.xyz;
    o.vNorm = mul((float3x3)uModel, i.aNorm);
    float4 p = mul(uVP, wp);
    p.z = p.z * 0.5 + p.w * 0.5;
    o.pos = p;
    return o;
}

float4 PSMain(VSOut i) : SV_Target {
    float3 N = normalize(i.vNorm);
    float3 L = normalize(float3(0.55, 0.85, 0.45));
    float ndl = max(dot(N, L), 0.0);
    float rim = 0.25 + 0.75 * ndl;
    float3 col = uColor.rgb * lerp(rim, 1.0, uParams.x);
    return float4(col, uColor.a);
}