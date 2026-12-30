#include "common.hlsli"

// Shared by D3D11 (SM5.0 DXBC), D3D12 (SM6.0 DXIL) and Vulkan (SPIR-V).
// Matrices are column-major (same memory layout as wce::Mat4). The GL-style [-1,1] clip depth
// produced by Mat4::perspective / ortho is remapped to [0,1] at the end of the vertex shader;
// shadow-map lookups flip V because D3D/Vulkan texture V=0 is the top row.

cbuffer CB : register(b0) {
    column_major float4x4 uVP;
    column_major float4x4 uLightVP;
    float4 uMapParams;
    float4 uFlags0;
    float4 uFlags1;
    float4 uFlags2;
    float4 uBrush;
    float4 uSunDir4;
    float4 uSunColor4;
    float4 uAmbientColor4;
    float4 uCamPos4;
    float4 uFogColor4;
    float4 uWaterColor4;
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
    VK_LOC(1) float3 aNorm : NORMAL;
    VK_LOC(2) float4 aSplatLo : TEXCOORD0;
    VK_LOC(3) float4 aSplatHi : TEXCOORD1;
    VK_LOC(4) float aWalkable : TEXCOORD2;
    VK_LOC(5) float aBlight : TEXCOORD3;
};

struct VSOut {
    float4 pos : SV_Position;
    float3 vPos : TEXCOORD0;
    float3 vNorm : TEXCOORD1;
    float4 vSplatLo : TEXCOORD2;
    float4 vSplatHi : TEXCOORD3;
    float2 vMisc : TEXCOORD4;
    float4 vLightSpacePos : TEXCOORD5;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    o.vPos = i.aPos;
    o.vNorm = i.aNorm;
    o.vSplatLo = i.aSplatLo;
    o.vSplatHi = i.aSplatHi;
    o.vMisc = float2(i.aWalkable, i.aBlight);
    o.vLightSpacePos = mul(uLightVP, float4(i.aPos, 1.0));
    float4 p = mul(uVP, float4(i.aPos, 1.0));
    p.z = p.z * 0.5 + p.w * 0.5;
    o.pos = p;
    return o;
}

Texture2D uFogTex : register(t0);
Texture2D uShadowTex : register(t1);
Texture2D uGrassTex : register(t2);
Texture2D uDirtTex : register(t3);
Texture2D uStoneTex : register(t4);
Texture2D uSnowTex : register(t5);
Texture2D uCliffTex : register(t6);
Texture2D uGrassNormalTex : register(t7);
Texture2D uDirtNormalTex : register(t8);
Texture2D uStoneNormalTex : register(t9);
Texture2D uSnowNormalTex : register(t10);
Texture2D uCliffNormalTex : register(t11);
Texture2D uGrassHiTex : register(t12);
Texture2D uDirtHiTex : register(t13);
Texture2D uStoneHiTex : register(t14);
Texture2D uSnowHiTex : register(t15);

SamplerState uSampRepeat : register(s0);
SamplerState uSampClamp : register(s1);
SamplerState uSampPoint : register(s2);

float hash21(float2 p) {
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

float computeShadow(float4 lsPos, float ndl) {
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
    float3 vPos = i.vPos;
    float3 vNorm = i.vNorm;
    float4 vSplatLo = i.vSplatLo;
    float4 vSplatHi = i.vSplatHi;
    float vWalkable = i.vMisc.x;
    float vBlight = i.vMisc.y;

    float2 uMapSize = uMapParams.xy;
    int uUseFog = (int)(uMapParams.z + 0.5);
    int uUseShadows = (int)(uMapParams.w + 0.5);
    int uShowGrid = (int)(uFlags0.x + 0.5);
    int uShowWalkable = (int)(uFlags0.y + 0.5);
    int uShowBrush = (int)(uFlags0.z + 0.5);
    int uTileset = (int)(uFlags0.w + 0.5);
    int uCliffType = (int)(uFlags1.x + 0.5);
    float uTerrainRoughness = uFlags1.y;
    float uTerrainNormalStrength = uFlags1.z;
    int uUseTerrainTex = (int)(uFlags1.w + 0.5);
    int uUseTerrainNormal = (int)(uFlags2.x + 0.5);
    int uBrushShape = (int)(uFlags2.y + 0.5);
    int uEnableWater = (int)(uFlags2.z + 0.5);
    float uWaterLevel = uFlags2.w;
    float2 uBrushPos = uBrush.xy;
    float uBrushRadius = uBrush.z;
    float uWaterTime = uBrush.w;
    float3 uSunDir = uSunDir4.xyz;
    float uSunIntensity = uSunDir4.w;
    float3 uSunColor = uSunColor4.rgb;
    float uAmbientIntensity = uSunColor4.w;
    float3 uAmbientColor = uAmbientColor4.rgb;
    float3 uCamPos = uCamPos4.xyz;
    float uFogDensity = uCamPos4.w;
    float3 uFogColor = uFogColor4.rgb;
    float3 uWaterColor = uWaterColor4.rgb;

    float4 w0 = vSplatLo;
    float4 w1 = vSplatHi;
    float wsum = max(w0.x + w0.y + w0.z + w0.w + w1.x + w1.y + w1.z + w1.w, 0.001);
    w0 /= wsum;
    w1 /= wsum;

    float3 geomN = normalize(vNorm);
    float slope = 1.0 - clamp(geomN.y, 0.0, 1.0);
    float cliffW = smoothstep(0.18, 0.55, slope);

    float3 groundTint = float3(1.0, 1.0, 1.0);
    if (uTileset == 1) groundTint = float3(0.86, 1.10, 0.82);
    else if (uTileset == 2) groundTint = float3(0.88, 0.98, 1.14);
    else if (uTileset == 3) groundTint = float3(1.16, 0.92, 0.76);
    float3 cliffTint = float3(1.0, 1.0, 1.0);
    if (uCliffType == 1) cliffTint = float3(0.96, 1.00, 1.06);
    else if (uCliffType == 2) cliffTint = float3(1.06, 0.94, 0.90);
    else if (uCliffType == 3) cliffTint = float3(1.06, 1.00, 0.92);

    float2 tuv = vPos.xz * 0.36;
    float2 dTuvX = ddx(tuv);
    float2 dTuvY = ddy(tuv);
    float2 cuv = float2((vPos.x + vPos.z) * 0.32, vPos.y * 0.45);
    float2 dCuvX = ddx(cuv);
    float2 dCuvY = ddy(cuv);

    float3 albedo;
    if (uUseTerrainTex != 0) {
        albedo = float3(0.0, 0.0, 0.0);
        if (w0.x > 0.001) albedo += uGrassTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * w0.x;
        if (w0.y > 0.001) albedo += uDirtTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * w0.y;
        if (w0.z > 0.001) albedo += uStoneTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * w0.z;
        if (w0.w > 0.001) albedo += uSnowTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * w0.w;
        if (w1.x > 0.001) albedo += uGrassHiTex.SampleGrad(uSampRepeat, vPos.xz * 0.52 + float2(0.17, 0.31), dTuvX * (0.52 / 0.36), dTuvY * (0.52 / 0.36)).rgb * float3(1.28, 0.90, 0.52) * w1.x;
        if (w1.y > 0.001) albedo += uDirtHiTex.SampleGrad(uSampRepeat, vPos.xz * 0.63 + float2(0.41, 0.09), dTuvX * (0.63 / 0.36), dTuvY * (0.63 / 0.36)).rgb * float3(0.72, 1.02, 0.66) * w1.y;
        if (w1.z > 0.001) albedo += uStoneHiTex.SampleGrad(uSampRepeat, vPos.xz * 0.47 + float2(0.73, 0.57), dTuvX * (0.47 / 0.36), dTuvY * (0.47 / 0.36)).rgb * float3(1.16, 0.62, 0.54) * w1.z;
        if (w1.w > 0.001) albedo += uSnowHiTex.SampleGrad(uSampRepeat, vPos.xz * 0.58 + float2(0.29, 0.81), dTuvX * (0.58 / 0.36), dTuvY * (0.58 / 0.36)).rgb * float3(0.78, 0.92, 1.20) * w1.w;
        albedo *= groundTint;
        if (cliffW > 0.001) {
            float3 cCliff = uCliffTex.SampleGrad(uSampRepeat, cuv, dCuvX, dCuvY).rgb * cliffTint;
            albedo = lerp(albedo, cCliff, cliffW);
        }
    } else {
        float n = hash21(floor(vPos.xz * 6.0)) * 0.08 - 0.04;
        float3 cGrass = (float3(0.22, 0.48, 0.19) + n) * groundTint;
        float3 cDirt  = (float3(0.49, 0.38, 0.25) + n) * groundTint;
        float3 cStone = (float3(0.42, 0.44, 0.47) + n) * groundTint;
        float3 cSnow  = (float3(0.75, 0.85, 0.92) + n) * groundTint;
        float3 cCliff = float3(0.29, 0.28, 0.27) * (0.92 + 0.08 * sin(vPos.y * 8.0)) * cliffTint;
        float3 cAutumn = cGrass * float3(1.28, 0.90, 0.52);
        float3 cMoss   = cDirt  * float3(0.72, 1.02, 0.66);
        float3 cScorch = cStone * float3(1.16, 0.62, 0.54);
        float3 cIce    = cSnow  * float3(0.78, 0.92, 1.20);
        albedo = cGrass * w0.x + cDirt * w0.y + cStone * w0.z + cSnow * w0.w
               + cAutumn * w1.x + cMoss * w1.y + cScorch * w1.z + cIce * w1.w;
        albedo = lerp(albedo, cCliff, cliffW);
    }

    albedo = lerp(albedo, float3(0.19, 0.11, 0.22), clamp(vBlight, 0.0, 1.0) * 0.78);

    if (uEnableWater != 0 && vPos.y < uWaterLevel + 0.18) {
        float wet = clamp((uWaterLevel + 0.18 - vPos.y) / 0.35, 0.0, 1.0);
        albedo = lerp(albedo, albedo * float3(0.58, 0.54, 0.46), wet * 0.75);
    }

    float3 N = geomN;
    if (uUseTerrainNormal != 0) {
        float nw0 = w0.x + w1.x;
        float nw1 = w0.y + w1.y;
        float nw2 = w0.z + w1.z;
        float nw3 = w0.w + w1.w;
        float3 ts = float3(0.0, 0.0, 0.0);
        if (nw0 > 0.001) ts += (uGrassNormalTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw0;
        if (nw1 > 0.001) ts += (uDirtNormalTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw1;
        if (nw2 > 0.001) ts += (uStoneNormalTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw2;
        if (nw3 > 0.001) ts += (uSnowNormalTex.SampleGrad(uSampRepeat, tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw3;
        if (cliffW > 0.001) {
            float3 nCliff = uCliffNormalTex.SampleGrad(uSampRepeat, cuv, dCuvX, dCuvY).rgb * 2.0 - 1.0;
            ts = lerp(ts, nCliff, cliffW);
        }
        float3 T = normalize(cross(float3(0.0, 1.0, 0.0), N) + float3(1e-4, 0.0, 0.0));
        float3 B = cross(N, T);
        N = normalize(T * ts.x + B * ts.y + N * max(ts.z, 0.15));
        N = normalize(lerp(geomN, N, clamp(uTerrainNormalStrength, 0.0, 2.0)));
    }
    float3 L = normalize(uSunDir);
    float ndl = max(dot(N, L), 0.0);
    float shadow = (uUseShadows != 0 && ndl > 0.001) ? computeShadow(i.vLightSpacePos, ndl) : 0.0;
    float3 lit = albedo * (uAmbientColor * uAmbientIntensity * 2.1 + uSunColor * uSunIntensity * 0.72 * ndl * (1.0 - 0.58 * shadow));
    float3 V = normalize(uCamPos - vPos);
    float3 H = normalize(L + V);
    float specPower = lerp(96.0, 8.0, clamp(uTerrainRoughness, 0.0, 1.0));
    float specScale = lerp(0.20, 0.012, clamp(uTerrainRoughness, 0.0, 1.0));
    lit += uSunColor * uSunIntensity * pow(max(dot(N, H), 0.0), specPower) * specScale * (1.0 - shadow);

    if (uEnableWater != 0) {
        float wDepth = uWaterLevel - vPos.y;
        if (wDepth > 0.0) {
            float shallow = exp(-wDepth * 1.9);
            float3 shallowCol = lit * float3(0.62, 0.90, 0.98) + uWaterColor * 0.22;
            float3 deepCol = uWaterColor * 0.42 + float3(0.02, 0.05, 0.09);
            lit = lerp(deepCol, shallowCol, shallow);
        }
        float band = 1.0 - smoothstep(0.0, 0.14, abs(wDepth));
        float ripple = 0.55 + 0.45 * sin(vPos.x * 2.6 + vPos.z * 2.1 + uWaterTime * 1.4);
        lit += float3(0.85, 0.95, 1.0) * band * ripple * 0.32;
    }

    if (uShowGrid != 0) {
        float2 g = abs(frac(vPos.xz) - 0.5);
        float gridLine = smoothstep(0.46, 0.5, max(g.x, g.y));
        lit = lerp(lit, float3(0.08, 0.12, 0.08), gridLine * 0.22);
    }

    if (uShowWalkable != 0 && vWalkable < 0.5) {
        lit = lerp(lit, float3(0.95, 0.18, 0.18), 0.55);
    }

    if (uShowBrush != 0) {
        float2 bd = abs(vPos.xz - uBrushPos);
        float d = (uBrushShape == 1) ? max(bd.x, bd.y)
                : (uBrushShape == 2) ? (bd.x + bd.y)
                : length(bd);
        if (abs(d - uBrushRadius) < 0.14) {
            lit = lerp(lit, float3(0.2, 0.95, 1.0), 0.85);
        }
    }

    if (uUseFog != 0) {
        float2 uv = clamp(vPos.xz / max(uMapSize, float2(1.0, 1.0)), 0.0, 1.0);
        float fog = uFogTex.Sample(uSampClamp, uv).r;
        float vis = lerp(0.22, 1.0, fog);
        lit *= vis;
    }

    float dist = length(vPos - uCamPos);
    float atm = clamp(1.0 - exp(-dist * uFogDensity), 0.0, 0.45);
    lit = lerp(lit, uFogColor, atm);

    return float4(lit, 1.0);
}