#include "common.hlsli"

// Depth-only shadow pass for skinned meshes (uses the Skinned vertex layout).
cbuffer CB : register(b0) {
    column_major float4x4 uLightVP;
    column_major float4x4 uModel;
    column_major float4x4 uJoints[32];
};

struct VSIn {
    VK_LOC(0) float3 aPos : POSITION;
    VK_LOC(4) float4 aJoints : BLENDINDICES0;
    VK_LOC(5) float4 aWeights : BLENDWEIGHT0;
};

struct VSOut {
    float4 pos : SV_Position;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    int4 j = clamp(int4(i.aJoints + 0.5), 0, 31);
    float4 w = i.aWeights;
    float wSum = w.x + w.y + w.z + w.w;
    float4 sp = float4(i.aPos, 1.0);
    if (wSum > 0.001) {
        float4x4 skinM = w.x * uJoints[j.x] + w.y * uJoints[j.y] + w.z * uJoints[j.z] + w.w * uJoints[j.w];
        sp = mul(skinM, sp);
    }
    float4 p = mul(uLightVP, mul(uModel, sp));
    p.z = p.z * 0.5 + p.w * 0.5;
    o.pos = p;
    return o;
}