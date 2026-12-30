#include "common.hlsli"

cbuffer CB : register(b0) {
    column_major float4x4 uVP;
    column_major float4x4 uModel;
    float4 uUvTransform;  // xy=offset, zw=scale
    float4 uTint;
    float4 uParams;       // x=repeatWrap, y=radialFeather [0..1], z=coreGlowBoost [0..1], w=softAlphaPower
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
    VK_LOC(1) float2 aUv : TEXCOORD0;
};

struct VSOut {
    float4 pos : SV_Position;
    float2 vUv : TEXCOORD0;
    float2 vLocalUv : TEXCOORD1;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    o.vUv = i.aUv * uUvTransform.zw + uUvTransform.xy;
    o.vLocalUv = i.aUv;
    float4 p = mul(uVP, mul(uModel, float4(i.aPos, 1.0)));
    p.z = p.z * 0.5 + p.w * 0.5;
    o.pos = p;
    return o;
}

Texture2D uTex : register(t0);
SamplerState uSampRepeat : register(s0);
SamplerState uSampClamp : register(s1);

float4 PSMain(VSOut i) : SV_Target {
    float4 s = (uParams.x > 0.5) ? uTex.Sample(uSampRepeat, i.vUv) : uTex.Sample(uSampClamp, i.vUv);
    // Smooth circular edge feather guarantees additive VFX quads never show square borders
    if (uParams.y > 0.001) {
        float dist = length(i.vLocalUv - float2(0.5, 0.5));
        float edgeMask = smoothstep(0.50, 0.34, dist);
        s.a *= lerp(1.0, edgeMask * edgeMask, saturate(uParams.y));
    }
    s *= uTint;
    // Incandescent hot-core glow lift for bright energy pixels
    if (uParams.z > 0.001) {
        float luma = dot(s.rgb, float3(0.299, 0.587, 0.114));
        float hot = pow(saturate(luma), 2.2) * uParams.z;
        s.rgb = s.rgb * (1.0 + uParams.z * 0.42 * luma) + float3(1.0, 0.98, 0.92) * (hot * 0.48);
    }
    clip(s.a - 0.003);
    return s;
}