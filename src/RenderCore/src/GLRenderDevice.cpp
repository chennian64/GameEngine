// OpenGL 3.3 render device (default backend). GLSL programs use std140 uniform blocks whose
// layout matches RenderUniforms.hpp; all other backends consume the same data as HLSL cbuffers.

#include "RenderCore/GlLoader.hpp"
#include "RenderCore/RenderDevice.hpp"
#include "RenderCore/RenderUniforms.hpp"
#include "CoreBase/Logger.hpp"

#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace wce::rhi {
namespace {

// ---------------------------------------------------------------------------
// GLSL shaders (std140 UBO "CB" == RenderUniforms.hpp struct layout)
// ---------------------------------------------------------------------------

const char* kTerrainVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec4 aSplatLo;
layout(location = 5) in vec4 aSplatHi;
layout(location = 3) in float aWalkable;
layout(location = 4) in float aBlight;

layout(std140) uniform CB {
    mat4 uVP;
    mat4 uLightVP;
    vec4 uMapParams;
    vec4 uFlags0;
    vec4 uFlags1;
    vec4 uFlags2;
    vec4 uBrush;
    vec4 uSunDir4;
    vec4 uSunColor4;
    vec4 uAmbientColor4;
    vec4 uCamPos4;
    vec4 uFogColor4;
    vec4 uWaterColor4;
};

out vec3 vPos;
out vec3 vNorm;
out vec4 vSplatLo;
out vec4 vSplatHi;
out float vWalkable;
out float vBlight;
out vec4 vLightSpacePos;

void main() {
    vPos = aPos;
    vNorm = aNorm;
    vSplatLo = aSplatLo;
    vSplatHi = aSplatHi;
    vWalkable = aWalkable;
    vBlight = aBlight;
    vLightSpacePos = uLightVP * vec4(aPos, 1.0);
    gl_Position = uVP * vec4(aPos, 1.0);
}
)GLSL";

const char* kTerrainFS = R"GLSL(
#version 330 core
in vec3 vPos;
in vec3 vNorm;
in vec4 vSplatLo;
in vec4 vSplatHi;
in float vWalkable;
in float vBlight;
in vec4 vLightSpacePos;

layout(std140) uniform CB {
    mat4 uVP;
    mat4 uLightVP;
    vec4 uMapParams;
    vec4 uFlags0;
    vec4 uFlags1;
    vec4 uFlags2;
    vec4 uBrush;
    vec4 uSunDir4;
    vec4 uSunColor4;
    vec4 uAmbientColor4;
    vec4 uCamPos4;
    vec4 uFogColor4;
    vec4 uWaterColor4;
};

uniform sampler2D uFogTex;
uniform sampler2D uShadowTex;
uniform sampler2D uGrassTex;
uniform sampler2D uDirtTex;
uniform sampler2D uStoneTex;
uniform sampler2D uSnowTex;
uniform sampler2D uCliffTex;
uniform sampler2D uGrassHiTex;
uniform sampler2D uDirtHiTex;
uniform sampler2D uStoneHiTex;
uniform sampler2D uSnowHiTex;
uniform sampler2D uGrassNormalTex;
uniform sampler2D uDirtNormalTex;
uniform sampler2D uStoneNormalTex;
uniform sampler2D uSnowNormalTex;
uniform sampler2D uCliffNormalTex;

out vec4 FragColor;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float computeShadow(vec4 lsPos, float ndl) {
    vec3 proj = lsPos.xyz / max(lsPos.w, 0.0001);
    proj = proj * 0.5 + 0.5;
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) return 0.0;
    float bias = max(0.004 * (1.0 - ndl), 0.0015);
    float sh = 0.0;
    vec2 texel = vec2(1.0 / 1024.0);
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float d = texture(uShadowTex, proj.xy + vec2(x, y) * texel).r;
            sh += (proj.z - bias > d) ? 1.0 : 0.0;
        }
    }
    return sh / 9.0;
}

void main() {
    vec2 uMapSize = uMapParams.xy;
    int uUseFog = int(uMapParams.z + 0.5);
    int uUseShadows = int(uMapParams.w + 0.5);
    int uShowGrid = int(uFlags0.x + 0.5);
    int uShowWalkable = int(uFlags0.y + 0.5);
    int uShowBrush = int(uFlags0.z + 0.5);
    int uTileset = int(uFlags0.w + 0.5);
    int uCliffType = int(uFlags1.x + 0.5);
    float uTerrainRoughness = uFlags1.y;
    float uTerrainNormalStrength = uFlags1.z;
    int uUseTerrainTex = int(uFlags1.w + 0.5);
    int uUseTerrainNormal = int(uFlags2.x + 0.5);
    int uBrushShape = int(uFlags2.y + 0.5);
    int uEnableWater = int(uFlags2.z + 0.5);
    float uWaterLevel = uFlags2.w;
    vec2 uBrushPos = uBrush.xy;
    float uBrushRadius = uBrush.z;
    float uWaterTime = uBrush.w;
    vec3 uSunDir = uSunDir4.xyz;
    float uSunIntensity = uSunDir4.w;
    vec3 uSunColor = uSunColor4.rgb;
    float uAmbientIntensity = uSunColor4.w;
    vec3 uAmbientColor = uAmbientColor4.rgb;
    vec3 uCamPos = uCamPos4.xyz;
    float uFogDensity = uCamPos4.w;
    vec3 uFogColor = uFogColor4.rgb;
    vec3 uWaterColor = uWaterColor4.rgb;

    vec4 w0 = vSplatLo;
    vec4 w1 = vSplatHi;
    float wsum = max(w0.x + w0.y + w0.z + w0.w + w1.x + w1.y + w1.z + w1.w, 0.001);
    w0 /= wsum;
    w1 /= wsum;

    vec3 geomN = normalize(vNorm);
    float slope = 1.0 - clamp(geomN.y, 0.0, 1.0);
    float cliffW = smoothstep(0.18, 0.55, slope);

    vec3 groundTint = vec3(1.0);
    if (uTileset == 1) groundTint = vec3(0.86, 1.10, 0.82);
    else if (uTileset == 2) groundTint = vec3(0.88, 0.98, 1.14);
    else if (uTileset == 3) groundTint = vec3(1.16, 0.92, 0.76);
    vec3 cliffTint = vec3(1.0);
    if (uCliffType == 1) cliffTint = vec3(0.96, 1.00, 1.06);
    else if (uCliffType == 2) cliffTint = vec3(1.06, 0.94, 0.90);
    else if (uCliffType == 3) cliffTint = vec3(1.06, 1.00, 0.92);

    vec2 tuv = vPos.xz * 0.36;
    vec2 dTuvX = dFdx(tuv);
    vec2 dTuvY = dFdy(tuv);
    vec2 cuv = vec2((vPos.x + vPos.z) * 0.32, vPos.y * 0.45);
    vec2 dCuvX = dFdx(cuv);
    vec2 dCuvY = dFdy(cuv);

    vec3 albedo;
    if (uUseTerrainTex != 0) {
        albedo = vec3(0.0);
        if (w0.x > 0.001) albedo += textureGrad(uGrassTex, tuv, dTuvX, dTuvY).rgb * w0.x;
        if (w0.y > 0.001) albedo += textureGrad(uDirtTex,  tuv, dTuvX, dTuvY).rgb * w0.y;
        if (w0.z > 0.001) albedo += textureGrad(uStoneTex, tuv, dTuvX, dTuvY).rgb * w0.z;
        if (w0.w > 0.001) albedo += textureGrad(uSnowTex,  tuv, dTuvX, dTuvY).rgb * w0.w;
        if (w1.x > 0.001) albedo += textureGrad(uGrassHiTex, vPos.xz * 0.52 + vec2(0.17, 0.31), dTuvX * (0.52 / 0.36), dTuvY * (0.52 / 0.36)).rgb * vec3(1.28, 0.90, 0.52) * w1.x;
        if (w1.y > 0.001) albedo += textureGrad(uDirtHiTex,  vPos.xz * 0.63 + vec2(0.41, 0.09), dTuvX * (0.63 / 0.36), dTuvY * (0.63 / 0.36)).rgb * vec3(0.72, 1.02, 0.66) * w1.y;
        if (w1.z > 0.001) albedo += textureGrad(uStoneHiTex, vPos.xz * 0.47 + vec2(0.73, 0.57), dTuvX * (0.47 / 0.36), dTuvY * (0.47 / 0.36)).rgb * vec3(1.16, 0.62, 0.54) * w1.z;
        if (w1.w > 0.001) albedo += textureGrad(uSnowHiTex,  vPos.xz * 0.58 + vec2(0.29, 0.81), dTuvX * (0.58 / 0.36), dTuvY * (0.58 / 0.36)).rgb * vec3(0.78, 0.92, 1.20) * w1.w;
        albedo *= groundTint;
        if (cliffW > 0.001) {
            vec3 cCliff = textureGrad(uCliffTex, cuv, dCuvX, dCuvY).rgb * cliffTint;
            albedo = mix(albedo, cCliff, cliffW);
        }
    } else {
        float n = hash21(floor(vPos.xz * 6.0)) * 0.08 - 0.04;
        vec3 cGrass = (vec3(0.22, 0.48, 0.19) + n) * groundTint;
        vec3 cDirt  = (vec3(0.49, 0.38, 0.25) + n) * groundTint;
        vec3 cStone = (vec3(0.42, 0.44, 0.47) + n) * groundTint;
        vec3 cSnow  = (vec3(0.75, 0.85, 0.92) + n) * groundTint;
        vec3 cCliff = vec3(0.29, 0.28, 0.27) * (0.92 + 0.08 * sin(vPos.y * 8.0)) * cliffTint;
        vec3 cAutumn = cGrass * vec3(1.28, 0.90, 0.52);
        vec3 cMoss   = cDirt  * vec3(0.72, 1.02, 0.66);
        vec3 cScorch = cStone * vec3(1.16, 0.62, 0.54);
        vec3 cIce    = cSnow  * vec3(0.78, 0.92, 1.20);
        albedo = cGrass * w0.x + cDirt * w0.y + cStone * w0.z + cSnow * w0.w
               + cAutumn * w1.x + cMoss * w1.y + cScorch * w1.z + cIce * w1.w;
        albedo = mix(albedo, cCliff, cliffW);
    }

    albedo = mix(albedo, vec3(0.19, 0.11, 0.22), clamp(vBlight, 0.0, 1.0) * 0.78);

    if (uEnableWater != 0 && vPos.y < uWaterLevel + 0.18) {
        float wet = clamp((uWaterLevel + 0.18 - vPos.y) / 0.35, 0.0, 1.0);
        albedo = mix(albedo, albedo * vec3(0.58, 0.54, 0.46), wet * 0.75);
    }

    vec3 N = geomN;
    if (uUseTerrainNormal != 0) {
        float nw0 = w0.x + w1.x;
        float nw1 = w0.y + w1.y;
        float nw2 = w0.z + w1.z;
        float nw3 = w0.w + w1.w;
        vec3 ts = vec3(0.0);
        if (nw0 > 0.001) ts += (textureGrad(uGrassNormalTex, tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw0;
        if (nw1 > 0.001) ts += (textureGrad(uDirtNormalTex,  tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw1;
        if (nw2 > 0.001) ts += (textureGrad(uStoneNormalTex, tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw2;
        if (nw3 > 0.001) ts += (textureGrad(uSnowNormalTex,  tuv, dTuvX, dTuvY).rgb * 2.0 - 1.0) * nw3;
        if (cliffW > 0.001) {
            vec3 nCliff = textureGrad(uCliffNormalTex, cuv, dCuvX, dCuvY).rgb * 2.0 - 1.0;
            ts = mix(ts, nCliff, cliffW);
        }
        vec3 T = normalize(cross(vec3(0.0, 1.0, 0.0), N) + vec3(1e-4, 0.0, 0.0));
        vec3 B = cross(N, T);
        N = normalize(T * ts.x + B * ts.y + N * max(ts.z, 0.15));
        N = normalize(mix(geomN, N, clamp(uTerrainNormalStrength, 0.0, 2.0)));
    }
    vec3 L = normalize(uSunDir);
    float ndl = max(dot(N, L), 0.0);
    float shadow = (uUseShadows != 0 && ndl > 0.001) ? computeShadow(vLightSpacePos, ndl) : 0.0;
    vec3 lit = albedo * (uAmbientColor * uAmbientIntensity * 2.1 + uSunColor * uSunIntensity * 0.72 * ndl * (1.0 - 0.58 * shadow));
    vec3 V = normalize(uCamPos - vPos);
    vec3 H = normalize(L + V);
    float specPower = mix(96.0, 8.0, clamp(uTerrainRoughness, 0.0, 1.0));
    float specScale = mix(0.20, 0.012, clamp(uTerrainRoughness, 0.0, 1.0));
    lit += uSunColor * uSunIntensity * pow(max(dot(N, H), 0.0), specPower) * specScale * (1.0 - shadow);

    if (uEnableWater != 0) {
        float wDepth = uWaterLevel - vPos.y;
        if (wDepth > 0.0) {
            float shallow = exp(-wDepth * 1.9);
            vec3 shallowCol = lit * vec3(0.62, 0.90, 0.98) + uWaterColor * 0.22;
            vec3 deepCol = uWaterColor * 0.42 + vec3(0.02, 0.05, 0.09);
            lit = mix(deepCol, shallowCol, shallow);
        }
        float band = 1.0 - smoothstep(0.0, 0.14, abs(wDepth));
        float ripple = 0.55 + 0.45 * sin(vPos.x * 2.6 + vPos.z * 2.1 + uWaterTime * 1.4);
        lit += vec3(0.85, 0.95, 1.0) * band * ripple * 0.32;
    }

    if (uShowGrid != 0) {
        vec2 g = abs(fract(vPos.xz) - 0.5);
        float line = smoothstep(0.46, 0.5, max(g.x, g.y));
        lit = mix(lit, vec3(0.08, 0.12, 0.08), line * 0.22);
    }

    if (uShowWalkable != 0 && vWalkable < 0.5) {
        lit = mix(lit, vec3(0.95, 0.18, 0.18), 0.55);
    }

    if (uShowBrush != 0) {
        vec2 bd = abs(vPos.xz - uBrushPos);
        float d = (uBrushShape == 1) ? max(bd.x, bd.y)
                : (uBrushShape == 2) ? (bd.x + bd.y)
                : length(bd);
        if (abs(d - uBrushRadius) < 0.14) {
            lit = mix(lit, vec3(0.2, 0.95, 1.0), 0.85);
        }
    }

    if (uUseFog != 0) {
        vec2 uv = clamp(vPos.xz / max(uMapSize, vec2(1.0)), 0.0, 1.0);
        float fog = texture(uFogTex, uv).r;
        float vis = mix(0.22, 1.0, fog);
        lit *= vis;
    }

    float dist = length(vPos - uCamPos);
    float atm = clamp(1.0 - exp(-dist * uFogDensity), 0.0, 0.45);
    lit = mix(lit, uFogColor, atm);

    FragColor = vec4(lit, 1.0);
}
)GLSL";

const char* kShadowVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(std140) uniform CB {
    mat4 uLightVP;
    mat4 uModel;
};
void main() {
    gl_Position = uLightVP * uModel * vec4(aPos, 1.0);
}
)GLSL";

const char* kShadowFS = R"GLSL(
#version 330 core
void main() {}
)GLSL";

const char* kEntityVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;

layout(std140) uniform CB {
    mat4 uVP;
    mat4 uModel;
    vec4 uColor;
    vec4 uParams;
};

out vec3 vNorm;
out vec3 vWorldPos;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vNorm = mat3(uModel) * aNorm;
    gl_Position = uVP * wp;
}
)GLSL";

const char* kEntityFS = R"GLSL(
#version 330 core
in vec3 vNorm;
in vec3 vWorldPos;

layout(std140) uniform CB {
    mat4 uVP;
    mat4 uModel;
    vec4 uColor;
    vec4 uParams;
};

out vec4 FragColor;

void main() {
    float uEmissive = uParams.x;
    vec3 N = normalize(vNorm);
    vec3 L = normalize(vec3(0.55, 0.85, 0.45));
    float ndl = max(dot(N, L), 0.0);
    float rim = 0.25 + 0.75 * ndl;
    vec3 col = uColor.rgb * mix(rim, 1.0, uEmissive);
    FragColor = vec4(col, uColor.a);
}
)GLSL";

const char* kSkinnedVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aColor;
layout(location = 4) in vec4 aJoints;
layout(location = 5) in vec4 aWeights;

layout(std140) uniform CB {
    mat4 uVP;
    mat4 uLightVP;
    mat4 uModel;
    mat4 uJoints[32];
    vec4 uMapParams;
    vec4 uSunDir4;
    vec4 uCamPos4;
    vec4 uFogColor4;
    vec4 uTeamTint4;
    vec4 uParams;
    vec4 uProcParams;
    vec4 uProcColor;
};

out vec3 vWorldPos;
out vec3 vNorm;
out vec2 vUv;
out vec4 vColor;
out vec4 vLightSpacePos;

void main() {
    ivec4 j = clamp(ivec4(aJoints + 0.5), ivec4(0), ivec4(31));
    vec4 w = aWeights;
    float wSum = w.x + w.y + w.z + w.w;
    vec4 sp = vec4(aPos, 1.0);
    vec3 sn = aNorm;
    if (wSum > 0.001) {
        mat4 skinM = w.x * uJoints[j.x] + w.y * uJoints[j.y] + w.z * uJoints[j.z] + w.w * uJoints[j.w];
        sp = skinM * sp;
        sn = mat3(skinM) * sn;
    }
    vec4 wp = uModel * sp;
    vWorldPos = wp.xyz;
    vNorm = normalize(mat3(uModel) * sn);
    vUv = aUv;
    vColor = aColor;
    vLightSpacePos = uLightVP * wp;
    gl_Position = uVP * wp;
}
)GLSL";

const char* kSkinnedFS = R"GLSL(
#version 330 core
in vec3 vWorldPos;
in vec3 vNorm;
in vec2 vUv;
in vec4 vColor;
in vec4 vLightSpacePos;

layout(std140) uniform CB {
    mat4 uVP;
    mat4 uLightVP;
    mat4 uModel;
    mat4 uJoints[32];
    vec4 uMapParams;
    vec4 uSunDir4;
    vec4 uCamPos4;
    vec4 uFogColor4;
    vec4 uTeamTint4;
    vec4 uParams;
    vec4 uProcParams;
    vec4 uProcColor;
};

uniform sampler2D uBaseColorTex;
uniform sampler2D uMetalRoughTex;
uniform sampler2D uShadowTex;
uniform sampler2D uFogTex;

out vec4 FragColor;

float computeShadowSkinned(vec4 lsPos, float ndl) {
    vec3 proj = lsPos.xyz / max(lsPos.w, 0.0001);
    proj = proj * 0.5 + 0.5;
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) return 0.0;
    float bias = max(0.004 * (1.0 - ndl), 0.0015);
    float sh = 0.0;
    vec2 texel = vec2(1.0 / 1024.0);
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float d = texture(uShadowTex, proj.xy + vec2(x, y) * texel).r;
            sh += (proj.z - bias > d) ? 1.0 : 0.0;
        }
    }
    return sh / 9.0;
}

void main() {
    int uHasBaseTex = int(uParams.z + 0.5);
    int uHasMrTex = int(uParams.w + 0.5);
    int uUseShadows = int(uMapParams.w + 0.5);
    int uUseFog = int(uMapParams.z + 0.5);
    vec2 uMapSize = uMapParams.xy;
    vec3 uSunDir = uSunDir4.xyz;
    vec3 uCamPos = uCamPos4.xyz;
    float uFogDensity = uCamPos4.w;
    vec3 uFogColor = uFogColor4.rgb;
    float uHitFlash = clamp(uFogColor4.w, 0.0, 1.0);
    vec4 uTeamTint = uTeamTint4;
    float uTeamBlend = uParams.x;
    float uEmissive = uParams.y;

    vec4 baseSample = (uHasBaseTex != 0) ? texture(uBaseColorTex, vUv) : vec4(1.0);
    vec3 albedo = baseSample.rgb * vColor.rgb;
    if (uTeamBlend > 0.001) {
        albedo = mix(albedo, albedo * uTeamTint.rgb * 1.25, uTeamBlend);
    }

    float roughness = 0.55;
    float metallic = 0.15;
    if (uHasMrTex != 0) {
        vec4 mr = texture(uMetalRoughTex, vUv);
        roughness = clamp(mr.g, 0.08, 1.0);
        metallic  = clamp(mr.b, 0.0, 1.0);
    }

    vec3 N = normalize(vNorm);
    vec3 L = normalize(uSunDir);
    vec3 V = normalize(uCamPos - vWorldPos);
    vec3 H = normalize(L + V);

    float ndl = max(dot(N, L), 0.0);
    float ndh = max(dot(N, H), 0.0);
    float ndv = max(dot(N, V), 0.0);

    float shadow = (uUseShadows != 0 && ndl > 0.001) ? computeShadowSkinned(vLightSpacePos, ndl) : 0.0;

    vec3 hemi = mix(vec3(0.24, 0.23, 0.25), vec3(0.46, 0.52, 0.62), N.y * 0.5 + 0.5);
    vec3 diffColor = albedo * (1.0 - metallic * 0.65);
    vec3 specColor = mix(vec3(0.08), albedo, metallic);
    float shininess = mix(96.0, 8.0, roughness);
    float spec = pow(ndh, shininess) * (1.15 - roughness * 0.75);
    float fresnel = pow(1.0 - ndv, 3.0) * (0.18 + 0.28 * metallic);

    vec3 lit = diffColor * (hemi + vec3(0.95, 0.92, 0.86) * ndl * (1.0 - 0.55 * shadow))
             + specColor * spec * (1.0 - 0.65 * shadow) * 1.15
             + mix(vec3(0.45, 0.58, 0.75), uTeamTint.rgb, 0.35) * fresnel;

    lit = mix(lit, albedo * 1.25, clamp(uEmissive, 0.0, 1.0));
    float uProcStrength = clamp(uProcParams.x, 0.0, 1.0);
    if (uProcStrength > 0.001) {
        float h = vUv.y * 14.0 + vWorldPos.y * 5.5 - uProcParams.y * 6.5;
        float band = pow(0.5 + 0.5 * sin(h), 5.0);
        float band2 = pow(0.5 + 0.5 * sin(h * 0.53 + 1.7), 7.0);
        float rimSheen = pow(1.0 - ndv, 2.2);
        float sheen = uProcStrength * (band * 0.85 + band2 * 0.55 + rimSheen * 1.15 + 0.10);
        vec3 procCol = max(uProcColor.rgb, vec3(0.05));
        lit += procCol * sheen * 1.55 + procCol * albedo * uProcStrength * 0.35;
    }
    if (uHitFlash > 0.001) {
        float rimBoost = 0.42 + 0.58 * pow(1.0 - ndv, 2.0);
        vec3 flashCol = mix(vec3(1.0, 0.94, 0.80), vec3(1.0, 1.0, 1.0), rimBoost);
        lit = mix(lit, flashCol * 1.22, clamp(uHitFlash * (0.55 + 0.35 * rimBoost), 0.0, 0.88));
    }

    if (uUseFog != 0) {
        vec2 fuv = clamp(vWorldPos.xz / max(uMapSize, vec2(1.0)), 0.0, 1.0);
        float fog = texture(uFogTex, fuv).r;
        lit *= mix(0.25, 1.0, fog);
    }

    float dist = length(vWorldPos - uCamPos);
    float atm = clamp(1.0 - exp(-dist * uFogDensity), 0.0, 0.42);
    lit = mix(lit, uFogColor, atm);

    FragColor = vec4(lit, baseSample.a * uTeamTint.a);
}
)GLSL";

const char* kSkinnedShadowVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 4) in vec4 aJoints;
layout(location = 5) in vec4 aWeights;

layout(std140) uniform CB {
    mat4 uLightVP;
    mat4 uModel;
    mat4 uJoints[32];
};

void main() {
    ivec4 j = clamp(ivec4(aJoints + 0.5), ivec4(0), ivec4(31));
    vec4 w = aWeights;
    float wSum = w.x + w.y + w.z + w.w;
    mat4 skinM = (wSum > 0.001)
        ? (w.x * uJoints[j.x] + w.y * uJoints[j.y] + w.z * uJoints[j.z] + w.w * uJoints[j.w])
        : mat4(1.0);
    gl_Position = uLightVP * uModel * skinM * vec4(aPos, 1.0);
}
)GLSL";

const char* kFxQuadVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;

layout(std140) uniform CB {
    mat4 uVP;
    mat4 uModel;
    vec4 uUvTransform;
    vec4 uTint;
    vec4 uParams;
};

out vec2 vUv;
out vec2 vLocalUv;

void main() {
    vec2 uUvOffset = uUvTransform.xy;
    vec2 uUvScale = uUvTransform.zw;
    vUv = aUv * uUvScale + uUvOffset;
    vLocalUv = aUv;
    gl_Position = uVP * uModel * vec4(aPos, 1.0);
}
)GLSL";

const char* kFxQuadFS = R"GLSL(
#version 330 core
in vec2 vUv;
in vec2 vLocalUv;
layout(std140) uniform CB {
    mat4 uVP;
    mat4 uModel;
    vec4 uUvTransform;
    vec4 uTint;
    vec4 uParams;
};
uniform sampler2D uTex;
out vec4 FragColor;

void main() {
    vec4 s = texture(uTex, vUv);
    if (uParams.y > 0.001) {
        float dist = length(vLocalUv - vec2(0.5, 0.5));
        float edgeMask = smoothstep(0.50, 0.34, dist);
        s.a *= mix(1.0, edgeMask * edgeMask, clamp(uParams.y, 0.0, 1.0));
    }
    s *= uTint;
    if (uParams.z > 0.001) {
        float luma = dot(s.rgb, vec3(0.299, 0.587, 0.114));
        float hot = pow(clamp(luma, 0.0, 1.0), 2.2) * uParams.z;
        s.rgb = s.rgb * (1.0 + uParams.z * 0.42 * luma) + vec3(1.0, 0.98, 0.92) * (hot * 0.48);
    }
    if (s.a < 0.003) discard;
    FragColor = s;
}
)GLSL";

const char* kSkyVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
out vec2 vNdc;
void main() {
    vNdc = aPos.xy;
    gl_Position = vec4(aPos.xy, 1.0, 1.0);
}
)GLSL";

const char* kSkyFS = R"GLSL(
#version 330 core
in vec2 vNdc;
layout(std140) uniform CB {
    vec4 uCamForward4;
    vec4 uCamRight4;
    vec4 uCamUp4;
    vec4 uParams;
    vec4 uSunDir4;
    vec4 uSkyTop4;
    vec4 uSkyHorizon4;
};
out vec4 FragColor;

float hash13(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

void main() {
    vec3 uCamForward = uCamForward4.xyz;
    vec3 uCamRight = uCamRight4.xyz;
    vec3 uCamUp = uCamUp4.xyz;
    float uTanHalfFov = uParams.x;
    float uAspect = uParams.y;
    int uOrtho = int(uParams.z + 0.5);
    float uNight = uParams.w;
    vec3 uSunDir = uSunDir4.xyz;
    vec3 uSkyTop = uSkyTop4.xyz;
    vec3 uSkyHorizon = uSkyHorizon4.xyz;

    vec3 dir = (uOrtho != 0)
        ? normalize(uCamForward)
        : normalize(uCamForward + uCamRight * (vNdc.x * uTanHalfFov * uAspect) + uCamUp * (vNdc.y * uTanHalfFov));
    float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 sky = mix(uSkyHorizon, uSkyTop, pow(h, 0.72));
    sky += uSkyHorizon * 0.22 * smoothstep(0.66, 0.5, h);
    float sd = max(dot(dir, normalize(uSunDir)), 0.0);
    sky += vec3(1.0, 0.88, 0.66) * (pow(sd, 360.0) * 1.6 + pow(sd, 20.0) * 0.18) * (1.0 - 0.7 * uNight);
    if (uNight > 0.01) {
        vec3 cell = floor(dir * 220.0);
        float star = step(0.9972, hash13(cell));
        sky += vec3(0.85, 0.92, 1.0) * star * uNight * smoothstep(0.40, 0.62, h);
    }
    FragColor = vec4(clamp(sky, 0.0, 1.0), 1.0);
}
)GLSL";

const char* kPostVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
out vec2 vUv;
void main() {
    vUv = aPos.xy * 0.5 + 0.5;
    gl_Position = vec4(aPos.xy, 0.0, 1.0);
}
)GLSL";

const char* kPostFS = R"GLSL(
#version 330 core
in vec2 vUv;
layout(std140) uniform CB {
    vec4 uParams;
};
uniform sampler2D uSceneTex;
out vec4 FragColor;

vec3 extractBright(vec3 rgb) {
    float luma = dot(rgb, vec3(0.299, 0.587, 0.114));
    float peak = max(rgb.r, max(rgb.g, rgb.b));
    float energy = max(luma, peak * 0.90);
    float w = smoothstep(0.64, 0.98, energy);
    return rgb * (w * w);
}

void main() {
    vec2 uTexel = uParams.xy;
    float uVignette = uParams.z;
    float uNight = uParams.w;
    vec3 c = texture(uSceneTex, vUv).rgb;
    vec3 n = texture(uSceneTex, vUv + vec2(uTexel.x, 0.0)).rgb
           + texture(uSceneTex, vUv - vec2(uTexel.x, 0.0)).rgb
           + texture(uSceneTex, vUv + vec2(0.0, uTexel.y)).rgb
           + texture(uSceneTex, vUv - vec2(0.0, uTexel.y)).rgb;
    c = clamp(c + (c - n * 0.25) * 0.20, 0.0, 1.0);

    vec3 bNear = extractBright(c) * 0.28;
    vec3 bWide = vec3(0.0);
    vec2 dir6[6] = vec2[6](
        vec2( 1.000,  0.000), vec2( 0.500,  0.866), vec2(-0.500,  0.866),
        vec2(-1.000,  0.000), vec2(-0.500, -0.866), vec2( 0.500, -0.866)
    );
    vec2 dir6Rot[6] = vec2[6](
        vec2( 0.866,  0.500), vec2( 0.000,  1.000), vec2(-0.866,  0.500),
        vec2(-0.866, -0.500), vec2( 0.000, -1.000), vec2( 0.866, -0.500)
    );
    for (int k = 0; k < 6; ++k) {
        bNear += extractBright(texture(uSceneTex, vUv + dir6[k] * (uTexel * 3.0)).rgb) * 0.12;
        bWide += extractBright(texture(uSceneTex, vUv + dir6Rot[k] * (uTexel * 7.8)).rgb) * 0.1667;
    }
    vec3 bloom = bNear * 0.36 + bWide * 0.28;
    c = (c + bloom) / (1.0 + bloom * 0.32);

    c = mix(c, c * c * (3.0 - 2.0 * c), 0.14);
    vec2 q = vUv - 0.5;
    float vig = 1.0 - dot(q, q) * (1.35 * uVignette);
    c *= clamp(vig, 0.0, 1.0);
    c *= mix(vec3(1.0), vec3(0.90, 0.94, 1.08), uNight);
    FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
)GLSL";

const char* kEntityInstancedVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec4 iModel0;
layout(location = 3) in vec4 iModel1;
layout(location = 4) in vec4 iModel2;
layout(location = 5) in vec4 iModel3;
layout(location = 6) in vec4 iColor;
layout(location = 7) in vec4 iParams;

layout(std140) uniform CB {
    mat4 uVP;
    vec4 uCamPos;
};

out vec3 vNorm;
out vec4 vColor;
out vec4 vParams;
out vec3 vLocalPos;
out vec3 vWorldPos;

void main() {
    vec4 wp = iModel0 * aPos.x + iModel1 * aPos.y + iModel2 * aPos.z + iModel3;
    vNorm = iModel0.xyz * aNorm.x + iModel1.xyz * aNorm.y + iModel2.xyz * aNorm.z;
    vColor = iColor;
    vParams = iParams;
    vLocalPos = aPos;
    vWorldPos = wp.xyz;
    gl_Position = uVP * wp;
}
)GLSL";

const char* kEntityInstancedFS = R"GLSL(
#version 330 core
layout(std140) uniform CB {
    mat4 uVP;
    vec4 uCamPos;
};

in vec3 vNorm;
in vec4 vColor;
in vec4 vParams;
in vec3 vLocalPos;
in vec3 vWorldPos;

out vec4 FragColor;

void main() {
    vec3 col = vColor.rgb;
    float alpha = vColor.a;
    int mode = int(vParams.y + 0.5);
    float phase = vParams.z;
    float heat = max(vParams.w, 0.35);

    if (mode == 1) {
        float y = clamp(vLocalPos.y, 0.0, 1.0);
        float vFade = smoothstep(0.0, 0.14, y) * pow(smoothstep(1.0, 0.06, y), 1.35);
        vec3 cylN = normalize(vec3(vNorm.x, 0.0, vNorm.z) + vec3(1e-5, 0.0, 0.0));
        vec3 viewXZ = normalize(vec3(uCamPos.x - vWorldPos.x, 0.0, uCamPos.z - vWorldPos.z) + vec3(1e-5, 0.0, 0.0));
        float facing = clamp(abs(dot(cylN, viewXZ)), 0.0, 1.0);
        float edgeSoft = pow(facing, 1.45);
        float spine = pow(facing, 3.8);
        float ang = atan(vLocalPos.z, vLocalPos.x);
        float helix1 = 0.5 + 0.5 * sin(ang * 4.0 - y * 10.0 - phase * 5.2);
        float helix2 = 0.5 + 0.5 * sin(ang * 7.0 + y * 14.0 - phase * 7.8);
        float plasma = 0.62 + 0.42 * pow(helix1, 2.0) + 0.24 * pow(helix2, 3.0);
        float baseFlare = exp(-y * 5.5) * 0.55;
        float core = clamp(pow(helix1, 3.0) * 0.45 + spine * 0.45 + baseFlare, 0.0, 1.0) * heat;
        col = col * plasma + vec3(1.0, 0.98, 0.92) * (core * 0.62);
        alpha *= clamp(vFade * edgeSoft * (0.82 + 0.32 * plasma + baseFlare), 0.0, 1.0);
    } else if (mode == 2) {
        float r = length(vLocalPos.xz);
        float u = clamp((r - 0.66) / 0.34, 0.0, 1.0);
        float env = pow(max(sin(u * 3.14159265), 0.0), 1.35);
        float crest = exp(-pow((u - 0.78) / 0.13, 2.0));
        float ang = atan(vLocalPos.z, vLocalPos.x);
        float ripple = 0.86 + 0.18 * sin(ang * 10.0 + phase * 6.0) * sin(u * 3.14159265);
        col = col * (0.85 + 0.55 * crest) * ripple + vec3(1.0, 0.98, 0.92) * (crest * heat * 0.58);
        alpha *= clamp(env * (0.75 + 0.45 * crest), 0.0, 1.0);
    } else if (mode == 3) {
        float ang = atan(vLocalPos.x, vLocalPos.z);
        float u = clamp((ang + 1.30) / 2.60, 0.0, 1.0);
        float r = length(vLocalPos.xz);
        float outerEdge = smoothstep(0.45, 0.92, r);
        float trailFade = pow(u, 1.45) * smoothstep(1.0, 0.88, u);
        float streaks = 0.78 + 0.28 * sin(r * 26.0 - u * 12.0 + phase * 9.0);
        float leadHot = pow(u, 3.2) * pow(outerEdge, 1.6);
        col = col * (0.75 + 0.65 * outerEdge) * streaks + vec3(1.0, 0.98, 0.90) * (leadHot * heat * 0.85);
        alpha *= clamp(trailFade * (0.35 + 0.85 * outerEdge), 0.0, 1.0);
    } else if (mode == 4) {
        float r = clamp(length(vLocalPos) / 0.85, 0.0, 1.0);
        float core = exp(-r * r * 3.2);
        col = mix(col * 1.15, vec3(1.0, 0.99, 0.94), core * heat * 0.78);
        alpha *= clamp(1.05 - 0.35 * r * r, 0.0, 1.0);
    } else if (mode == 5) {
        float y = clamp(vLocalPos.y, 0.0, 1.0);
        float vFade = smoothstep(0.0, 0.06, y) * pow(smoothstep(1.0, 0.015, y), 1.80);
        vec3 cylN = normalize(vec3(vNorm.x, 0.0, vNorm.z) + vec3(1e-5, 0.0, 0.0));
        vec3 viewXZ = normalize(vec3(uCamPos.x - vWorldPos.x, 0.0, uCamPos.z - vWorldPos.z) + vec3(1e-5, 0.0, 0.0));
        float facing = clamp(abs(dot(cylN, viewXZ)), 0.0, 1.0);
        float edgeSoft = pow(facing, 1.75);
        float spine = pow(facing, 4.5);
        float ang = atan(vLocalPos.z, vLocalPos.x);
        float rays = 0.76 + 0.24 * pow(0.5 + 0.5 * sin(ang * 6.0 + phase * 1.1), 2.0);
        float ribbon = 0.5 + 0.5 * sin(ang * 3.0 - y * 11.0 - phase * 3.6);
        float shimmer = 0.82 + 0.32 * pow(ribbon, 3.0);
        float baseFlare = exp(-y * 7.2) * 0.92;
        float breathe = 0.93 + 0.07 * sin(phase * 2.6);
        float hotCore = clamp(spine * 0.62 + baseFlare * 0.48 + pow(ribbon, 4.0) * 0.22, 0.0, 1.0) * heat;
        col = col * (0.95 + 0.48 * rays * shimmer) + vec3(1.0, 0.98, 0.92) * (hotCore * 0.72);
        alpha *= clamp(vFade * edgeSoft * (0.78 + 0.34 * shimmer + baseFlare * 0.62) * breathe, 0.0, 1.0);
    } else {
        vec3 N = normalize(vNorm);
        vec3 L = normalize(vec3(0.55, 0.85, 0.45));
        float ndl = max(dot(N, L), 0.0);
        float rim = 0.25 + 0.75 * ndl;
        col = col * mix(rim, 1.0, vParams.x);
    }
    FragColor = vec4(col, alpha);
}
)GLSL";

// ---------------------------------------------------------------------------

constexpr int kNumPrograms = static_cast<int>(Program::Count);

const char* ProgramVSSource(int idx) {
    switch (static_cast<Program>(idx)) {
        case Program::Terrain: return kTerrainVS;
        case Program::Entity: return kEntityVS;
        case Program::Shadow: return kShadowVS;
        case Program::Skinned: return kSkinnedVS;
        case Program::SkinnedShadow: return kSkinnedShadowVS;
        case Program::FxQuad: return kFxQuadVS;
        case Program::Sky: return kSkyVS;
        case Program::Post: return kPostVS;
        case Program::EntityInstanced: return kEntityInstancedVS;
        default: return nullptr;
    }
}

const char* ProgramFSSource(int idx) {
    switch (static_cast<Program>(idx)) {
        case Program::Terrain: return kTerrainFS;
        case Program::Entity: return kEntityFS;
        case Program::Shadow: return kShadowFS;
        case Program::Skinned: return kSkinnedFS;
        case Program::SkinnedShadow: return kShadowFS;
        case Program::FxQuad: return kFxQuadFS;
        case Program::Sky: return kSkyFS;
        case Program::Post: return kPostFS;
        case Program::EntityInstanced: return kEntityInstancedFS;
        default: return nullptr;
    }
}

uint32_t ProgramUniformSize(int idx) {
    switch (static_cast<Program>(idx)) {
        case Program::Terrain: return sizeof(TerrainUniforms);
        case Program::Entity: return sizeof(EntityUniforms);
        case Program::Shadow: return sizeof(ShadowUniforms);
        case Program::Skinned: return sizeof(SkinnedUniforms);
        case Program::SkinnedShadow: return sizeof(SkinnedShadowUniforms);
        case Program::FxQuad: return sizeof(FxQuadUniforms);
        case Program::Sky: return sizeof(SkyUniforms);
        case Program::Post: return sizeof(PostUniforms);
        case Program::EntityInstanced: return sizeof(EntityInstancedUniforms);
        default: return 0;
    }
}

// Static sampler name -> texture unit table (must match the HLSL register(tN) layout).
struct SamplerBinding { const char* name; int unit; };

const SamplerBinding* ProgramSamplers(int idx, int& count) {
    static const SamplerBinding kTerrainSamplers[] = {
        {"uFogTex", 0}, {"uShadowTex", 1}, {"uGrassTex", 2}, {"uDirtTex", 3},
        {"uStoneTex", 4}, {"uSnowTex", 5}, {"uCliffTex", 6}, {"uGrassNormalTex", 7},
        {"uDirtNormalTex", 8}, {"uStoneNormalTex", 9}, {"uSnowNormalTex", 10}, {"uCliffNormalTex", 11},
        {"uGrassHiTex", 12}, {"uDirtHiTex", 13}, {"uStoneHiTex", 14}, {"uSnowHiTex", 15},
    };
    static const SamplerBinding kSkinnedSamplers[] = {
        {"uBaseColorTex", 0}, {"uMetalRoughTex", 1}, {"uShadowTex", 2}, {"uFogTex", 3},
    };
    static const SamplerBinding kFxQuadSamplers[] = {{"uTex", 0}};
    static const SamplerBinding kPostSamplers[] = {{"uSceneTex", 0}};
    switch (static_cast<Program>(idx)) {
        case Program::Terrain: count = 16; return kTerrainSamplers;
        case Program::Skinned: count = 4; return kSkinnedSamplers;
        case Program::FxQuad: count = 1; return kFxQuadSamplers;
        case Program::Post: count = 1; return kPostSamplers;
        default: count = 0; return nullptr;
    }
}

uint32_t CompileShader(const gl::GlApi& api, GLenum type, const char* src) {
    uint32_t s = api.CreateShader(type);
    api.ShaderSource(s, 1, &src, nullptr);
    api.CompileShader(s);
    GLint ok = 0;
    api.GetShaderiv(s, gl::kCompileStatus, &ok);
    if (!ok) {
        char log[2048]{};
        api.GetShaderInfoLog(s, sizeof(log) - 1, nullptr, log);
        Logger::Instance().error("RenderCore", "GL shader compile error: {}", log);
    }
    return s;
}

uint32_t LinkProgram(const gl::GlApi& api, const char* vs, const char* fs) {
    uint32_t v = CompileShader(api, gl::kVertexShader, vs);
    uint32_t f = CompileShader(api, gl::kFragmentShader, fs);
    uint32_t p = api.CreateProgram();
    api.AttachShader(p, v);
    api.AttachShader(p, f);
    api.LinkProgram(p);
    api.DeleteShader(v);
    api.DeleteShader(f);
    GLint ok = 0;
    api.GetProgramiv(p, gl::kLinkStatus, &ok);
    if (!ok) {
        char log[2048]{};
        api.GetProgramInfoLog(p, sizeof(log) - 1, nullptr, log);
        Logger::Instance().error("RenderCore", "GL shader link error: {}", log);
        api.DeleteProgram(p);
        return 0;
    }
    return p;
}

struct GlProgram {
    uint32_t prog = 0;
    uint32_t ubo = 0;
    uint32_t uboSize = 0;
    std::vector<uint8_t> cpu;
};

struct GlRenderTarget {
    uint32_t fbo = 0;
    uint32_t colorTex = 0;
    uint32_t depthRbo = 0;   // or depth texture for shadow targets
    int width = 0;
    int height = 0;
    bool shadow = false;
};

struct GlTextureInfo {
    int width = 0;
    int height = 0;
    SamplerKind sampler = SamplerKind::LinearClamp;
    bool mipmap = false;
    TextureFormat format = TextureFormat::Rgba8;
};

class GLRenderDevice final : public IRenderDevice {
public:
    Backend backend() const noexcept override { return Backend::OpenGL; }
    const char* backendLabel() const noexcept override { return "OpenGL 3.3"; }

    bool init(void* nativeWindow, int width, int height) override;
    void shutdown() override;

    void beginFrame(int width, int height, const float clearColor[4]) override;
    void newFrameImGui() override;
    void presentFrame(ImDrawData* drawData) override;
    bool hasImGui() const noexcept override { return imGuiInited_; }
    void setVSync(bool enabled) override {
        if (window_) glfwSwapInterval(enabled ? 1 : 0);
    }

    void requestCapture() override { captureRequested_ = true; }
    bool fetchCapture(std::vector<uint8_t>& outRgba, int& outW, int& outH) override;

    ProgramHandle program(Program p) const noexcept override { return static_cast<ProgramHandle>(p) + 1; }
    void* uniformData(ProgramHandle prog) noexcept override;
    void useProgram(ProgramHandle prog) override;
    void setTextureUnit(int unit, TextureHandle tex) override;
    void setBlend(BlendMode mode) override;
    void setDepthTest(bool enabled) override;
    void setDepthWrite(bool enabled) override;
    void draw(BufferHandle vbo, BufferHandle ibo, int32_t indexCount) override;
    void drawInstanced(BufferHandle vbo, BufferHandle ibo, int32_t indexCount,
                       const void* instanceData, size_t instanceStride, uint32_t instanceCount) override;

    BufferHandle createVertexBuffer(VertexFormat fmt, const void* data, size_t bytes) override;
    BufferHandle createIndexBuffer(const void* data, size_t bytes) override;
    void destroyVertexBuffer(BufferHandle h) override;
    void destroyIndexBuffer(BufferHandle h) override;

    TextureHandle createTexture(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap,
                                TextureFormat format = TextureFormat::Rgba8) override;
    TextureHandle updateTexture(TextureHandle tex, int width, int height, const void* pixels) override;
    void destroyTexture(TextureHandle tex) override;

    RenderTargetHandle createRenderTarget(int width, int height) override;
    void destroyRenderTarget(RenderTargetHandle rt) override;
    TextureHandle renderTargetTexture(RenderTargetHandle rt) const override;
    RenderTargetHandle createShadowTarget(int size) override;
    void destroyShadowTarget(RenderTargetHandle rt) override;
    TextureHandle shadowTargetTexture(RenderTargetHandle rt) const override;

    bool beginPass(const PassDesc& desc) override;
    void endPass() override {
        api_.BindFramebuffer(gl::kFramebuffer, 0);
        if (window_) {
            int fbW = 0, fbH = 0;
            glfwGetFramebufferSize(window_, &fbW, &fbH);
            if (fbW > 0 && fbH > 0) glViewport(0, 0, fbW, fbH);
        }
    }

private:
    void createProgramObjects();
    void applyTextureParams(SamplerKind sampler, bool mipmap);
    void doCapture();
    GlRenderTarget* findTarget(RenderTargetHandle rt);

    gl::GlApi api_;
    GLFWwindow* window_ = nullptr;
    bool imGuiInited_ = false;

    GlProgram programs_[kNumPrograms];
    std::unordered_map<uint32_t, uint32_t> vaoOf_;           // vbo -> standard vao
    std::unordered_map<uint32_t, uint32_t> instancedVaoOf_;  // vbo -> instanced vao (slot 0 + instanceVbo_)
    uint32_t instanceVbo_ = 0;
    size_t instanceVboCap_ = 0;
    std::unordered_map<uint32_t, GlTextureInfo> texInfo_;
    std::unordered_map<uint32_t, GlRenderTarget> targets_;
    uint32_t nextTarget_ = 1;

    ProgramHandle curProg_ = 0;
    TextureHandle units_[16]{};
    TextureHandle boundTex_[16]{};
    bool boundTexValid_[16]{};
    uint32_t boundVao_ = 0;
    BufferHandle boundIbo_ = 0;
    bool uniformDirty_[kNumPrograms]{};
    BlendMode blend_ = BlendMode::Alpha;
    bool depthTest_ = true;
    bool depthWrite_ = true;

    bool captureRequested_ = false;
    std::vector<uint8_t> captureData_;
    int captureW_ = 0, captureH_ = 0;
};

GlRenderTarget* GLRenderDevice::findTarget(RenderTargetHandle rt) {
    auto it = targets_.find(rt);
    return it == targets_.end() ? nullptr : &it->second;
}

bool GLRenderDevice::init(void* nativeWindow, int width, int height) {
    (void)width; (void)height;
    window_ = static_cast<GLFWwindow*>(nativeWindow);
    if (!api_.load()) {
        Logger::Instance().error("RenderCore", "Failed to load OpenGL 3.3 entry points");
        return false;
    }
    glfwMakeContextCurrent(window_);
    createProgramObjects();

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_TRUE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    for (int i = 0; i < kNumPrograms; ++i) {
        if (!programs_[i].prog) {
            Logger::Instance().error("RenderCore", "Failed to link core OpenGL shader programs");
            return false;
        }
    }

    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplGlfw_InitForOpenGL(window_, true);
        ImGui_ImplOpenGL3_Init("#version 330");
        imGuiInited_ = true;
    }
    return true;
}

void GLRenderDevice::createProgramObjects() {
    for (int i = 0; i < kNumPrograms; ++i) {
        GlProgram& P = programs_[i];
        P.prog = LinkProgram(api_, ProgramVSSource(i), ProgramFSSource(i));
        if (!P.prog) continue;
        P.uboSize = ProgramUniformSize(i);
        P.cpu.assign(P.uboSize, 0);
        api_.GenBuffers(1, &P.ubo);
        api_.BindBuffer(gl::kUniformBuffer, P.ubo);
        api_.BufferData(gl::kUniformBuffer, P.uboSize, nullptr, gl::kDynamicDraw);
        GLuint block = api_.GetUniformBlockIndex(P.prog, "CB");
        if (block != 0xFFFFFFFFu) api_.UniformBlockBinding(P.prog, block, 0);

        int samplerCount = 0;
        const SamplerBinding* samplers = ProgramSamplers(i, samplerCount);
        if (samplerCount > 0) {
            api_.UseProgram(P.prog);
            for (int s = 0; s < samplerCount; ++s) {
                GLint loc = api_.GetUniformLocation(P.prog, samplers[s].name);
                if (loc >= 0) api_.Uniform1i(loc, samplers[s].unit);
            }
            api_.UseProgram(0);
        }
    }
}

void GLRenderDevice::shutdown() {
    if (imGuiInited_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        imGuiInited_ = false;
    }
    for (int i = 0; i < kNumPrograms; ++i) {
        GlProgram& P = programs_[i];
        if (P.ubo) api_.DeleteBuffers(1, &P.ubo);
        if (P.prog) api_.DeleteProgram(P.prog);
        P = GlProgram{};
    }
    for (auto& [_, rt] : targets_) {
        if (rt.fbo) api_.DeleteFramebuffers(1, &rt.fbo);
        if (rt.colorTex) { GLuint t = rt.colorTex; glDeleteTextures(1, &t); }
        if (!rt.shadow && rt.depthRbo) api_.DeleteRenderbuffers(1, &rt.depthRbo);
        if (rt.shadow && rt.depthRbo) { GLuint t = rt.depthRbo; glDeleteTextures(1, &t); }
    }
    targets_.clear();
    for (auto& [_, vao] : vaoOf_) api_.DeleteVertexArrays(1, &vao);
    vaoOf_.clear();
    for (auto& [_, vao] : instancedVaoOf_) api_.DeleteVertexArrays(1, &vao);
    instancedVaoOf_.clear();
    if (instanceVbo_) { api_.DeleteBuffers(1, &instanceVbo_); instanceVbo_ = 0; }
    instanceVboCap_ = 0;
    for (auto& [_, info] : texInfo_) { GLuint t = _; glDeleteTextures(1, &t); }
    texInfo_.clear();
    window_ = nullptr;
}

void GLRenderDevice::beginFrame(int width, int height, const float clearColor[4]) {
    (void)width; (void)height;
    if (!window_) return;
    // GL draws straight into the default framebuffer. Clear it here so frames that do not go
    // through a scene pass (e.g. a pure ImGui frame) still get the requested background color,
    // matching the present-time clear the D3D11/D3D12/Vulkan devices perform.
    const float r = clearColor ? clearColor[0] : 0.0f;
    const float g = clearColor ? clearColor[1] : 0.0f;
    const float b = clearColor ? clearColor[2] : 0.0f;
    const float a = clearColor ? clearColor[3] : 1.0f;
    api_.BindFramebuffer(gl::kFramebuffer, 0);
    glClearColor(r, g, b, a);
    if (!depthWrite_) glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (!depthWrite_) glDepthMask(GL_FALSE);
    curProg_ = 0;
    for (auto& u : units_) u = 0;
}

void GLRenderDevice::newFrameImGui() {
    if (!imGuiInited_) return;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
}

void GLRenderDevice::presentFrame(ImDrawData* drawData) {
    if (!window_) return;
    api_.BindFramebuffer(gl::kFramebuffer, 0);
    if (drawData && imGuiInited_) {
        int fbW = 0, fbH = 0;
        glfwGetFramebufferSize(window_, &fbW, &fbH);
        if (fbW > 0 && fbH > 0) glViewport(0, 0, fbW, fbH);
        ImGui_ImplOpenGL3_RenderDrawData(drawData);
    }
    if (captureRequested_) {
        doCapture();
        captureRequested_ = false;
    }
    glfwSwapBuffers(window_);
}

void GLRenderDevice::doCapture() {
    int fbW = 0, fbH = 0;
    glfwGetFramebufferSize(window_, &fbW, &fbH);
    if (fbW <= 0 || fbH <= 0) return;
    captureW_ = fbW;
    captureH_ = fbH;
    captureData_.resize(static_cast<size_t>(fbW) * static_cast<size_t>(fbH) * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, captureData_.data());
    glFinish();
}

bool GLRenderDevice::fetchCapture(std::vector<uint8_t>& outRgba, int& outW, int& outH) {
    if (captureData_.empty()) return false;
    outRgba = std::move(captureData_);
    outW = captureW_;
    outH = captureH_;
    captureData_.clear();
    return true;
}

void* GLRenderDevice::uniformData(ProgramHandle prog) noexcept {
    const int idx = static_cast<int>(prog) - 1;
    if (idx < 0 || idx >= kNumPrograms) return nullptr;
    uniformDirty_[idx] = true;
    return programs_[idx].cpu.data();
}

void GLRenderDevice::useProgram(ProgramHandle prog) {
    if (curProg_ == prog) return;
    const int idx = static_cast<int>(prog) - 1;
    if (idx < 0 || idx >= kNumPrograms) return;
    curProg_ = prog;
    api_.UseProgram(programs_[idx].prog);
    api_.BindBufferBase(gl::kUniformBuffer, 0, programs_[idx].ubo);
}

void GLRenderDevice::setTextureUnit(int unit, TextureHandle tex) {
    if (unit < 0 || unit >= 16) return;
    units_[unit] = tex;
}

void GLRenderDevice::setBlend(BlendMode mode) {
    if (mode == blend_) return;
    blend_ = mode;
    switch (mode) {
        case BlendMode::None:
            glDisable(GL_BLEND);
            break;
        case BlendMode::Alpha:
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case BlendMode::Additive:
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            break;
    }
}

void GLRenderDevice::setDepthTest(bool enabled) {
    if (enabled == depthTest_) return;
    depthTest_ = enabled;
    if (enabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
}

void GLRenderDevice::setDepthWrite(bool enabled) {
    if (enabled == depthWrite_) return;
    depthWrite_ = enabled;
    glDepthMask(enabled ? GL_TRUE : GL_FALSE);
}

void GLRenderDevice::draw(BufferHandle vbo, BufferHandle ibo, int32_t indexCount) {
    if (!vbo || !ibo || indexCount <= 0) return;
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms) return;
    GlProgram& P = programs_[idx];
    if (P.uboSize && uniformDirty_[idx]) {
        api_.BindBuffer(gl::kUniformBuffer, P.ubo);
        api_.BufferSubData(gl::kUniformBuffer, 0, P.uboSize, P.cpu.data());
        uniformDirty_[idx] = false;
    }
    int ntex = 0;
    ProgramSamplers(idx, ntex);
    for (int u = 0; u < ntex; ++u) {
        if (!boundTexValid_[u] || boundTex_[u] != units_[u]) {
            api_.ActiveTexture(gl::kTexture0 + static_cast<GLenum>(u));
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(units_[u]));
            boundTex_[u] = units_[u];
            boundTexValid_[u] = true;
        }
    }
    auto it = vaoOf_.find(vbo);
    if (it == vaoOf_.end()) return;
    if (boundVao_ != it->second) {
        api_.BindVertexArray(it->second);
        boundVao_ = it->second;
        boundIbo_ = 0; // EBO binding is stored per-VAO in OpenGL
    }
    if (boundIbo_ != ibo) {
        api_.BindBuffer(gl::kElementArrayBuffer, ibo);
        boundIbo_ = ibo;
    }
    glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, nullptr);
}

void GLRenderDevice::drawInstanced(BufferHandle vbo, BufferHandle ibo, int32_t indexCount,
                                   const void* instanceData, size_t instanceStride, uint32_t instanceCount) {
    if (!vbo || !ibo || indexCount <= 0 || !instanceData || instanceStride != sizeof(EntityInstanceData) || instanceCount == 0) {
        return;
    }
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms) return;
    GlProgram& P = programs_[idx];
    if (P.uboSize && uniformDirty_[idx]) {
        api_.BindBuffer(gl::kUniformBuffer, P.ubo);
        api_.BufferSubData(gl::kUniformBuffer, 0, P.uboSize, P.cpu.data());
        uniformDirty_[idx] = false;
    }
    const size_t bytes = instanceStride * static_cast<size_t>(instanceCount);
    if (!instanceVbo_) {
        api_.GenBuffers(1, &instanceVbo_);
    }
    api_.BindBuffer(gl::kArrayBuffer, instanceVbo_);
    if (bytes > instanceVboCap_) {
        instanceVboCap_ = std::max<size_t>(bytes, std::max<size_t>(instanceVboCap_ * 2u, 65536u));
        api_.BufferData(gl::kArrayBuffer, static_cast<gl::GLsizeiptr>(instanceVboCap_), nullptr, gl::kDynamicDraw);
    } else {
        // Orphan the streaming buffer to avoid GPU pipeline sync stalls.
        api_.BufferData(gl::kArrayBuffer, static_cast<gl::GLsizeiptr>(instanceVboCap_), nullptr, gl::kDynamicDraw);
    }
    api_.BufferSubData(gl::kArrayBuffer, 0, static_cast<gl::GLsizeiptr>(bytes), instanceData);

    uint32_t vao = 0;
    if (auto it = instancedVaoOf_.find(vbo); it != instancedVaoOf_.end()) {
        vao = it->second;
    } else {
        api_.GenVertexArrays(1, &vao);
        api_.BindVertexArray(vao);
        api_.BindBuffer(gl::kArrayBuffer, vbo);
        api_.EnableVertexAttribArray(0);
        api_.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<const void*>(0));
        api_.EnableVertexAttribArray(1);
        api_.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<const void*>(12));

        api_.BindBuffer(gl::kArrayBuffer, instanceVbo_);
        const GLsizei stride = static_cast<GLsizei>(sizeof(EntityInstanceData));
        for (GLuint loc = 2; loc <= 7; ++loc) {
            api_.EnableVertexAttribArray(loc);
            api_.VertexAttribPointer(loc, 4, GL_FLOAT, GL_FALSE, stride,
                                     reinterpret_cast<const void*>(static_cast<size_t>(loc - 2) * 16u));
            api_.VertexAttribDivisor(loc, 1);
        }
        instancedVaoOf_[vbo] = vao;
        boundVao_ = vao;
        boundIbo_ = 0;
    }
    if (boundVao_ != vao) {
        api_.BindVertexArray(vao);
        boundVao_ = vao;
        boundIbo_ = 0;
    }
    if (boundIbo_ != ibo) {
        api_.BindBuffer(gl::kElementArrayBuffer, ibo);
        boundIbo_ = ibo;
    }
    api_.DrawElementsInstanced(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, nullptr, static_cast<GLsizei>(instanceCount));
}

BufferHandle GLRenderDevice::createVertexBuffer(VertexFormat fmt, const void* data, size_t bytes) {
    GLuint vbo = 0, vao = 0;
    api_.GenBuffers(1, &vbo);
    api_.BindBuffer(gl::kArrayBuffer, vbo);
    api_.BufferData(gl::kArrayBuffer, static_cast<gl::GLsizeiptr>(bytes), data, gl::kStaticDraw);
    api_.GenVertexArrays(1, &vao);
    api_.BindVertexArray(vao);
    api_.BindBuffer(gl::kArrayBuffer, vbo);

    auto attr = [&](GLuint loc, GLint size, GLenum type, GLboolean normalized, GLsizei stride, size_t offset) {
        api_.EnableVertexAttribArray(loc);
        api_.VertexAttribPointer(loc, size, type, normalized, stride, reinterpret_cast<const void*>(offset));
    };

    switch (fmt) {
        case VertexFormat::Simple:  // pos3 + norm3, 24 B
        case VertexFormat::SimpleInstanced:
            attr(0, 3, GL_FLOAT, GL_FALSE, 24, 0);
            attr(1, 3, GL_FLOAT, GL_FALSE, 24, 12);
            break;
        case VertexFormat::Skinned:  // pos3 norm3 uv2 color4 joints4 weights4, 80 B
            attr(0, 3, GL_FLOAT, GL_FALSE, 80, 0);
            attr(1, 3, GL_FLOAT, GL_FALSE, 80, 12);
            attr(2, 2, GL_FLOAT, GL_FALSE, 80, 24);
            attr(3, 4, GL_FLOAT, GL_FALSE, 80, 32);
            attr(4, 4, GL_FLOAT, GL_FALSE, 80, 48);
            attr(5, 4, GL_FLOAT, GL_FALSE, 80, 64);
            break;
        case VertexFormat::Terrain:  // pos3 norm3 splatLo4 splatHi4 walkable blight, 64 B
            attr(0, 3, GL_FLOAT, GL_FALSE, 64, 0);
            attr(1, 3, GL_FLOAT, GL_FALSE, 64, 12);
            attr(2, 4, GL_FLOAT, GL_FALSE, 64, 24);
            attr(5, 4, GL_FLOAT, GL_FALSE, 64, 40);
            attr(3, 1, GL_FLOAT, GL_FALSE, 64, 56);
            attr(4, 1, GL_FLOAT, GL_FALSE, 64, 60);
            break;
        case VertexFormat::FxQuad:  // pos3 + uv2, 20 B
            attr(0, 3, GL_FLOAT, GL_FALSE, 20, 0);
            attr(1, 2, GL_FLOAT, GL_FALSE, 20, 12);
            break;
    }
    api_.BindVertexArray(0);
    vaoOf_[vbo] = vao;
    return vbo;
}

BufferHandle GLRenderDevice::createIndexBuffer(const void* data, size_t bytes) {
    GLuint ibo = 0;
    api_.GenBuffers(1, &ibo);
    api_.BindBuffer(gl::kElementArrayBuffer, ibo);
    api_.BufferData(gl::kElementArrayBuffer, static_cast<gl::GLsizeiptr>(bytes), data, gl::kStaticDraw);
    return ibo;
}

void GLRenderDevice::destroyVertexBuffer(BufferHandle h) {
    if (!h) return;
    if (auto it = vaoOf_.find(h); it != vaoOf_.end()) {
        api_.DeleteVertexArrays(1, &it->second);
        vaoOf_.erase(it);
    }
    if (auto it = instancedVaoOf_.find(h); it != instancedVaoOf_.end()) {
        api_.DeleteVertexArrays(1, &it->second);
        instancedVaoOf_.erase(it);
    }
    GLuint v = h;
    api_.DeleteBuffers(1, &v);
}

void GLRenderDevice::destroyIndexBuffer(BufferHandle h) {
    if (!h) return;
    GLuint v = h;
    api_.DeleteBuffers(1, &v);
}

void GLRenderDevice::applyTextureParams(SamplerKind sampler, bool mipmap) {
    const GLint wrap = (sampler == SamplerKind::LinearRepeat) ? GL_REPEAT : gl::kClampToEdge;
    GLint minFilter = GL_LINEAR;
    GLint magFilter = GL_LINEAR;
    if (sampler == SamplerKind::PointClamp) {
        minFilter = GL_NEAREST;
        magFilter = GL_NEAREST;
    } else if (mipmap) {
        minFilter = GL_LINEAR_MIPMAP_LINEAR;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

TextureHandle GLRenderDevice::createTexture(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap,
                                            TextureFormat format) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    const bool isR8 = (format == TextureFormat::R8);
    const bool useMip = mipmap && !isR8;
    applyTextureParams(sampler, useMip);
    const GLint internalFmt = isR8 ? static_cast<GLint>(gl::kR8) : GL_RGBA8;
    const GLenum srcFmt = isR8 ? gl::kRed : GL_RGBA;
    glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, width, height, 0, srcFmt, GL_UNSIGNED_BYTE, pixels);
    if (useMip) api_.GenerateMipmap(GL_TEXTURE_2D);
    texInfo_[tex] = GlTextureInfo{width, height, sampler, useMip, format};
    return tex;
}

TextureHandle GLRenderDevice::updateTexture(TextureHandle tex, int width, int height, const void* pixels) {
    if (!tex) return 0;
    const GLuint t = static_cast<GLuint>(tex);
    auto it = texInfo_.find(t);
    const bool sizeChanged = it == texInfo_.end() || it->second.width != width || it->second.height != height;
    glBindTexture(GL_TEXTURE_2D, t);
    if (it == texInfo_.end()) {
        applyTextureParams(SamplerKind::LinearClamp, false);
        it = texInfo_.emplace(t, GlTextureInfo{width, height, SamplerKind::LinearClamp, false, TextureFormat::Rgba8}).first;
    }
    const bool isR8 = (it->second.format == TextureFormat::R8);
    const GLint internalFmt = isR8 ? static_cast<GLint>(gl::kR8) : GL_RGBA8;
    const GLenum srcFmt = isR8 ? gl::kRed : GL_RGBA;
    if (sizeChanged || width <= 0 || height <= 0) {
        glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, width, height, 0, srcFmt, GL_UNSIGNED_BYTE, pixels);
        it->second.width = width;
        it->second.height = height;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, srcFmt, GL_UNSIGNED_BYTE, pixels);
    }
    return tex;
}

void GLRenderDevice::destroyTexture(TextureHandle tex) {
    if (!tex) return;
    const GLuint t = static_cast<GLuint>(tex);
    texInfo_.erase(t);
    glDeleteTextures(1, &t);
}

RenderTargetHandle GLRenderDevice::createRenderTarget(int width, int height) {
    GlRenderTarget rt;
    rt.width = width;
    rt.height = height;
    api_.GenFramebuffers(1, &rt.fbo);
    glGenTextures(1, &rt.colorTex);
    glBindTexture(GL_TEXTURE_2D, rt.colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl::kClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl::kClampToEdge);
    api_.GenRenderbuffers(1, &rt.depthRbo);
    api_.BindRenderbuffer(gl::kRenderbuffer, rt.depthRbo);
    api_.RenderbufferStorage(gl::kRenderbuffer, gl::kDepthComponent24, width, height);
    api_.BindFramebuffer(gl::kFramebuffer, rt.fbo);
    api_.FramebufferTexture2D(gl::kFramebuffer, gl::kColorAttachment0, GL_TEXTURE_2D, rt.colorTex, 0);
    api_.FramebufferRenderbuffer(gl::kFramebuffer, gl::kDepthAttachment, gl::kRenderbuffer, rt.depthRbo);
    if (api_.CheckFramebufferStatus(gl::kFramebuffer) != gl::kFramebufferComplete) {
        Logger::Instance().warn("RenderCore", "GL framebuffer incomplete ({}x{})", width, height);
    }
    api_.BindFramebuffer(gl::kFramebuffer, 0);
    const RenderTargetHandle h = nextTarget_++;
    targets_[h] = rt;
    return h;
}

void GLRenderDevice::destroyRenderTarget(RenderTargetHandle h) {
    auto it = targets_.find(h);
    if (it == targets_.end()) return;
    GlRenderTarget& rt = it->second;
    if (rt.fbo) api_.DeleteFramebuffers(1, &rt.fbo);
    if (rt.colorTex) glDeleteTextures(1, &rt.colorTex);
    if (rt.depthRbo) api_.DeleteRenderbuffers(1, &rt.depthRbo);
    targets_.erase(it);
}

TextureHandle GLRenderDevice::renderTargetTexture(RenderTargetHandle rt) const {
    auto it = targets_.find(rt);
    return it == targets_.end() ? 0 : static_cast<TextureHandle>(it->second.colorTex);
}

RenderTargetHandle GLRenderDevice::createShadowTarget(int size) {
    GlRenderTarget rt;
    rt.width = size;
    rt.height = size;
    rt.shadow = true;
    api_.GenFramebuffers(1, &rt.fbo);
    glGenTextures(1, &rt.depthRbo);  // depth texture name for shadow targets
    glBindTexture(GL_TEXTURE_2D, rt.depthRbo);
    glTexImage2D(GL_TEXTURE_2D, 0, gl::kDepthComponent24, size, size, 0, gl::kDepthComponent, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl::kClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl::kClampToEdge);
    api_.BindFramebuffer(gl::kFramebuffer, rt.fbo);
    api_.FramebufferTexture2D(gl::kFramebuffer, gl::kDepthAttachment, GL_TEXTURE_2D, rt.depthRbo, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (api_.CheckFramebufferStatus(gl::kFramebuffer) != gl::kFramebufferComplete) {
        Logger::Instance().warn("RenderCore", "GL shadow framebuffer incomplete");
    }
    api_.BindFramebuffer(gl::kFramebuffer, 0);
    const RenderTargetHandle h = nextTarget_++;
    targets_[h] = rt;
    return h;
}

void GLRenderDevice::destroyShadowTarget(RenderTargetHandle h) {
    destroyRenderTarget(h);
}

TextureHandle GLRenderDevice::shadowTargetTexture(RenderTargetHandle rt) const {
    auto it = targets_.find(rt);
    return it == targets_.end() ? 0 : static_cast<TextureHandle>(it->second.depthRbo);
}

bool GLRenderDevice::beginPass(const PassDesc& d) {
    if (d.target == 0) {
        api_.BindFramebuffer(gl::kFramebuffer, 0);
    } else {
        GlRenderTarget* rt = findTarget(d.target);
        if (!rt) return false;
        api_.BindFramebuffer(gl::kFramebuffer, rt->fbo);
    }
    glViewport(0, 0, d.width, d.height);

    // Reset per-pass state to the GL defaults the old single-backend renderer assumed.
    depthTest_ = true;
    depthWrite_ = true;
    blend_ = BlendMode::Alpha;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_TRUE);
    curProg_ = 0;
    boundVao_ = 0;
    boundIbo_ = 0;
    for (int u = 0; u < 16; ++u) {
        boundTex_[u] = 0;
        boundTexValid_[u] = false;
    }
    for (int i = 0; i < kNumPrograms; ++i) uniformDirty_[i] = true;

    GLbitfield mask = 0;
    if (d.clearColor) {
        glClearColor(d.color[0], d.color[1], d.color[2], d.color[3]);
        mask |= GL_COLOR_BUFFER_BIT;
    }
    if (d.clearDepth) mask |= GL_DEPTH_BUFFER_BIT;
    if (mask) glClear(mask);
    return true;
}

} // namespace

std::unique_ptr<IRenderDevice> CreateGLRenderDevice() {
    return std::make_unique<GLRenderDevice>();
}

} // namespace wce::rhi
