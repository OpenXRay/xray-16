#define SM_6_0
#define BINDLESS_NO_IMPLICIT_GRAD
#define CLUSTERED_LIGHTING_FORWARD
#include "common.h"
#include "bindless_common.h"
#include "rt_common.h"
#include "shared/clustered_lighting.h"
#include "shared/volumetric.h"

cbuffer VolRTParams
{
    uint g_IdentityStaticCount;
    uint g_TerrainBatchCount;
    uint g_SkinnedBatchStart;
    uint g_GrassBatchStart;
    uint g_DetailAtlasIndex;
    uint g_RtPad0;
    uint g_RtPad1;
    uint g_RtPad2;
};

Texture3D<float4> g_Density;
Texture2D<float> g_Depth;
RaytracingAccelerationStructure g_SceneTLAS;
StructuredBuffer<RTBatchInfo> g_BatchInfo;
ByteAddressBuffer g_MegaVB;
ByteAddressBuffer g_MegaIB;
RWTexture3D<float4> g_Scatter;

uint VolPcg(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float TraceRTVolVisibility(float3 origin, float3 dir, float maxDist, uint rngSeed)
{
    if (!(maxDist > 0.08))
        return 1.0;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.08;
    ray.TMax = maxDist;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_SceneTLAS, RAY_FLAG_NONE, 0x01u, ray);
    uint candidates = 0u;
    uint rng = VolPcg(rngSeed);
    while (q.Proceed())
    {
        if (++candidates > 12u)
        {
            q.Abort();
            return 0.0;
        }
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
        {
            uint batchIdx = q.CandidateInstanceID() + q.CandidateGeometryIndex();
            bool isGrass = (g_GrassBatchStart != 0xFFFFFFFFu && batchIdx >= g_GrassBatchStart);
            bool isSkinned = (!isGrass && g_SkinnedBatchStart != 0xFFFFFFFFu && batchIdx >= g_SkinnedBatchStart);
            bool isTerrain = (batchIdx >= g_IdentityStaticCount && batchIdx < g_IdentityStaticCount + g_TerrainBatchCount);
            if (isTerrain || isSkinned)
            {
                q.CommitNonOpaqueTriangleHit();
                q.Abort();
                return 0.0;
            }
            if (isGrass)
            {
                if ((rng & 3u) == 0u)
                {
                    q.CommitNonOpaqueTriangleHit();
                    q.Abort();
                    return 0.0;
                }
                rng = VolPcg(rng);
                continue;
            }
            RTBatchInfo info = g_BatchInfo[batchIdx];
            MaterialData mat = g_Materials[info.materialID];
            if ((mat.flags & MAT_FLAG_WATER) != 0u)
                continue;
            if ((mat.flags & MAT_FLAG_ALPHA_TEST) != 0u && mat.diffuseIndex != INVALID_TEXTURE_INDEX)
            {
                uint prim = q.CandidatePrimitiveIndex();
                uint triBase = info.startIndex + prim * 3u;
                uint i0 = g_MegaIB.Load(triBase * 4u + 0u) + uint(info.baseVertex);
                uint i1 = g_MegaIB.Load(triBase * 4u + 4u) + uint(info.baseVertex);
                uint i2 = g_MegaIB.Load(triBase * 4u + 8u) + uint(info.baseVertex);
                float2 uv0 = RTLoadStaticVertexUV(g_MegaVB, i0);
                float2 uv1 = RTLoadStaticVertexUV(g_MegaVB, i1);
                float2 uv2 = RTLoadStaticVertexUV(g_MegaVB, i2);
                float2 uv = RTInterpolateUV(uv0, uv1, uv2, q.CandidateTriangleBarycentrics());
                float alpha = GetBindlessTexture(mat.diffuseIndex).SampleLevel(smp_linear, uv, 1.0).a;
                float r = float(rng & 0xFFFFu) / 65535.0;
                rng = VolPcg(rng ^ prim);
                if (alpha >= mat.alphaRef || (alpha > 0.15 && r < alpha))
                {
                    q.CommitNonOpaqueTriangleHit();
                    q.Abort();
                    return 0.0;
                }
            }
            else if ((mat.flags & MAT_FLAG_ALPHA_BLEND) == 0u)
            {
                q.CommitNonOpaqueTriangleHit();
                q.Abort();
                return 0.0;
            }
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}

float TileMaxViewZ(uint2 cellXY)
{
    int2 maxPx = int2(screen_res.xy) - 1;
    float2 tileScale = screen_res.xy / float2(g_VolGridX, g_VolGridY);
    float2 tileOrigin = float2(cellXY) * tileScale;
    int2 p00 = clamp(int2(tileOrigin + tileScale * float2(0.25, 0.25)), int2(0, 0), maxPx);
    int2 p10 = clamp(int2(tileOrigin + tileScale * float2(0.75, 0.25)), int2(0, 0), maxPx);
    int2 p01 = clamp(int2(tileOrigin + tileScale * float2(0.25, 0.75)), int2(0, 0), maxPx);
    int2 p11 = clamp(int2(tileOrigin + tileScale * float2(0.75, 0.75)), int2(0, 0), maxPx);
    float dMin = min(min(g_Depth.Load(int3(p00, 0)), g_Depth.Load(int3(p10, 0))),
                     min(g_Depth.Load(int3(p01, 0)), g_Depth.Load(int3(p11, 0))));
    if (dMin <= 0.0)
        return g_VolFar;
    float3 scenePos = reconstruct_world_pos(tileOrigin + tileScale * 0.5, dMin);
    return max(dot(scenePos - eye_position, camera_direction.xyz), g_VolNear);
}

groupshared float gs_TileMaxZ[4][4];

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID)
{
    if (gtid.z == 0u)
    {
        gs_TileMaxZ[gtid.y][gtid.x] = (cell.x < g_VolGridX && cell.y < g_VolGridY)
            ? TileMaxViewZ(cell.xy) : g_VolFar;
    }
    GroupMemoryBarrierWithGroupSync();

    if (cell.x >= g_VolGridX || cell.y >= g_VolGridY || cell.z >= g_VolGridZ)
        return;

    float z0 = VolSliceDepth(float(cell.z));
    float tileMaxZ = gs_TileMaxZ[gtid.y][gtid.x];
    if (z0 > tileMaxZ + 0.05)
    {
        g_Scatter[cell] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    float3 jitter = VolCellJitter(cell, g_VolFrameIndex);
    float rawViewZ = VolSliceDepth(float(cell.z) + 0.5 + jitter.z);
    float clampedViewZ = min(rawViewZ, max(tileMaxZ - 0.04, g_VolNear));
    float3 wp = VolWorldPosAtViewZ(cell.xy, jitter.xy, clampedViewZ);

    float4 media = g_Density[cell];
    float density = media.a;
    float3 viewDir = normalize(wp - eye_position);
    float3 sunDir = normalize(-L_sun_dir_w);
    bool hasSunShafts = (g_VolFlags & VOL_FLAG_HAS_SUNSHAFTS) != 0u;

    uint seed = cell.x * 1973u + cell.y * 9277u + cell.z * 26699u + g_VolFrameIndex * 48611u;
    float3 scatter = 0.0;

    if (density > 1e-5)
    {
        // RT sky visibility attenuates outdoor ambient fog cleanly inside interiors/bunkers
        float3 skyProbeDir = normalize(float3(jitter.x * 0.45, 1.0, jitter.y * 0.45));
        float skyVis = TraceRTVolVisibility(wp + float3(0.0, 0.15, 0.0), skyProbeDir, 28.0, seed ^ 0x51u);

        float sunElevFade = saturate(-L_sun_dir_w.y * 6.0 + 0.15);
        float sunVis = (sunElevFade > 0.005)
            ? TraceRTVolVisibility(wp, sunDir, 250.0, seed ^ 0xA3u)
            : 0.0;

        float sunCos = dot(viewDir, sunDir);
        float sunPhase = lerp(VolHG(sunCos, 0.62) * 12.5663706, 1.0, 0.30);
        float sunScale = hasSunShafts ? 0.18 : 0.46;

        float ambientTerm = lerp(0.28, 1.0, skyVis * 0.65 + sunVis * 0.35);
        float3 baseFog = media.rgb * ambientTerm;
        float3 sunGlow = L_sun_color * sunPhase * sunVis * sunScale * sunElevFade;
        scatter = density * (baseFog + sunGlow * lerp(float3(1.0, 1.0, 1.0), media.rgb, 0.35));
    }

    if ((g_VolFlags & VOL_FLAG_LIGHTS) != 0u && g_VolLightCount > 0u)
    {
        float2 screenPos = (float2(cell.xy) + 0.5) / float2(g_VolGridX, g_VolGridY) * screen_res.xy;
        uint cluster = GetClusterIndex(screenPos, clampedViewZ, cluster_params.xyz, cluster_scales);
        uint2 clusterData = g_ClusterGrid[cluster];
        uint count = min(clusterData.y, 16u);
        float3 localLighting = 0.0;

        float eyeFade = smoothstep(0.6, 2.2, length(wp - eye_position));
        for (uint i = 0; i < count; ++i)
        {
            uint lightIndex = g_LightIndexList[clusterData.x + i];
            GPULightData light = g_LightData[lightIndex];
            if (light.areaLength.z < 0.01 || light.areaLength.y > 0.5)
                continue;

            float3 toLight = light.positionAndInvRangeSq.xyz - wp;
            float distSq = dot(toLight, toLight);
            float volRange = light.colorAndRange.w * max(light.areaLength.w, 0.20);
            if (distSq >= volRange * volRange)
                continue;

            float3 L;
            float dist;
            float atten = PunctualLightAttenuation(light, wp, L, dist);
            float volFade = saturate(1.0 - dist / max(volRange, 0.1));
            float nearSoft = smoothstep(0.0, 0.85, dist);
            atten *= volFade * volFade * nearSoft * eyeFade;
            if (atten <= 1e-4)
                continue;

            // Exact RT occlusion for volumetric point/spot lights (walls, props, pillars)
            atten *= TraceRTVolVisibility(wp, L, max(dist - 0.12, 0.0), seed ^ (lightIndex * 7919u));
            if (atten <= 1e-4)
                continue;

            float lightPhase = lerp(VolHG(dot(viewDir, L), 0.42) * 12.5663706, 1.0, 0.50);
            localLighting += light.colorAndRange.rgb * atten * light.areaLength.z * lightPhase * 0.16;
        }

        if (dot(localLighting, localLighting) > 1e-10)
        {
            float3 drift = float3(g_VolTime * 0.10, -g_VolTime * 0.14, g_VolTime * 0.08);
            float dustNoise = 0.72 + 0.56 * VolNoise(wp * 0.28 + drift);
            float lightMedia = max(density * 1.1, 0.016) * dustNoise;
            float3 localScatter = lerp(float3(1.0, 1.0, 1.0), media.rgb, 0.15) * lightMedia * localLighting;
            localScatter = localScatter / (1.0 + localScatter * 2.5);
            scatter += localScatter;
        }
    }

    g_Scatter[cell] = float4(scatter, density);
}
