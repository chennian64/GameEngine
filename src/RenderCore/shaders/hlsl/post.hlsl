#include "common.hlsli"

cbuffer CB : register(b0) {
    float4 uParams;  // x=texelX, y=texelY, z=vignette, w=night
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
};

struct VSOut {
    float4 pos : SV_Position;
    float2 vUv : TEXCOORD0;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    o.vUv = i.aPos.xy * 0.5 + 0.5;
    o.pos = float4(i.aPos.xy, 0.0, 1.0);
    return o;
}

Texture2D uSceneTex : register(t0);
SamplerState uSampClamp : register(s1);

float3 extractBright(float3 rgb) {
    float luma = dot(rgb, float3(0.299, 0.587, 0.114));
    float peak = max(rgb.r, max(rgb.g, rgb.b));
    float energy = max(luma, peak * 0.90);
    float w = smoothstep(0.64, 0.98, energy);
    return rgb * (w * w);
}

float4 PSMain(VSOut i) : SV_Target {
    float2 uTexel = uParams.xy;
    float uVignette = uParams.z;
    float uNight = uParams.w;
    // Scene RT row 0 is the top row on D3D/Vulkan while vUv.y=0 is NDC bottom -> flip V on lookup.
    float2 uv = float2(i.vUv.x, 1.0 - i.vUv.y);
    float3 c = uSceneTex.Sample(uSampClamp, uv).rgb;
    float3 n = uSceneTex.Sample(uSampClamp, uv + float2(uTexel.x, 0.0)).rgb
             + uSceneTex.Sample(uSampClamp, uv - float2(uTexel.x, 0.0)).rgb
             + uSceneTex.Sample(uSampClamp, uv + float2(0.0, uTexel.y)).rgb
             + uSceneTex.Sample(uSampClamp, uv - float2(0.0, uTexel.y)).rgb;
    c = clamp(c + (c - n * 0.25) * 0.20, 0.0, 1.0);

    // Dual-radius 12-tap soft Bloom (tight core halo + wide atmospheric magic glow)
    float3 bNear = extractBright(c) * 0.28;
    float3 bWide = float3(0.0, 0.0, 0.0);
    const float2 dir6[6] = {
        float2( 1.000,  0.000), float2( 0.500,  0.866), float2(-0.500,  0.866),
        float2(-1.000,  0.000), float2(-0.500, -0.866), float2( 0.500, -0.866)
    };
    const float2 dir6Rot[6] = {
        float2( 0.866,  0.500), float2( 0.000,  1.000), float2(-0.866,  0.500),
        float2(-0.866, -0.500), float2( 0.000, -1.000), float2( 0.866, -0.500)
    };
    [unroll]
    for (int k = 0; k < 6; ++k) {
        bNear += extractBright(uSceneTex.Sample(uSampClamp, uv + dir6[k] * (uTexel * 3.0)).rgb) * 0.12;
        bWide += extractBright(uSceneTex.Sample(uSampClamp, uv + dir6Rot[k] * (uTexel * 7.8)).rgb) * 0.1667;
    }
    float3 bloom = bNear * 0.36 + bWide * 0.28;
    // Soft highlight rolloff so bright magic radiates warmly without clipping harshly
    c = (c + bloom) / (1.0 + bloom * 0.32);

    c = lerp(c, c * c * (3.0 - 2.0 * c), 0.14);
    float2 q = i.vUv - 0.5;
    float vig = 1.0 - dot(q, q) * (1.35 * uVignette);
    c *= clamp(vig, 0.0, 1.0);
    c *= lerp(float3(1.0, 1.0, 1.0), float3(0.90, 0.94, 1.08), uNight);
    return float4(clamp(c, 0.0, 1.0), 1.0);
}