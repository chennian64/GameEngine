#include "common.hlsli"

cbuffer CB : register(b0) {
    column_major float4x4 uVP;
    float4 uCamPos;
};

struct VSIn {
    VK_LOC(0) float3 aPos    : POSITION;
    VK_LOC(1) float3 aNorm   : NORMAL;
    VK_LOC(2) float4 iModel0 : TEXCOORD0;
    VK_LOC(3) float4 iModel1 : TEXCOORD1;
    VK_LOC(4) float4 iModel2 : TEXCOORD2;
    VK_LOC(5) float4 iModel3 : TEXCOORD3;
    VK_LOC(6) float4 iColor  : COLOR0;
    VK_LOC(7) float4 iParams : TEXCOORD4;
};

struct VSOut {
    float4 pos       : SV_Position;
    float3 vNorm     : NORMAL;
    float4 vColor    : COLOR0;
    float4 vParams   : TEXCOORD0;  // x=emissive, y=vfxMode (0=std,1=beam,2=ring,3=slash,4=spark,5=lootBeacon), z=phase, w=coreHeat
    float3 vLocalPos : TEXCOORD1;
    float3 vWorldPos : TEXCOORD2;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    float4 wp = i.iModel0 * i.aPos.x + i.iModel1 * i.aPos.y + i.iModel2 * i.aPos.z + i.iModel3;
    o.vNorm = i.iModel0.xyz * i.aNorm.x + i.iModel1.xyz * i.aNorm.y + i.iModel2.xyz * i.aNorm.z;
    o.vColor = i.iColor;
    o.vParams = i.iParams;
    o.vLocalPos = i.aPos;
    o.vWorldPos = wp.xyz;
    float4 p = mul(uVP, wp);
    p.z = p.z * 0.5 + p.w * 0.5;
    o.pos = p;
    return o;
}

float4 PSMain(VSOut i) : SV_Target {
    float3 col = i.vColor.rgb;
    float alpha = i.vColor.a;
    int mode = (int)(i.vParams.y + 0.5);
    float phase = i.vParams.z;
    float heat = max(i.vParams.w, 0.35);

    if (mode == 1) {
        // Volumetric Spell Beam: Fresnel soft cylindrical sides + vertical feather + rising helical plasma streaks
        float y = saturate(i.vLocalPos.y);
        float vFade = smoothstep(0.0, 0.14, y) * pow(smoothstep(1.0, 0.06, y), 1.35);
        float3 cylN = normalize(float3(i.vNorm.x, 0.0, i.vNorm.z) + float3(1e-5, 0.0, 0.0));
        float3 viewXZ = normalize(float3(uCamPos.x - i.vWorldPos.x, 0.0, uCamPos.z - i.vWorldPos.z) + float3(1e-5, 0.0, 0.0));
        float facing = saturate(abs(dot(cylN, viewXZ)));
        float edgeSoft = pow(facing, 1.45);
        float spine = pow(facing, 3.8);
        float ang = atan2(i.vLocalPos.z, i.vLocalPos.x);
        float helix1 = 0.5 + 0.5 * sin(ang * 4.0 - y * 10.0 - phase * 5.2);
        float helix2 = 0.5 + 0.5 * sin(ang * 7.0 + y * 14.0 - phase * 7.8);
        float plasma = 0.62 + 0.42 * pow(helix1, 2.0) + 0.24 * pow(helix2, 3.0);
        float baseFlare = exp(-y * 5.5) * 0.55;
        float core = saturate(pow(helix1, 3.0) * 0.45 + spine * 0.45 + baseFlare) * heat;
        col = col * plasma + float3(1.0, 0.98, 0.92) * (core * 0.62);
        alpha *= saturate(vFade * edgeSoft * (0.82 + 0.32 * plasma + baseFlare));
    } else if (mode == 2) {
        // Soft Radial Shockwave Ring: feathered inner/outer edges + incandescent leading wave crest
        float r = length(i.vLocalPos.xz);
        float u = saturate((r - 0.66) / 0.34);
        float env = pow(max(sin(u * 3.14159265), 0.0), 1.35);
        float crest = exp(-pow((u - 0.78) / 0.13, 2.0));
        float ang = atan2(i.vLocalPos.z, i.vLocalPos.x);
        float ripple = 0.86 + 0.18 * sin(ang * 10.0 + phase * 6.0) * sin(u * 3.14159265);
        col = col * (0.85 + 0.55 * crest) * ripple + float3(1.0, 0.98, 0.92) * (crest * heat * 0.58);
        alpha *= saturate(env * (0.75 + 0.45 * crest));
    } else if (mode == 3) {
        // Luminous Tapered Weapon Slash Arc: hot white leading edge + silky trailing energy wake
        float ang = atan2(i.vLocalPos.x, i.vLocalPos.z);
        float u = saturate((ang + 1.30) / 2.60); // 0=tail tip, 1=leading blade tip
        float r = length(i.vLocalPos.xz);
        float outerEdge = smoothstep(0.45, 0.92, r);
        float trailFade = pow(u, 1.45) * smoothstep(1.0, 0.88, u);
        float streaks = 0.78 + 0.28 * sin(r * 26.0 - u * 12.0 + phase * 9.0);
        float leadHot = pow(u, 3.2) * pow(outerEdge, 1.6);
        col = col * (0.75 + 0.65 * outerEdge) * streaks + float3(1.0, 0.98, 0.90) * (leadHot * heat * 0.85);
        alpha *= saturate(trailFade * (0.35 + 0.85 * outerEdge));
    } else if (mode == 4) {
        // Hot-Core Glowing Spark / Ember / Ice Shard: incandescent center + rich saturated rim
        float r = saturate(length(i.vLocalPos) / 0.85);
        float core = exp(-r * r * 3.2);
        col = lerp(col * 1.15, float3(1.0, 0.99, 0.94), core * heat * 0.78);
        alpha *= saturate(1.05 - 0.35 * r * r);
    } else if (mode == 5) {
        // Loot Beacon Volumetric Light Pillar: silky Fresnel soft sides + fluted vertical shafts + rising ribbons + radiant base pool
        float y = saturate(i.vLocalPos.y);
        float vFade = smoothstep(0.0, 0.06, y) * pow(smoothstep(1.0, 0.015, y), 1.80);
        float3 cylN = normalize(float3(i.vNorm.x, 0.0, i.vNorm.z) + float3(1e-5, 0.0, 0.0));
        float3 viewXZ = normalize(float3(uCamPos.x - i.vWorldPos.x, 0.0, uCamPos.z - i.vWorldPos.z) + float3(1e-5, 0.0, 0.0));
        float facing = saturate(abs(dot(cylN, viewXZ)));
        float edgeSoft = pow(facing, 1.75);
        float spine = pow(facing, 4.5);
        float ang = atan2(i.vLocalPos.z, i.vLocalPos.x);
        float rays = 0.76 + 0.24 * pow(0.5 + 0.5 * sin(ang * 6.0 + phase * 1.1), 2.0);
        float ribbon = 0.5 + 0.5 * sin(ang * 3.0 - y * 11.0 - phase * 3.6);
        float shimmer = 0.82 + 0.32 * pow(ribbon, 3.0);
        float baseFlare = exp(-y * 7.2) * 0.92;
        float breathe = 0.93 + 0.07 * sin(phase * 2.6);
        float hotCore = saturate(spine * 0.62 + baseFlare * 0.48 + pow(ribbon, 4.0) * 0.22) * heat;
        col = col * (0.95 + 0.48 * rays * shimmer) + float3(1.0, 0.98, 0.92) * (hotCore * 0.72);
        alpha *= saturate(vFade * edgeSoft * (0.78 + 0.34 * shimmer + baseFlare * 0.62) * breathe);
    } else {
        float3 N = normalize(i.vNorm);
        float3 L = normalize(float3(0.55, 0.85, 0.45));
        float ndl = max(dot(N, L), 0.0);
        float rim = 0.25 + 0.75 * ndl;
        col = col * lerp(rim, 1.0, i.vParams.x);
    }
    return float4(col, alpha);
}
