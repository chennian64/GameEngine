#pragma once

// Per-program uniform block layouts shared by the OpenGL (std140 UBO), Direct3D 11/12 (cbuffer)
// and Vulkan (SPIR-V UBO) backends.  Every member is either Mat4 (64 bytes) or Vec4f (16 bytes)
// so the C++ layout, GLSL std140 layout and HLSL cbuffer layout are identical byte-for-byte.

#include "CoreBase/Math.hpp"

#include <cstdint>

namespace wce::rhi {

struct alignas(16) Vec4f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct TerrainUniforms {
    Mat4 vp;
    Mat4 lightVP;
    Vec4f mapParams;     // x=mapW, y=mapH, z=useFog, w=useShadows
    Vec4f flags0;        // x=showGrid, y=showWalkable, z=showBrush, w=tileset
    Vec4f flags1;        // x=cliffType, y=terrainRoughness, z=terrainNormalStrength, w=useTerrainTex
    Vec4f flags2;        // x=useTerrainNormal, y=brushShape, z=enableWater, w=waterLevel
    Vec4f brush;         // x=brushPos.x, y=brushPos.y, z=brushRadius, w=waterTime
    Vec4f sunDir;        // xyz=sunDir, w=sunIntensity
    Vec4f sunColor;      // rgb=sunColor, w=ambientIntensity
    Vec4f ambientColor;  // rgb=ambientColor
    Vec4f camPos;        // xyz=camPos, w=fogDensity
    Vec4f fogColor;      // rgb=fogColor
    Vec4f waterColor;    // rgb=waterColor
};

struct EntityUniforms {
    Mat4 vp;
    Mat4 model;
    Vec4f color;         // rgba
    Vec4f params;        // x=emissive
};

struct ShadowUniforms {
    Mat4 lightVP;
    Mat4 model;
};

struct SkinnedUniforms {
    Mat4 vp;
    Mat4 lightVP;
    Mat4 model;
    Mat4 joints[32];
    Vec4f mapParams;     // x=mapW, y=mapH, z=useFog, w=useShadows
    Vec4f sunDir;        // xyz
    Vec4f camPos;        // xyz, w=fogDensity
    Vec4f fogColor;      // rgb=fogColor, w=hitFlash [0..1]
    Vec4f teamTint;      // rgba
    Vec4f params;        // x=teamBlend, y=emissive, z=hasBaseTex, w=hasMrTex
    Vec4f procParams;    // x=procGlowStrength [0..1], y=elapsedTimeSec (for scrolling bands), zw=reserved
    Vec4f procColor;     // rgb=proc flowing sheen color, w=reserved
};

struct SkinnedShadowUniforms {
    Mat4 lightVP;
    Mat4 model;
    Mat4 joints[32];
};

struct FxQuadUniforms {
    Mat4 vp;
    Mat4 model;
    Vec4f uvTransform;   // xy=uvOffset, zw=uvScale
    Vec4f tint;          // rgba
    Vec4f params;        // x=repeatWrap (1 = linear repeat sampler, 0 = linear clamp sampler)
};

struct SkyUniforms {
    Vec4f camForward;    // xyz
    Vec4f camRight;      // xyz
    Vec4f camUp;         // xyz
    Vec4f params;        // x=tanHalfFov, y=aspect, z=ortho, w=night
    Vec4f sunDir;        // xyz
    Vec4f skyTop;        // rgb
    Vec4f skyHorizon;    // rgb
};

struct PostUniforms {
    Vec4f params;        // x=texelX, y=texelY, z=vignette, w=night
};

struct EntityInstancedUniforms {
    Mat4 vp;
    Vec4f camPos;        // xyz=camera eye position in world space
};

struct EntityInstanceData {
    Mat4 model;
    Vec4f color;         // rgba
    Vec4f params;        // x=emissive
};

static_assert(sizeof(TerrainUniforms) == 304, "TerrainUniforms layout mismatch");
static_assert(sizeof(EntityUniforms) == 160, "EntityUniforms layout mismatch");
static_assert(sizeof(ShadowUniforms) == 128, "ShadowUniforms layout mismatch");
static_assert(sizeof(SkinnedUniforms) == 2368, "SkinnedUniforms layout mismatch");
static_assert(sizeof(SkinnedShadowUniforms) == 2176, "SkinnedShadowUniforms layout mismatch");
static_assert(sizeof(FxQuadUniforms) == 176, "FxQuadUniforms layout mismatch");
static_assert(sizeof(SkyUniforms) == 112, "SkyUniforms layout mismatch");
static_assert(sizeof(PostUniforms) == 16, "PostUniforms layout mismatch");
static_assert(sizeof(EntityInstancedUniforms) == 80, "EntityInstancedUniforms layout mismatch");
static_assert(sizeof(EntityInstanceData) == 96, "EntityInstanceData layout mismatch");

} // namespace wce::rhi
