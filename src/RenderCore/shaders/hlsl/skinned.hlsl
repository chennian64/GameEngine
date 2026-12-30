#include "common.hlsli"

cbuffer CB : register(b0) {
    column_major float4x4 uVP;
    column_major float4x4 uLightVP;
    column_major float4x4 uModel;
    column_major float4x4 uJoints[32];
    float4 uMapParams;   // x=mapW, y=mapH, z=useFog, w=useShadows
    float4 uSunDir4;
    float4 uCamPos4;     // xyz, w=fogDensity
    float4 uFogColor4;
    float4 uTeamTint;
    float4 uParams;      // x=teamBlend, y=emissive, z=hasBaseTex, w=hasMrTex
    float4 uProcParams;  // x=procGlowStrength, y=timeSec
    float4 uProcColor;   // rgb=proc sheen color
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
    VK_LOC(1) float3 aNorm : NORMAL;
    VK_LOC(2) float2 aUv : TEXCOORD0;
    VK_LOC(3) float4 aColor : COLOR0;
    VK_LOC(4) float4 aJoints : BLENDINDICES0;
    VK_LOC(5) float4 aWeights : BLENDWEIGHT0;
};

struct VSOut {
    float4 pos : SV_Position;
    float3 vWorldPos : TEXCOORD0;
    float3 vNorm : TEXCOORD1;
    float2 vUv : TEXCOORD2;
    float4 vColor : TEXCOORD3;
    float4 vLightSpacePos : TEXCOORD4;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    int4 j = clamp(int4(i.aJoints + 0.5), 0, 31);
    float4 w = i.aWeights;
    float wSum = w.x + w.y + w.z + w.w;
    float4 sp = float4(i.aPos, 1.0);
    float3 sn = i.aNorm;
    if (wSum > 0.001) {
        float4x4 skinM = w.x * uJoints[j.x] + w.y * uJoints[j.y] + w.z * uJoints[j.z] + w.w * uJoints[j.w];
        sp = mul(skinM, sp);
        sn = mul((float3x3)skinM, sn);
    }
    float4 wp = mul(uModel, sp);
    o.vWorldPos = wp.xyz;
    o.vNorm = normalize(mul((float3x3)uModel, sn));
    o.vUv = i.aUv;
    o.vColor = i.aColor;
    o.vLightSpacePos = mul(uLightVP, wp);
    float4 p = mul(uVP, wp);
    p.z = p.z * 0.5 + p.w * 0.5;
    o.pos = p;
    return o;
}

Texture2D uBaseColorTex : register(t0);
Texture2D uMetalRoughTex : register(t1);
Texture2D uShadowTex : register(t2);
Texture2D uFogTex : register(t3);

SamplerState uSampRepeat : register(s0);
SamplerState uSampClamp : register(s1);
SamplerState uSampPoint : register(s2);

float computeShadowSkinned(float4 lsPos, float ndl) {
    float invW = 1.0 / max(lsPos.w, 0.0001);
    float3 proj;
    proj.x = lsPos.x * invW * 0.5 + 0.5;
    proj.y = 0.5 - lsPos.y * invW * 0.5;
    proj.z = lsPos.z * invW * 0.5 + 0.5;
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) return 0.0;
    float bias = max(0.004 * (1.0 - ndl), 0.0015);
    float sh = 0.0;
    float2 texel = float2(1.0 / 1024.0, 1.0 / 1024.0);
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float d = uShadowTex.SampleLevel(uSampPoint, proj.xy + float2(x, y) * texel, 0).r;
            sh += (proj.z - bias > d) ? 1.0 : 0.0;
        }
    }
    return sh / 9.0;
}

float4 PSMain(VSOut i) : SV_Target {
    float2 uMapSize = uMapParams.xy;
    int uUseFog = (int)(uMapParams.z + 0.5);
    int uUseShadows = (int)(uMapParams.w + 0.5);
    float3 uSunDir = uSunDir4.xyz;
    float3 uCamPos = uCamPos4.xyz;
    float uFogDensity = uCamPos4.w;
    float3 uFogColor = uFogColor4.rgb;
    float uHitFlash = clamp(uFogColor4.w, 0.0, 1.0);
    float uTeamBlend = uParams.x;
    float uEmissive = uParams.y;
    int uHasBaseTex = (int)(uParams.z + 0.5);
    int uHasMrTex = (int)(uParams.w + 0.5);

    float4 baseSample = (uHasBaseTex != 0) ? uBaseColorTex.Sample(uSampClamp, i.vUv) : float4(1.0, 1.0, 1.0, 1.0);
    float3 albedo = baseSample.rgb * i.vColor.rgb;
    if (uTeamBlend > 0.001) {
        albedo = lerp(albedo, albedo * uTeamTint.rgb * 1.25, uTeamBlend);
    }

    float roughness = 0.55;
    float metallic = 0.15;
    if (uHasMrTex != 0) {
        float4 mr = uMetalRoughTex.Sample(uSampClamp, i.vUv);
        roughness = clamp(mr.g, 0.08, 1.0);
        metallic  = clamp(mr.b, 0.0, 1.0);
    }

    float3 N = normalize(i.vNorm);
    float3 L = normalize(uSunDir);
    float3 V = normalize(uCamPos - i.vWorldPos);
    float3 H = normalize(L + V);

    float ndl = max(dot(N, L), 0.0);
    float ndh = max(dot(N, H), 0.0);
    float ndv = max(dot(N, V), 0.0);

    float shadow = (uUseShadows != 0 && ndl > 0.001) ? computeShadowSkinned(i.vLightSpacePos, ndl) : 0.0;

    float3 hemi = lerp(float3(0.24, 0.23, 0.25), float3(0.46, 0.52, 0.62), N.y * 0.5 + 0.5);
    float3 diffColor = albedo * (1.0 - metallic * 0.65);
    float3 specColor = lerp(float3(0.08, 0.08, 0.08), albedo, metallic);
    float shininess = lerp(96.0, 8.0, roughness);
    float spec = pow(ndh, shininess) * (1.15 - roughness * 0.75);
    float fresnel = pow(1.0 - ndv, 3.0) * (0.18 + 0.28 * metallic);

    float3 lit = diffColor * (hemi + float3(0.95, 0.92, 0.86) * ndl * (1.0 - 0.55 * shadow))
               + specColor * spec * (1.0 - 0.65 * shadow) * 1.15
               + lerp(float3(0.45, 0.58, 0.75), uTeamTint.rgb, 0.35) * fresnel;

    lit = lerp(lit, albedo * 1.25, clamp(uEmissive, 0.0, 1.0));
    float uProcStrength = clamp(uProcParams.x, 0.0, 1.0);
    if (uProcStrength > 0.001) {
        // Flowing energy bands scrolling upward along the body + rim sheen (Proc trigger effect).
        float h = i.vUv.y * 14.0 + i.vWorldPos.y * 5.5 - uProcParams.y * 6.5;
        float band = pow(0.5 + 0.5 * sin(h), 5.0);
        float band2 = pow(0.5 + 0.5 * sin(h * 0.53 + 1.7), 7.0);
        float rimSheen = pow(1.0 - ndv, 2.2);
        float sheen = uProcStrength * (band * 0.85 + band2 * 0.55 + rimSheen * 1.15 + 0.10);
        float3 procCol = max(uProcColor.rgb, float3(0.05, 0.05, 0.05));
        lit += procCol * sheen * 1.55 + procCol * albedo * uProcStrength * 0.35;
    }
    if (uHitFlash > 0.001) {
        float rimBoost = 0.42 + 0.58 * pow(1.0 - ndv, 2.0);
        float3 flashCol = lerp(float3(1.0, 0.94, 0.80), float3(1.0, 1.0, 1.0), rimBoost);
        lit = lerp(lit, flashCol * 1.22, clamp(uHitFlash * (0.55 + 0.35 * rimBoost), 0.0, 0.88));
    }

    if (uUseFog != 0) {
        float2 fuv = clamp(i.vWorldPos.xz / max(uMapSize, float2(1.0, 1.0)), 0.0, 1.0);
        // vWorldPos.xz / mapSize uses the same top-down row order as the CPU fog texture (row 0 = z 0),
        // so no V flip is needed here (unlike shadow lookups).
        float fog = uFogTex.Sample(uSampClamp, fuv).r;
        lit *= lerp(0.25, 1.0, fog);
    }

    float dist = length(i.vWorldPos - uCamPos);
    float atm = clamp(1.0 - exp(-dist * uFogDensity), 0.0, 0.42);
    lit = lerp(lit, uFogColor, atm);

    return float4(lit, baseSample.a * uTeamTint.a);
}
