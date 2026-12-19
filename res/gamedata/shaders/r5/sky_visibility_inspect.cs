#define SM_6_0
#define BINDLESS_NO_IMPLICIT_GRAD
#define SKY_PROBE_DIAGNOSTICS
#include "common.h"

Texture2D<float> g_Depth : register(t0);
Texture2D<float4> g_GBufferNormal : register(t2);
Texture2D<float4> g_GBufferMaterial : register(t3);
RWStructuredBuffer<uint4> u_SkyProbeInspection : register(u0);

void SkyProbeStoreSnapshot(SkyProbeDebugSnapshot snapshot)
{
    u_SkyProbeInspection[0] = snapshot.metadata;
    u_SkyProbeInspection[1] = snapshot.selection;
    u_SkyProbeInspection[2] = snapshot.gridDims;
    u_SkyProbeInspection[3] = asuint(snapshot.gridOrigin);
    u_SkyProbeInspection[4] = asuint(snapshot.camera);
    u_SkyProbeInspection[5] = asuint(snapshot.surface);
    u_SkyProbeInspection[6] = asuint(snapshot.shadingNormal);
    u_SkyProbeInspection[7] = asuint(snapshot.geometricNormal);
    u_SkyProbeInspection[8] = asuint(snapshot.material);
    u_SkyProbeInspection[9] = asuint(snapshot.view);
    u_SkyProbeInspection[10] = asuint(snapshot.biased);
    u_SkyProbeInspection[11] = asuint(snapshot.rayOrigin);
    u_SkyProbeInspection[12] = asuint(snapshot.controlOrigin);
    u_SkyProbeInspection[13] = asuint(snapshot.sampleSH);
    u_SkyProbeInspection[14] = asuint(snapshot.summary);
    u_SkyProbeInspection[15] = asuint(snapshot.sky);
    u_SkyProbeInspection[16] = asuint(snapshot.reflection);
    u_SkyProbeInspection[17] = asuint(snapshot.settings);
    u_SkyProbeInspection[18] = asuint(snapshot.lighting);
    u_SkyProbeInspection[19] = snapshot.scene;
    for (uint i = 0u; i < 8u; ++i)
    {
        uint row = SKY_PROBE_DEBUG_HEADER_ROWS + i * SKY_PROBE_DEBUG_CORNER_ROWS;
        u_SkyProbeInspection[row] = snapshot.corners[i].identity;
        u_SkyProbeInspection[row + 1u] = snapshot.corners[i].cellAndFlags;
        u_SkyProbeInspection[row + 2u] = snapshot.corners[i].rawVisibility;
        u_SkyProbeInspection[row + 3u] = snapshot.corners[i].rawDepthMean;
        u_SkyProbeInspection[row + 4u] = snapshot.corners[i].rawDepthSigma;
        u_SkyProbeInspection[row + 5u] = asuint(snapshot.corners[i].moment);
        u_SkyProbeInspection[row + 6u] = asuint(snapshot.corners[i].position);
        u_SkyProbeInspection[row + 7u] = asuint(snapshot.corners[i].offset);
        u_SkyProbeInspection[row + 8u] = asuint(snapshot.corners[i].coefficients);
        u_SkyProbeInspection[row + 9u] = asuint(snapshot.corners[i].weights);
        u_SkyProbeInspection[row + 10u] = asuint(snapshot.corners[i].sky);
        u_SkyProbeInspection[row + 11u] = asuint(snapshot.corners[i].contribution);
        for (uint r = 0u; r < 6u; ++r)
        {
            u_SkyProbeInspection[row + 12u + r * 2u] = asuint(snapshot.corners[i].rays[r].metrics);
            u_SkyProbeInspection[row + 13u + r * 2u] = snapshot.corners[i].rays[r].hit;
        }
    }
}

SkyProbeDebugRay SkyProbeControlRay(float3 origin, float3 position, uint mask, bool forceOpaque)
{
    SkyProbeDebugRay result = (SkyProbeDebugRay)0;
    float3 delta = position - origin;
    float distance = length(delta);
    result.metrics = float4(distance, -1.0, 1.0, 0.0);
    result.hit = uint4(0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu);
#ifdef SKY_PROBE_RAY_QUERY
    if (distance < 1e-3)
    {
        result.hit.x = 3u;
        return result;
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = delta / distance;
    ray.TMin = 0.0;
    ray.TMax = distance;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    uint flags = forceOpaque ? RAY_FLAG_FORCE_OPAQUE : RAY_FLAG_CULL_NON_OPAQUE;
    query.TraceRayInline(g_SkyProbeTLAS, flags, mask, ray);
    while (query.Proceed())
    {
    }
    result.hit.x = 1u;
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        result.metrics.y = query.CommittedRayT();
        result.metrics.z = 0.0;
        result.metrics.w = query.CommittedTriangleFrontFace() ? 1.0 : 0.0;
        result.hit = uint4(2u, query.CommittedInstanceID(), query.CommittedGeometryIndex(), query.CommittedPrimitiveIndex());
    }
#endif
    return result;
}

float SkyProbeTraceGroundTruth(float3 origin, float3 Ns, float3 Ng, float maxDist)
{
#ifdef SKY_PROBE_RAY_QUERY
    // Build orthonormal tangent basis around Ng
    float3 up = abs(Ng.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, Ng));
    float3 bitangent = cross(Ng, tangent);
    float visSum = 0.0;
    float weightSum = 0.0;
    const uint kRays = 64u;
    for (uint i = 0u; i < kRays; ++i)
    {
        float cosTheta = (float(i) + 0.5) / float(kRays);
        float sinTheta = sqrt(saturate(1.0 - cosTheta * cosTheta));
        float phi = float(i) * 2.39996323;
        float3 dir = tangent * (sinTheta * cos(phi)) + bitangent * (sinTheta * sin(phi)) + Ng * cosTheta;
        float w = saturate(dot(dir, Ns));
        if (w <= 1e-4)
            continue;
        RayDesc ray;
        ray.Origin = origin;
        ray.Direction = dir;
        ray.TMin = 0.02;
        ray.TMax = max(maxDist, 10.0);
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
        q.TraceRayInline(g_SkyProbeTLAS, RAY_FLAG_CULL_NON_OPAQUE, SKY_PROBE_RAY_MASK_STATIC, ray);
        while (q.Proceed()) {}
        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
            visSum += w;
        weightSum += w;
    }
    return weightSum > 1e-5 ? visSum / weightSum : 0.0;
#else
    return -1.0;
#endif
}

float SkyProbeUnclampedResponse(float c0, float3 c1, float3 direction)
{
    return SKY_VISIBILITY_SH_Y0 * c0 + (2.0 / 3.0) * SKY_VISIBILITY_SH_Y1 * dot(c1, direction);
}

[numthreads(1, 1, 1)]
void main(uint3 dispatchID : SV_DispatchThreadID)
{
    SkyProbeDebugSnapshot snapshot = (SkyProbeDebugSnapshot)0;
    uint2 pixel = uint2(screen_res.xy * 0.5);
    snapshot.metadata = uint4(SKY_PROBE_DEBUG_VERSION, g_SkyInspectCapture.x, SKY_PROBE_DEBUG_PRODUCTION_MOMENTS, 0u);
    snapshot.selection = uint4(pixel, uint2(screen_res.xy));
    uint3 gridDims = uint3(sky_probe_dims.xyz);
    snapshot.gridDims = uint4(gridDims, gridDims.x * gridDims.y * gridDims.z);
    snapshot.gridOrigin = sky_probe_origin;
    snapshot.camera = float4(eye_position, float(g_SkyInspectCapture.w));
    snapshot.settings = g_SkyInspectSettings;
    snapshot.lighting = g_SkyInspectLighting;
    snapshot.scene = g_SkyInspectScene;
    snapshot.scene.w = g_SkyInspectCapture.y;
    if (sky_probe_dims.w < 0.5 || sky_probe_origin.w <= 0.0)
    {
        SkyProbeStoreSnapshot(snapshot);
        return;
    }

    float depth = g_Depth.Load(int3(pixel, 0));
    float4 normal = g_GBufferNormal.Load(int3(pixel, 0));
    float4 material = g_GBufferMaterial.Load(int3(pixel, 0));
    snapshot.surface.w = depth;
    snapshot.shadingNormal = normal;
    snapshot.material = material;
    if (dot(normal.xyz, normal.xyz) < 0.25 || !all(isfinite(normal)) || !isfinite(depth))
    {
        snapshot.metadata.w = depth <= 0.0 ? 1u : 3u;
        SkyProbeStoreSnapshot(snapshot);
        return;
    }

    bool hud = GBufferIsHud(material);
    float3 position = reconstruct_world_pos(float2(pixel) + 0.5, depth, hud);
    float3 shadingNormal = normalize(normal.xyz);
    float3 geometricNormal = GBufferGeometricNormal(material, shadingNormal);
    snapshot.surface = float4(position, depth);
    if (!all(isfinite(position)) || !all(isfinite(geometricNormal)))
    {
        snapshot.metadata.w = 3u;
        SkyProbeStoreSnapshot(snapshot);
        return;
    }
    float3 view = normalize(eye_position - position);
    float3 fineBiased, localFrac;
    int3 coarseCell, localBase;
    uint brick;
    bool inspectFine = SkyProbeFindFineBrick(position, geometricNormal, view, fineBiased, coarseCell, brick, localBase, localFrac);
    float activeSpacing = inspectFine ? sky_probe_origin.w * (1.0 / float(SKY_PROBE_FINE_SUBDIV)) : sky_probe_origin.w;
    float3 biased = inspectFine ? fineBiased : SkyProbeBiasedPosition(position, geometricNormal, view);
    float3 controlOrigin = position + geometricNormal * 0.001;
    snapshot.settings.w = SkyProbeTraceGroundTruth(position + geometricNormal * 0.02, shadingNormal, geometricNormal,
        g_SkyInspectLighting.x);
    float roughness = abs(normal.w);
    float3 reflection = normalize(lerp(reflect(-view, shadingNormal), shadingNormal, roughness * roughness));
    bool gridClamped = any((biased - sky_probe_origin.xyz) / sky_probe_origin.w < 0.0) ||
        any((biased - sky_probe_origin.xyz) / sky_probe_origin.w > sky_probe_dims.xyz - 1.0);
    snapshot.metadata.w = hud ? 2u : 4u;
    snapshot.shadingNormal = float4(shadingNormal, roughness);
    snapshot.geometricNormal = float4(geometricNormal, dot(geometricNormal, view));
    snapshot.view = float4(view, length(eye_position - position));
    snapshot.controlOrigin = float4(controlOrigin, 0.001);
    snapshot.reflection = float4(reflection, gridClamped ? 1.0 : 0.0);

    SkyProbeVisibility visibility = SkyProbeSample(position, geometricNormal, view);
    snapshot.sampleSH = float4(visibility.c0, visibility.c1);
    snapshot.summary.z = visibility.confidence;
    snapshot.sky = float4(SkyProbeVisibilityToward(visibility, shadingNormal),
        SkyProbeVisibilityToward(visibility, geometricNormal), SkyProbeVisibilityToward(visibility, -shadingNormal),
        SkyProbeVisibilityToward(visibility, reflection));

    SkyProbeCorner corners[8] = (SkyProbeCorner[8])0;
    if (inspectFine)
    {
        float fineWeightSum = 0.0;
        for (uint j = 0u; j < 8u; ++j)
        {
            corners[j] = SkyProbeEvaluateFineCorner(position, geometricNormal, biased, coarseCell, brick, localBase, localFrac, j);
            if (corners[j].valid)
                fineWeightSum += corners[j].weight;
        }
        if (fineWeightSum <= 1e-12)
        {
            inspectFine = false;
            activeSpacing = sky_probe_origin.w;
            biased = SkyProbeBiasedPosition(position, geometricNormal, view);
        }
    }
    if (!inspectFine)
    {
        for (uint j2 = 0u; j2 < 8u; ++j2)
            corners[j2] = SkyProbeEvaluateCorner(position, geometricNormal, biased, j2);
    }
    float3 rayOrigin = biased;
    snapshot.biased = float4(biased, length(biased - position));
    snapshot.rayOrigin = snapshot.biased;

    float floorLimitedWeight = 0.0;
    uint3 dims = uint3(sky_probe_dims.xyz);
    for (uint i = 0u; i < 8u; ++i)
    {
        SkyProbeCorner corner = corners[i];
        SkyProbeDebugCorner diagnostic = (SkyProbeDebugCorner)0;
        uint3 cell;
        uint4 rawVis, rawDM, rawDS;
        if (inspectFine)
        {
            cell = uint3(coarseCell * int(SKY_PROBE_FINE_SUBDIV) + localBase + int3(i & 1u, (i >> 1) & 1u, (i >> 2) & 1u));
            SkyFineProbeRecord rec = g_SkyFineProbes[corner.index];
            rawVis = uint4(rec.visibility[0], rec.visibility[1], rec.visibility[2], rec.visibility[3]);
            rawDM = uint4(rec.depthMean[0], rec.depthMean[1], rec.depthMean[2], rec.depthMean[3]);
            rawDS = uint4(rec.depthSigma[0], rec.depthSigma[1], rec.depthSigma[2], rec.depthSigma[3]);
        }
        else
        {
            cell = uint3(corner.index % dims.x, (corner.index / dims.x) % dims.y, corner.index / (dims.x * dims.y));
            SkyProbeRecord rec = g_SkyProbes[corner.index];
            rawVis = rec.visibility;
            rawDM = rec.depthMean;
            rawDS = rec.depthSigma;
        }
        float c0;
        float3 c1;
        SkyVisibilityUnpack(rawVis.xy, c0, c1);
        float3 offset = SkyVisibilityBaked(c0) ? SkyProbeUnpackOffset(rawVis.z, activeSpacing) : 0.0;
        float3 probePosition = sky_probe_origin.xyz + float3(cell) * activeSpacing + offset;
        diagnostic.identity = uint4(corner.index, corner.sampleState, cell.xy);
        diagnostic.cellAndFlags = uint4(cell.z, rawVis.w,
            (rawVis.w >> SKY_PROBE_FAIL_SHIFT) & 3u, inspectFine ? 1u : 0u);
        diagnostic.rawVisibility = rawVis;
        diagnostic.rawDepthMean = rawDM;
        diagnostic.rawDepthSigma = rawDS;
        diagnostic.moment = corner.moment;
        diagnostic.position = float4(probePosition, length(probePosition - position));
        diagnostic.offset = float4(offset, length(offset));
        diagnostic.coefficients = float4(c0, c1);
        diagnostic.weights = float4(corner.trilinearWeight, corner.facingWeight, corner.visibility, corner.weight);
        diagnostic.contribution.w = corner.preCubicWeight;
        if (corner.valid)
        {
            diagnostic.sky = float4(SkyProbeUnclampedResponse(c0, c1, shadingNormal),
                SkyVisibilityCosine(c0, c1, shadingNormal), SkyProbeUnclampedResponse(c0, c1, geometricNormal),
                SkyVisibilityCosine(c0, c1, reflection));
            diagnostic.rays[0] = SkyProbeControlRay(rayOrigin, probePosition, SKY_PROBE_RAY_MASK_STATIC, false);
            diagnostic.rays[1] = SkyProbeControlRay(controlOrigin, probePosition, SKY_PROBE_RAY_MASK_STATIC, false);
            diagnostic.rays[2] = SkyProbeControlRay(rayOrigin, probePosition, SKY_PROBE_RAY_MASK_STATIC, true);
            diagnostic.rays[3] = SkyProbeControlRay(controlOrigin, probePosition, SKY_PROBE_RAY_MASK_STATIC, true);
            diagnostic.rays[4] = SkyProbeControlRay(rayOrigin, probePosition, 0x01u, true);
            diagnostic.rays[5] = SkyProbeControlRay(controlOrigin, probePosition, 0x01u, true);
            snapshot.summary.x += corner.weight;
            snapshot.summary.y = max(snapshot.summary.y, corner.visibility * saturate(corner.trilinearWeight * 16.0));
            if (corner.visibility < 0.05)
                floorLimitedWeight += corner.weight;
        }
        snapshot.corners[i] = diagnostic;
    }
    if (snapshot.summary.x > 1e-12)
    {
        snapshot.summary.w = floorLimitedWeight / snapshot.summary.x;
        for (uint i = 0u; i < 8u; ++i)
        {
            float normalizedWeight = snapshot.corners[i].weights.w / snapshot.summary.x;
            snapshot.corners[i].contribution.x = normalizedWeight;
            snapshot.corners[i].contribution.y = normalizedWeight * snapshot.corners[i].sky.x * visibility.confidence;
            snapshot.corners[i].contribution.z =
                snapshot.corners[i].weights.z < 0.05 ? normalizedWeight : 0.0;
        }
    }
    SkyProbeStoreSnapshot(snapshot);
}
