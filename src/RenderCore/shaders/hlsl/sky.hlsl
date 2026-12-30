#include "common.hlsli"

cbuffer CB : register(b0) {
    float4 uCamForward4;
    float4 uCamRight4;
    float4 uCamUp4;
    float4 uParams;      // x=tanHalfFov, y=aspect, z=ortho, w=night
    float4 uSunDir4;
    float4 uSkyTop4;
    float4 uSkyHorizon4;
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
};

struct VSOut {
    float4 pos : SV_Position;
    float2 vNdc : TEXCOORD0;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    o.vNdc = i.aPos.xy;
    o.pos = float4(i.aPos.xy, 1.0, 1.0);
    return o;
}

float hash13(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float4 PSMain(VSOut i) : SV_Target {
    float uTanHalfFov = uParams.x;
    float uAspect = uParams.y;
    int uOrtho = (int)(uParams.z + 0.5);
    float uNight = uParams.w;
    float3 uCamForward = uCamForward4.xyz;
    float3 uCamRight = uCamRight4.xyz;
    float3 uCamUp = uCamUp4.xyz;
    float3 uSunDir = uSunDir4.xyz;
    float3 uSkyTop = uSkyTop4.xyz;
    float3 uSkyHorizon = uSkyHorizon4.xyz;

    float3 dir = (uOrtho != 0)
        ? normalize(uCamForward)
        : normalize(uCamForward + uCamRight * (i.vNdc.x * uTanHalfFov * uAspect) + uCamUp * (i.vNdc.y * uTanHalfFov));
    float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    float3 sky = lerp(uSkyHorizon, uSkyTop, pow(h, 0.72));
    sky += uSkyHorizon * 0.22 * smoothstep(0.66, 0.5, h);
    float sd = max(dot(dir, normalize(uSunDir)), 0.0);
    sky += float3(1.0, 0.88, 0.66) * (pow(sd, 360.0) * 1.6 + pow(sd, 20.0) * 0.18) * (1.0 - 0.7 * uNight);
    if (uNight > 0.01) {
        float3 cell = floor(dir * 220.0);
        float star = step(0.9972, hash13(cell));
        sky += float3(0.85, 0.92, 1.0) * star * uNight * smoothstep(0.40, 0.62, h);
    }
    return float4(clamp(sky, 0.0, 1.0), 1.0);
}