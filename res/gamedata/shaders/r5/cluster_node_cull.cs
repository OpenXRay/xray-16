#define SM_6_0
#include "common.h"
#include "cull_utils.h"
#include "cluster_geo_common.h"
#include "cluster_cull_params.h"
#include "sw_dispatch_common.h"

StructuredBuffer<GeoInstance> g_GeoInstances;
StructuredBuffer<ClusterAssetMember> g_AssetMembers;
StructuredBuffer<ClusterAssetNode> g_AssetNodes;
Texture2D<float> g_HiZPyramid;
StructuredBuffer<uint2> g_SrcNodes;

RWByteAddressBuffer g_OutCount;
RWStructuredBuffer<uint2> g_OutNodes;
RWStructuredBuffer<uint2> g_OutDeferredNodes;
RWStructuredBuffer<uint> g_OutLeaves;

uint WaveAllocSpan(uint countOffset, uint span)
{
    uint waveBase = 0u, waveTotal = WaveActiveSum(span);
    if (WaveIsFirstLane() && waveTotal > 0u)
        g_OutCount.InterlockedAdd(countOffset, waveTotal, waveBase);
    return WaveReadLaneFirst(waveBase) + WavePrefixSum(span);
}

void AddOverflowWave(uint count)
{
    uint total = WaveActiveSum(count);
    if (WaveIsFirstLane() && total > 0u)
    {
        uint dummy;
        g_OutCount.InterlockedAdd(CLUSTER_COUNT_OVERFLOW, total, dummy);
    }
}

[numthreads(64, 1, 1)]
void main(uint3 groupID : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint slot = SwDispatchLinearGroup(groupID) * 64u + lane;
    if (slot >= g_OutCount.Load(g_SrcCountOffset))
        return;

    uint2 work = g_SrcNodes[slot];
    uint instanceIndex = work.x;
    uint nodeIndex = work.y;
    if (instanceIndex >= g_InstanceCount)
        return;

    GeoInstance inst = g_GeoInstances[instanceIndex];
    ClusterAssetMember member = g_AssetMembers[inst.assetMember];
    ClusterAssetNode node = g_AssetNodes[nodeIndex];

    uint waveVisits = WaveActiveCountBits(true);
    if (WaveIsFirstLane())
    {
        uint visits;
        g_OutCount.InterlockedAdd(CLUSTER_COUNT_NODE_VISITS, waveVisits, visits);
    }

    float3 localCenter = (node.bmin + node.bmax) * 0.5;
    float3 localHalf = (node.bmax - node.bmin) * 0.5;
    float3 center = mul(inst.world, float4(localCenter, 1.0)).xyz;
    float3 half3 = ClusterTransformExtent(inst.world, localHalf);
    float radius = length(half3);

    if (!FrustumTestSphere(center, radius, g_FrustumPlanes))
        return;

    float3 lodCenter = mul(inst.world, float4(node.lodCenter, 1.0)).xyz;
    float lodRadius = node.lodRadius * inst.scaleBound;
    float maxParentError = min(node.maxParentError * inst.scaleBound, CLUSTER_ERROR_INF);
    float lodDepth = dot(g_ViewDir.xyz, lodCenter - g_CameraPos.xyz);
    float dNear = max(g_LodParams.y, lodDepth - lodRadius);
    float dFar = max(g_LodParams.y, lodDepth + lodRadius);
    bool plain = (inst.flags & CLUSTER_ENTRY_FLAG_PLAIN) != 0u;

    if (!plain)
    {
        if (g_LodParams.w > 0.5)
        {
            if (g_ResidencyStreaming == 0u && node.minSelfError * inst.scaleBound > 0.0)
                return;
        }
        else
        {
            if (maxParentError < CLUSTER_ERROR_INF && maxParentError * g_LodParams.x / dNear <= 1.0)
                return;
            if (g_ResidencyStreaming == 0u)
            {
                float selfLimit = (node.nodeFlags & CLUSTER_ASSET_NODE_STRICT) != 0u
                    ? 1.0 : 1.0 + max(0.0, g_LodParams.z);
                float minSelfError = min(node.minSelfError * inst.scaleBound, CLUSTER_ERROR_INF);
                if (minSelfError * g_LodParams.x / dFar > selfLimit)
                    return;
            }
        }
    }

    bool strict = (node.nodeFlags & CLUSTER_ASSET_NODE_STRICT) != 0u
        || plain
        || g_LodParams.z <= 0.0
        || g_LodParams.w > 0.5;
    if (!strict && maxParentError < CLUSTER_ERROR_INF)
    {
        float band = g_LodParams.z;
        float minParentProjected = node.minParentError * inst.scaleBound * g_LodParams.x / dFar;
        float maxSelfProjected = node.maxSelfError * inst.scaleBound * g_LodParams.x / dNear;
        strict = minParentProjected >= 1.0 + band && maxSelfProjected <= 1.0;
    }

    bool historyOk = ClusterInstanceHistoryValid(inst, g_StaticHistoryValid);
    if (g_UseHiZ != 0u && g_CoarseHiZ != 0u && strict && (g_Phase != 0u || historyOk))
    {
        float4x4 historyWorld = (g_Phase == 0u) ? inst.prevWorld : inst.world;
        float3 historyCenter = mul(historyWorld, float4(localCenter, 1.0)).xyz;
        float historyRadius = length(ClusterTransformExtent(historyWorld, localHalf));
        if (!HiZTestSphere(historyCenter, historyRadius, g_CameraPos.xyz, g_HiZViewProj,
                           g_HiZPyramid, smp_nofilter, g_HiZWidth, g_HiZHeight, g_HiZMipLevels))
        {
            if (g_Phase != 0u)
                return;
            uint deferSlot = WaveAllocSpan(CLUSTER_COUNT_DEFER_NODES, 1u);
            if (deferSlot < g_DeferredNodeCapacity)
                g_OutDeferredNodes[deferSlot] = uint2(instanceIndex, nodeIndex);
            AddOverflowWave(deferSlot >= g_DeferredNodeCapacity ? 1u : 0u);
            return;
        }
    }

    uint childCount = (node.nodeFlags >> CLUSTER_ASSET_NODE_COUNT_SHIFT) & CLUSTER_ASSET_NODE_COUNT_MASK;
    if ((node.nodeFlags & CLUSTER_ASSET_NODE_LEAF) != 0u)
    {
        uint firstValid = max(node.child, member.firstCluster);
        uint endValid = min(node.child + childCount, member.firstCluster + member.clusterCount);
        uint validCount = endValid > firstValid ? endValid - firstValid : 0u;
        uint baseSlot = WaveAllocSpan(g_Phase == 0u ? CLUSTER_COUNT_LEAF : CLUSTER_COUNT_LEAF2, validCount);
        for (uint c = 0u; c < validCount; ++c)
            if (baseSlot + c < g_LeafQueueCapacity)
                g_OutLeaves[baseSlot + c] = inst.firstRef + ((firstValid + c) - member.firstCluster);
        AddOverflowWave(baseSlot + validCount > g_LeafQueueCapacity ? baseSlot + validCount - max(baseSlot, g_LeafQueueCapacity) : 0u);
        return;
    }

    uint nodeBaseSlot = WaveAllocSpan(g_DstCountOffset, childCount);
    for (uint k = 0u; k < childCount; ++k)
        if (nodeBaseSlot + k < g_NodeQueueCapacity)
            g_OutNodes[nodeBaseSlot + k] = uint2(instanceIndex, node.child + k);
    AddOverflowWave(nodeBaseSlot + childCount > g_NodeQueueCapacity ? nodeBaseSlot + childCount - max(nodeBaseSlot, g_NodeQueueCapacity) : 0u);
}
