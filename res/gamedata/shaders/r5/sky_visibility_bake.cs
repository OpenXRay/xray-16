#define BINDLESS_NO_IMPLICIT_GRAD
#include "bindless_common.h"
#include "rt_shading.h"
#include "shared/sky_visibility.h"

cbuffer SkyVisibilityBakeParams
{
    float4 g_SkyGridOrigin;
    uint4 g_SkyGridDims;
    uint g_SkyBakeFirst, g_SkyBakeCount, g_SkyBakeRays, g_SkyBakeMaxNullEvents;
    float g_SkyBakeRayDistance, g_SkyBakeBackfaceLimit; uint g_SkyIdentityStaticCount, g_SkyTerrainBatchCount;
    uint g_SkySkinnedBatchStart, g_SkyGrassBatchStart, g_SkyDetailAtlasIndex, g_SkyDetailMeshBatchStart;
    uint g_SkyStaticDetailBatchStart, g_SkyDetailPbrIndex, g_SkyDetailBumpIndex, g_SkyBakePad0;
};

#ifdef SKY_PROBE_BAKE_FINE
StructuredBuffer<uint> g_SkyFineBrickCoords;
RWStructuredBuffer<SkyFineProbeRecord> u_SkyFineProbes;
#define BAKE_DEPTH_RES SKY_PROBE_FINE_DEPTH_RES
#define BAKE_DEPTH_TEXELS SKY_PROBE_FINE_DEPTH_TEXELS
#else
RWStructuredBuffer<SkyProbeRecord> u_SkyProbes;
#define BAKE_DEPTH_RES SKY_PROBE_DEPTH_RES
#define BAKE_DEPTH_TEXELS SKY_PROBE_DEPTH_TEXELS
#endif

RTSceneParams SkyBakeScene()
{
    RTSceneParams scene = RTBuildSceneParams(g_SkyIdentityStaticCount, g_SkyTerrainBatchCount,
        g_SkySkinnedBatchStart, g_SkyGrassBatchStart, g_SkyDetailAtlasIndex, 0u, 0u,
        float4(0.0, -1.0, 0.0, 0.0), float4(0.0, 0.0, 0.0, 0.0), 0u, g_SkyBakeMaxNullEvents, 0.0);
    scene.detailMeshBatchStart = g_SkyDetailMeshBatchStart;
    scene.staticDetailBatchStart = g_SkyStaticDetailBatchStart;
    scene.detailPbrIndex = g_SkyDetailPbrIndex;
    scene.detailBumpIndex = g_SkyDetailBumpIndex;
    scene.rayDistance = g_SkyBakeRayDistance;
    scene.rayMask = RT_RAY_MASK_STATIC;
    return scene;
}

float3 SkyBakeDirection(uint index, uint count)
{
    float y = 1.0 - (2.0 * float(index) + 1.0) / float(count);
    float r = sqrt(saturate(1.0 - y * y));
    float phi = float(index) * 2.39996323;
    return float3(r * cos(phi), y, r * sin(phi));
}

bool SkyBakeBackface(RTSceneParams scene, RTSceneTrace trace, float3 direction)
{
    RTTriangleVertex v0, v1, v2;
    RTLoadWorldTriangle(scene, trace.batchIdx, trace.info, trace.primitiveIndex, trace.objectToWorld, v0, v1, v2);
    RTShadingVertex vertex = RTInterpolateTriangleVertex(v0, v1, v2, trace.barycentrics);
    if (!RTPackedVectorValid(vertex.normal))
        return !trace.frontFace;
    float3 normal = RTBatchVerticesInWorldSpace(scene, trace.batchIdx) ? vertex.normal :
        TransformNormalToWorld(vertex.normal, trace.objectToWorld);
    return dot(normal, direction) > 0.0;
}

struct SkyBakeHit
{
    bool hit;
    bool backface;
    bool structure;
    float transmittance;
    float t;
};

SkyBakeHit SkyBakeTrace(RTSceneParams scene, float3 origin, float3 direction)
{
    SkyBakeHit result;
    result.hit = false;
    result.backface = false;
    result.structure = false;
    result.transmittance = 1.0;
    result.t = g_SkyBakeRayDistance;

    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.001;
    ray.TMax = g_SkyBakeRayDistance;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(g_SceneTLAS, RAY_FLAG_NONE, RT_RAY_MASK_STATIC, ray);
    float3 transmittance = 1.0;
    uint candidates = 0u;
    while (q.Proceed())
    {
        if (++candidates > scene.maxNullEvents * 64u)
        {
            q.Abort();
            result.hit = true;
            return result;
        }
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
            continue;
        RTSceneTrace candidate = (RTSceneTrace)0;
        candidate.batchIdx = q.CandidateInstanceID() + q.CandidateGeometryIndex();
        candidate.info = g_BatchInfo[candidate.batchIdx];
        candidate.primitiveIndex = q.CandidatePrimitiveIndex();
        candidate.barycentrics = q.CandidateTriangleBarycentrics();
        candidate.t = q.CandidateTriangleRayT();
        candidate.objectToWorld = q.CandidateObjectToWorld3x4();
        if (!IsGrassBatch(scene, candidate.batchIdx) && !IsTerrainBatch(scene, candidate.batchIdx) &&
            (g_Materials[candidate.info.materialID].flags & MAT_FLAG_WATER) != 0u)
            continue;
        RTHitClass classification = RTClassifyHit(scene, candidate, direction, true, false);
        if (classification.opaque)
            q.CommitNonOpaqueTriangleHit();
        else
            transmittance *= classification.transmittance;
    }
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        RTSceneTrace trace = (RTSceneTrace)0;
        trace.batchIdx = q.CommittedInstanceID() + q.CommittedGeometryIndex();
        trace.info = g_BatchInfo[trace.batchIdx];
        trace.primitiveIndex = q.CommittedPrimitiveIndex();
        trace.barycentrics = q.CommittedTriangleBarycentrics();
        trace.t = q.CommittedRayT();
        trace.objectToWorld = q.CommittedObjectToWorld3x4();
        trace.frontFace = q.CommittedTriangleFrontFace();
        result.hit = true;
        result.t = trace.t;
        bool isTerrain = IsTerrainBatch(scene, trace.batchIdx);
        bool singleSided = isTerrain || !MaterialHasAlphaCoverage(g_Materials[trace.info.materialID]);
        result.structure = !isTerrain && singleSided;
        result.backface = singleSided && SkyBakeBackface(scene, trace, direction);
        return result;
    }
    result.transmittance = Luminance(transmittance);
    return result;
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchID : SV_DispatchThreadID)
{
    if (dispatchID.x >= g_SkyBakeCount)
        return;
    uint probe = g_SkyBakeFirst + dispatchID.x;
    if (probe >= g_SkyGridDims.w)
        return;

#ifdef SKY_PROBE_BAKE_FINE
    uint brick = probe / SKY_PROBE_FINE_BRICK_PROBES;
    uint localIdx = probe % SKY_PROBE_FINE_BRICK_PROBES;
    uint3 cellDims = g_SkyGridDims.xyz - 1u;
    uint coarseCellIdx = g_SkyFineBrickCoords[brick];
    uint3 coarseCell = uint3(coarseCellIdx % cellDims.x, (coarseCellIdx / cellDims.x) % cellDims.y,
        coarseCellIdx / (cellDims.x * cellDims.y));
    uint3 localCell = uint3(localIdx % SKY_PROBE_FINE_BRICK_SIDE,
        (localIdx / SKY_PROBE_FINE_BRICK_SIDE) % SKY_PROBE_FINE_BRICK_SIDE,
        localIdx / (SKY_PROBE_FINE_BRICK_SIDE * SKY_PROBE_FINE_BRICK_SIDE));
    uint3 cell = coarseCell * SKY_PROBE_FINE_SUBDIV + localCell;
    float spacing = g_SkyGridOrigin.w * (1.0 / float(SKY_PROBE_FINE_SUBDIV));
#else
    uint3 cell = uint3(probe % g_SkyGridDims.x, (probe / g_SkyGridDims.x) % g_SkyGridDims.y,
        probe / (g_SkyGridDims.x * g_SkyGridDims.y));
    float spacing = g_SkyGridOrigin.w;
#endif
    float limit = SKY_PROBE_OFFSET_RANGE * spacing;
    float3 grid = g_SkyGridOrigin.xyz + float3(cell) * spacing;
    RTSceneParams scene = SkyBakeScene();
#ifdef SKY_PROBE_BAKE_FINE
    uint rays = max(g_SkyBakeRays, 128u);
#else
    uint rays = max(g_SkyBakeRays, 1u);
#endif

    float3 offset = 0.0;
    bool valid = false;
    bool nearStructure = false;
    float3 validOffset = 0.0;
    float validVisible = 0.0;
    float3 validDirection = 0.0;
    #define BAKE_DEPTH_WORDS (BAKE_DEPTH_TEXELS / 4)
    uint validMeanWords[BAKE_DEPTH_WORDS];
    uint validSigmaWords[BAKE_DEPTH_WORDS];
    for (uint k0 = 0u; k0 < BAKE_DEPTH_WORDS; ++k0)
    {
        validMeanWords[k0] = 0xFFFFFFFFu;
        validSigmaWords[k0] = 0u;
    }
    uint failure = SKY_PROBE_FAIL_STUCK;
    for (uint attempt = 0u; attempt < 3u; ++attempt)
    {
        float visible = 0.0;
        float3 visibleDirection = 0.0;
        uint backfaces = 0u;
        uint structureHits = 0u;
        float closestBack = 1e30;
        float3 closestBackDirection = 0.0;
        float closestFront = 1e30;
        float3 closestFrontDirection = 0.0;
        float depthMean[BAKE_DEPTH_TEXELS];
        float depthMeanSq[BAKE_DEPTH_TEXELS];
        float depthWeight[BAKE_DEPTH_TEXELS];
        for (uint k1 = 0u; k1 < BAKE_DEPTH_TEXELS; ++k1)
        {
            depthMean[k1] = 0.0;
            depthMeanSq[k1] = 0.0;
            depthWeight[k1] = 0.0;
        }
        float3 position = grid + offset;
        for (uint i = 0u; i < rays; ++i)
        {
            float3 direction = SkyBakeDirection(i, rays);
            SkyBakeHit trace = SkyBakeTrace(scene, position, direction);
            float depth = 1.0;
            if (!trace.hit)
            {
                visible += trace.transmittance;
                visibleDirection += trace.transmittance * direction;
            }
            else
            {
                if (trace.structure && trace.t < 1.25 * spacing)
                    ++structureHits;
                if (trace.backface)
                {
                    depth = SkyProbeWarpDepth(trace.t * SKY_PROBE_DEPTH_BACKFACE_SCALE, spacing);
                    ++backfaces;
                    if (trace.t < closestBack)
                    {
                        closestBack = trace.t;
                        closestBackDirection = direction;
                    }
                }
                else
                {
                    depth = SkyProbeWarpDepth(trace.t, spacing);
                    if (trace.t < closestFront)
                    {
                        closestFront = trace.t;
                        closestFrontDirection = direction;
                    }
                }
            }
            for (uint k2 = 0u; k2 < BAKE_DEPTH_TEXELS; ++k2)
            {
                float d = dot(SkyProbeDepthTexelDirectionRes(k2, BAKE_DEPTH_RES), direction);
                #ifdef SKY_PROBE_BAKE_FINE
                if (d <= 0.75)
                    continue;
                #else
                if (d <= 0.65)
                    continue;
                #endif
                float d2 = d * d;
                float d4 = d2 * d2;
                float d8 = d4 * d4;
                float d16 = d8 * d8;
                float d32 = d16 * d16;
                #ifdef SKY_PROBE_BAKE_FINE
                float w = d32 * d32;
                #else
                float w = d32;
                #endif
                depthMean[k2] += w * depth;
                depthMeanSq[k2] += w * depth * depth;
                depthWeight[k2] += w;
            }
        }

        if (structureHits >= max(rays / 16u, 6u))
            nearStructure = true;

        if (float(backfaces) > g_SkyBakeBackfaceLimit * float(rays))
        {
            if (closestBack > 2.0 * limit)
            {
                failure = SKY_PROBE_FAIL_UNREACHABLE;
                break;
            }
            float3 moved = clamp(offset + closestBackDirection * (closestBack + 0.05 * spacing), -limit, limit);
            if (all(abs(moved - offset) <= 1e-3))
                break;
            offset = moved;
            continue;
        }
        valid = true;
        validOffset = offset;
        validVisible = visible;
        validDirection = visibleDirection;
        for (uint wIdx = 0u; wIdx < BAKE_DEPTH_WORDS; ++wIdx)
        {
            uint b = wIdx * 4u;
            float4 m, s;
            [unroll]
            for (uint c = 0u; c < 4u; ++c)
            {
                uint idx = b + c;
                bool covered = depthWeight[idx] > 1e-6;
                float mv = covered ? depthMean[idx] / depthWeight[idx] : 1.0;
                float m2 = covered ? depthMeanSq[idx] / depthWeight[idx] : 1.0;
                m[c] = mv;
                s[c] = sqrt(max(m2 - mv * mv, 0.0)) * 2.0;
            }
            validMeanWords[wIdx] = SkyProbePackUnorm4(m);
            validSigmaWords[wIdx] = SkyProbePackUnorm4(s);
        }
        float minimumFront = 0.1 * spacing;
        if (closestFront >= minimumFront || attempt == 2u)
            break;
        float3 pushed = clamp(offset - closestFrontDirection * (minimumFront - closestFront), -limit, limit);
        if (all(abs(pushed - offset) <= 1e-3))
            break;
        offset = pushed;
    }
    if (valid)
        offset = validOffset;

    float weight = 12.5663706 / float(rays);
    float c0 = validVisible * weight * SKY_VISIBILITY_SH_Y0;
    float3 c1 = validDirection * weight * SKY_VISIBILITY_SH_Y1;
    uint flags = any(abs(offset) > 1e-3) ? SKY_PROBE_FLAG_RELOCATED : 0u;
    if (nearStructure)
        flags |= SKY_PROBE_FLAG_STRUCTURE;
    if (!valid)
    {
        c0 = -1.0;
        c1 = 0.0;
        flags |= failure << SKY_PROBE_FAIL_SHIFT;
    }

#ifdef SKY_PROBE_BAKE_FINE
    SkyFineProbeRecord record;
    uint2 packedVis = SkyVisibilityPack(c0, c1);
    record.visibility[0] = packedVis.x;
    record.visibility[1] = packedVis.y;
    record.visibility[2] = SkyProbePackOffset(offset, spacing);
    record.visibility[3] = flags;
    [unroll]
    for (uint wOut = 0u; wOut < BAKE_DEPTH_WORDS; ++wOut)
    {
        record.depthMean[wOut] = validMeanWords[wOut];
        record.depthSigma[wOut] = validSigmaWords[wOut];
    }
    u_SkyFineProbes[probe] = record;
#else
    SkyProbeRecord record;
    record.visibility = uint4(SkyVisibilityPack(c0, c1), SkyProbePackOffset(offset, spacing), flags);
    record.depthMean = uint4(validMeanWords[0], validMeanWords[1], validMeanWords[2], validMeanWords[3]);
    record.depthSigma = uint4(validSigmaWords[0], validSigmaWords[1], validSigmaWords[2], validSigmaWords[3]);
    u_SkyProbes[probe] = record;
#endif
}
