#define SM_6_0
#define BINDLESS_NO_IMPLICIT_GRAD
#include "bindless_common.h"
#include "rt_common.h"

struct RTOmmBatchGPU
{
    uint startIndex;
    int baseVertex;
    uint triangleCount;
    uint materialID;
    uint ommBaseTriangle;
    uint pad0;
    uint pad1;
    uint pad2;
};

struct RTOmmWorkItem
{
    uint batchIndex;
    uint localTriOffset;
};

cbuffer RTOmmBakeCB
{
    uint g_WorkItemCount;
    uint g_Pad0;
    uint g_Pad1;
    uint g_Pad2;
};

ByteAddressBuffer g_MegaVB;
ByteAddressBuffer g_MegaIB;
StructuredBuffer<RTOmmBatchGPU> g_OmmBatches;
StructuredBuffer<RTOmmWorkItem> g_OmmWorkItems;

RWStructuredBuffer<uint> u_OmmData;
RWStructuredBuffer<uint2> u_OmmDescs;
RWStructuredBuffer<uint> u_OmmIndices;

float SampleAlpha(uint diffuseIndex, float2 uv)
{
    if (diffuseIndex == INVALID_TEXTURE_INDEX)
        return 1.0;
    return GetBindlessTexture(diffuseIndex).SampleLevel(smp_linear, uv, 0.0).a;
}

float2 BaryToUV(float2 uv0, float2 uv1, float2 uv2, float2 b)
{
    float w0 = 1.0 - b.x - b.y;
    return uv0 * w0 + uv1 * b.x + uv2 * b.y;
}

// Evaluate one micro-triangle defined by 3 parent barycentric corners (b0, b1, b2)
// Returns VK_EXT_opacity_micromap 4-state value:
//   0 = TRANSPARENT, 1 = OPAQUE, 2 = UNKNOWN_TRANSPARENT, 3 = UNKNOWN_OPAQUE
uint ClassifyMicroTriangle(uint diffuseIndex, float alphaRef,
    float2 uv0, float2 uv1, float2 uv2,
    float2 b0, float2 b1, float2 b2)
{
    float2 bc = (b0 + b1 + b2) * (1.0 / 3.0);
    float2 m01 = (b0 + b1) * 0.5;
    float2 m12 = (b1 + b2) * 0.5;
    float2 m20 = (b2 + b0) * 0.5;

    float a0 = SampleAlpha(diffuseIndex, BaryToUV(uv0, uv1, uv2, b0));
    float a1 = SampleAlpha(diffuseIndex, BaryToUV(uv0, uv1, uv2, b1));
    float a2 = SampleAlpha(diffuseIndex, BaryToUV(uv0, uv1, uv2, b2));
    float a3 = SampleAlpha(diffuseIndex, BaryToUV(uv0, uv1, uv2, m01));
    float a4 = SampleAlpha(diffuseIndex, BaryToUV(uv0, uv1, uv2, m12));
    float a5 = SampleAlpha(diffuseIndex, BaryToUV(uv0, uv1, uv2, m20));
    float a6 = SampleAlpha(diffuseIndex, BaryToUV(uv0, uv1, uv2, bc));

    float minA = min(min(min(a0, a1), min(a2, a3)), min(min(a4, a5), a6));
    float maxA = max(max(max(a0, a1), max(a2, a3)), max(max(a4, a5), a6));
    float avgA = (a0 + a1 + a2 + a3 + a4 + a5 + a6) * (1.0 / 7.0);

    float ref = clamp(alphaRef, 0.05, 0.95);
    float lowThresh = min(ref * 0.45, 0.12);
    float highThresh = max(lerp(ref, 1.0, 0.7), 0.88);

    if (maxA <= lowThresh)
        return 0u; // VK_OPACITY_MICROMAP_STATE_TRANSPARENT
    if (minA >= highThresh)
        return 1u; // VK_OPACITY_MICROMAP_STATE_OPAQUE
    return (avgA < ref) ? 2u : 3u; // UNKNOWN_TRANSPARENT : UNKNOWN_OPAQUE
}

[numthreads(64, 1, 1)]
void main(uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID)
{
    uint workIdx = gid.x;
    if (workIdx >= g_WorkItemCount)
        return;

    RTOmmWorkItem item = g_OmmWorkItems[workIdx];
    RTOmmBatchGPU batch = g_OmmBatches[item.batchIndex];
    uint localTri = item.localTriOffset + gtid.x;
    if (localTri >= batch.triangleCount)
        return;

    uint triBase = batch.startIndex + localTri * 3u;
    uint i0 = g_MegaIB.Load(triBase * 4u + 0u) + uint(batch.baseVertex);
    uint i1 = g_MegaIB.Load(triBase * 4u + 4u) + uint(batch.baseVertex);
    uint i2 = g_MegaIB.Load(triBase * 4u + 8u) + uint(batch.baseVertex);

    float2 uv0 = RTLoadStaticVertexUV(g_MegaVB, i0);
    float2 uv1 = RTLoadStaticVertexUV(g_MegaVB, i1);
    float2 uv2 = RTLoadStaticVertexUV(g_MegaVB, i2);

    MaterialData mat = g_Materials[batch.materialID];
    uint diffIdx = mat.diffuseIndex;
    float alphaRef = mat.alphaRef;

    // Subdivision level 1 = 4 micro-triangles in exact VK_EXT_opacity_micromap order:
    //   0: nearest v0  (0,0)   - (0.5,0)   - (0,0.5)
    //   1: center      (0.5,0) - (0.5,0.5) - (0,0.5)
    //   2: nearest v1  (0.5,0) - (1,0)     - (0.5,0.5)
    //   3: nearest v2  (0,0.5) - (0.5,0.5) - (0,1)
    uint s0 = ClassifyMicroTriangle(diffIdx, alphaRef, uv0, uv1, uv2, float2(0.0, 0.0), float2(0.5, 0.0), float2(0.0, 0.5));
    uint s1 = ClassifyMicroTriangle(diffIdx, alphaRef, uv0, uv1, uv2, float2(0.5, 0.0), float2(0.5, 0.5), float2(0.0, 0.5));
    uint s2 = ClassifyMicroTriangle(diffIdx, alphaRef, uv0, uv1, uv2, float2(0.5, 0.0), float2(1.0, 0.0), float2(0.5, 0.5));
    uint s3 = ClassifyMicroTriangle(diffIdx, alphaRef, uv0, uv1, uv2, float2(0.0, 0.5), float2(0.5, 0.5), float2(0.0, 1.0));

    uint packed = s0 | (s1 << 2u) | (s2 << 4u) | (s3 << 6u);
    uint globalTri = batch.ommBaseTriangle + localTri;

    u_OmmData[globalTri] = packed;
    // VkMicromapTriangleEXT: { uint32 dataOffset; uint16 subdivisionLevel(1); uint16 format(2 = OC1_4_State); }
    u_OmmDescs[globalTri] = uint2(globalTri * 4u, 1u | (2u << 16u));
    u_OmmIndices[globalTri] = globalTri;
}
