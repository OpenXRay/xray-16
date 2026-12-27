#ifndef RT_MATERIAL_H
#define RT_MATERIAL_H

#include "rt_common.h"
#include "material_coverage.h"
#include "shared/detail_alpha.h"
#include "detail_blade_material.h"
#include "detail_blade_ray.h"

struct RTHitGeometry
{
    float2 uv;
    float2 uvDx;
    float2 uvDy;
    float3 normal;
    float3 geoNormal;
    float3 tangent;
    float3 bitangent;
    float3 position;
    float3 areaNormal;
    float bladeVariance;
    uint bladeObjectId;
    float bladeHash;
    bool proceduralBlade;
};

bool RTBatchVerticesInWorldSpace(RTSceneParams scene, uint batchIdx)
{
    return IsGrassBatch(scene, batchIdx) || IsSkinnedBatch(scene, batchIdx);
}

bool RTGrassBatchProcedural(RTSceneParams scene, uint batchIdx)
{
    return IsGrassBatch(scene, batchIdx) && !IsDetailMeshBatch(scene, batchIdx) && !IsStaticDetailBatch(scene, batchIdx);
}

void RTLoadBatchTriangleVertices(RTSceneParams scene, uint batchIdx, RTBatchInfo info, uint primitiveIndex,
    out RTTriangleVertex v0, out RTTriangleVertex v1, out RTTriangleVertex v2)
{
    uint i0, i1, i2;
    if (IsGrassBatch(scene, batchIdx))
    {
        bool procedural = RTGrassBatchProcedural(scene, batchIdx);
        RTLoadTriangleIndices(g_GrassIB, info, primitiveIndex, i0, i1, i2);
        v0 = RTLoadGrassVertex(g_GrassVB, i0, procedural);
        v1 = RTLoadGrassVertex(g_GrassVB, i1, procedural);
        v2 = RTLoadGrassVertex(g_GrassVB, i2, procedural);
        return;
    }

    if (IsSkinnedBatch(scene, batchIdx))
    {
        RTLoadTriangleIndices(g_SkinnedIB, info, primitiveIndex, i0, i1, i2);
        v0 = RTLoadSkinnedVertex(g_SkinnedVB, i0);
        v1 = RTLoadSkinnedVertex(g_SkinnedVB, i1);
        v2 = RTLoadSkinnedVertex(g_SkinnedVB, i2);
        return;
    }

    RTLoadTriangleIndices(g_MegaIB, info, primitiveIndex, i0, i1, i2);
    v0 = RTLoadStaticVertex(g_MegaVB, i0);
    v1 = RTLoadStaticVertex(g_MegaVB, i1);
    v2 = RTLoadStaticVertex(g_MegaVB, i2);
}

void RTLoadWorldTriangle(RTSceneParams scene, uint batchIdx, RTBatchInfo info, uint primitiveIndex,
    float3x4 objectToWorld, out RTTriangleVertex v0, out RTTriangleVertex v1, out RTTriangleVertex v2)
{
    RTLoadBatchTriangleVertices(scene, batchIdx, info, primitiveIndex, v0, v1, v2);
    if (RTBatchVerticesInWorldSpace(scene, batchIdx))
        return;

    v0.position = TransformPointToWorld(v0.position, objectToWorld);
    v1.position = TransformPointToWorld(v1.position, objectToWorld);
    v2.position = TransformPointToWorld(v2.position, objectToWorld);
}

void RTLoadWorldTrianglePositions(RTSceneParams scene, uint batchIdx, RTBatchInfo info, uint primitiveIndex,
    float3x4 objectToWorld, out float3 p0, out float3 p1, out float3 p2)
{
    uint i0, i1, i2;
    if (IsGrassBatch(scene, batchIdx))
    {
        RTLoadTriangleIndices(g_GrassIB, info, primitiveIndex, i0, i1, i2);
        p0 = asfloat(g_GrassVB.Load3(i0 * RT_GRASS_VERTEX_STRIDE));
        p1 = asfloat(g_GrassVB.Load3(i1 * RT_GRASS_VERTEX_STRIDE));
        p2 = asfloat(g_GrassVB.Load3(i2 * RT_GRASS_VERTEX_STRIDE));
        return;
    }
    if (IsSkinnedBatch(scene, batchIdx))
    {
        RTLoadTriangleIndices(g_SkinnedIB, info, primitiveIndex, i0, i1, i2);
        p0 = asfloat(g_SkinnedVB.Load3(i0 * RT_SKINNED_VERTEX_STRIDE));
        p1 = asfloat(g_SkinnedVB.Load3(i1 * RT_SKINNED_VERTEX_STRIDE));
        p2 = asfloat(g_SkinnedVB.Load3(i2 * RT_SKINNED_VERTEX_STRIDE));
        return;
    }
    RTLoadTriangleIndices(g_MegaIB, info, primitiveIndex, i0, i1, i2);
    p0 = TransformPointToWorld(asfloat(g_MegaVB.Load3(i0 * RT_STATIC_VERTEX_STRIDE)), objectToWorld);
    p1 = TransformPointToWorld(asfloat(g_MegaVB.Load3(i1 * RT_STATIC_VERTEX_STRIDE)), objectToWorld);
    p2 = TransformPointToWorld(asfloat(g_MegaVB.Load3(i2 * RT_STATIC_VERTEX_STRIDE)), objectToWorld);
}

void RTLoadWorldTriangleUVs(RTSceneParams scene, uint batchIdx, RTBatchInfo info, uint primitiveIndex,
    out float2 uv0, out float2 uv1, out float2 uv2)
{
    RTTriangleVertex v0, v1, v2;
    if (IsGrassBatch(scene, batchIdx))
        RTLoadCoverageTriangle(g_GrassVB, g_GrassIB, info, primitiveIndex, RT_GRASS_VERTEX_STRIDE, 16u, false, v0, v1, v2);
    else if (IsSkinnedBatch(scene, batchIdx))
        RTLoadCoverageTriangle(g_SkinnedVB, g_SkinnedIB, info, primitiveIndex, RT_SKINNED_VERTEX_STRIDE, 16u, false, v0, v1, v2);
    else
        RTLoadCoverageTriangle(g_MegaVB, g_MegaIB, info, primitiveIndex, RT_STATIC_VERTEX_STRIDE, 24u, false, v0, v1, v2);
    uv0 = v0.uv;
    uv1 = v1.uv;
    uv2 = v2.uv;
}

RTHitGeometry RTFetchHitCoverage(RTSceneParams scene, RTSceneTrace trace, float3 rayDirection, bool derivatives)
{
    RTHitGeometry geometry = (RTHitGeometry)0;
    RTTriangleVertex v0, v1, v2;
    if (IsGrassBatch(scene, trace.batchIdx))
    {
        RTLoadCoverageTriangle(g_GrassVB, g_GrassIB, trace.info, trace.primitiveIndex,
            RT_GRASS_VERTEX_STRIDE, 16u, derivatives, v0, v1, v2);
    }
    else if (IsSkinnedBatch(scene, trace.batchIdx))
    {
        RTLoadCoverageTriangle(g_SkinnedVB, g_SkinnedIB, trace.info, trace.primitiveIndex,
            RT_SKINNED_VERTEX_STRIDE, 16u, derivatives, v0, v1, v2);
    }
    else
    {
        RTLoadCoverageTriangle(g_MegaVB, g_MegaIB, trace.info, trace.primitiveIndex,
            RT_STATIC_VERTEX_STRIDE, 24u, derivatives, v0, v1, v2);
    }
    geometry.uv = RTInterpolateUV(v0.uv, v1.uv, v2.uv, trace.barycentrics);
    if (!derivatives)
        return geometry;

    float3 p0 = v0.position;
    float3 p1 = v1.position;
    float3 p2 = v2.position;
    if (!RTBatchVerticesInWorldSpace(scene, trace.batchIdx))
    {
        p0 = TransformPointToWorld(p0, trace.objectToWorld);
        p1 = TransformPointToWorld(p1, trace.objectToWorld);
        p2 = TransformPointToWorld(p2, trace.objectToWorld);
    }
    float3 areaNormal = cross(p1 - p0, p2 - p0);
    float worldTwiceArea = length(areaNormal);
    float2 d1 = v1.uv - v0.uv;
    float2 d2 = v2.uv - v0.uv;
    float uvTwiceArea = abs(d1.x * d2.y - d2.x * d1.y);
    float radius = trace.coneWidth + trace.coneSpread * max(trace.t, 0.0);
    if (!(worldTwiceArea > 1e-12) || !(radius > 0.0) || !isfinite(radius))
        return geometry;
    float cosine = max(abs(dot(areaNormal, rayDirection)) / worldTwiceArea, RT_FOOTPRINT_MIN_COS);
    float footprint = min(radius, RT_FOOTPRINT_MAX_RADIUS) * sqrt(uvTwiceArea / (worldTwiceArea * cosine));
    if (!isfinite(footprint))
        return geometry;
    geometry.areaNormal = areaNormal;
    geometry.uvDx = float2(footprint, 0.0);
    geometry.uvDy = float2(0.0, footprint);
    return geometry;
}

RTHitGeometry RTFetchHitGeometry(RTSceneParams scene, RTSceneTrace trace, float3 rayDirection)
{
    RTHitGeometry geometry;

    RTTriangleVertex v0, v1, v2;
    RTLoadWorldTriangle(scene, trace.batchIdx, trace.info, trace.primitiveIndex, trace.objectToWorld, v0, v1, v2);

    bool worldSpaceVertices = RTBatchVerticesInWorldSpace(scene, trace.batchIdx);
    RTShadingVertex vertex = RTInterpolateTriangleVertex(v0, v1, v2, trace.barycentrics);
    float3 p0 = v0.position;
    float3 p1 = v1.position;
    float3 p2 = v2.position;
    float3 areaNormal = cross(p1 - p0, p2 - p0);
    float3 geoNormal = RTSafeNormalize(areaNormal, float3(0.0, 1.0, 0.0));

    if (dot(geoNormal, rayDirection) > 0.0)
        geoNormal = -geoNormal;

    bool pulledWavingCard = IsDetailMeshBatch(scene, trace.batchIdx);
    bool pulledStaticPatch = IsStaticDetailBatch(scene, trace.batchIdx);

    float3 uvTangent, uvBitangent;
    RTUVDerivedBasis(p0, p1, p2, v0.uv, v1.uv, v2.uv, uvTangent, uvBitangent);

    float2 uvDx, uvDy;
    RTUVFootprintFromRayCone(uvTangent, uvBitangent, geoNormal, rayDirection, trace.t,
        trace.coneWidth, trace.coneSpread, uvDx, uvDy);

    float bladeVariance = 0.0;
    float3 normal;
    if (vertex.proceduralBlade)
    {
        RTBladeShading blade = RTResolveBladeShading(v0, v1, v2, vertex, uvDx, uvDy, -rayDirection);
        normal = blade.normal;
        bladeVariance = blade.variance;
    }
    else
    {
        if (pulledWavingCard)
            normal = geoNormal;
        else if (RTPackedVectorValid(vertex.normal))
            normal = worldSpaceVertices ? vertex.normal : TransformNormalToWorld(vertex.normal, trace.objectToWorld);
        else
            normal = geoNormal;
    }

    normal = RTSafeNormalize(normal, geoNormal);
    if (dot(normal, geoNormal) < 0.0)
        normal = -normal;
    if (dot(normal, rayDirection) >= 0.0)
        normal = geoNormal;

    float3 tangent = vertex.tangent;
    float3 bitangent = vertex.bitangent;
    if (vertex.authoredBasis && RTPackedVectorValid(tangent) && RTPackedVectorValid(bitangent))
    {
        if (!worldSpaceVertices)
        {
            float3x3 model = RTModelTransform(trace.objectToWorld);
            tangent = mul(model, tangent);
            bitangent = mul(model, bitangent);
        }
    }
    else
    {
        tangent = uvTangent - normal * dot(normal, uvTangent);
        bitangent = uvBitangent - normal * dot(normal, uvBitangent);
    }

    float3 basisTangent, basisBitangent;
    if (pulledStaticPatch || pulledWavingCard)
    {
        float3 up = pulledStaticPatch ? float3(0.0, 1.0, 0.0) : geoNormal;
        basisTangent = uvTangent - up * dot(up, uvTangent);
        float tangentLength = length(basisTangent);
        basisTangent = tangentLength > 1e-8 ? basisTangent / tangentLength : 0.0;
        basisBitangent = uvBitangent - up * dot(up, uvBitangent) - basisTangent * dot(basisTangent, uvBitangent);
        float bitangentLength = length(basisBitangent);
        basisBitangent = bitangentLength > 1e-8 ? basisBitangent / bitangentLength : 0.0;
    }
    else
    {
        RTNormalizedBasis(normal, tangent, bitangent, basisTangent, basisBitangent);
    }

    geometry.uv = vertex.uv;
    geometry.uvDx = uvDx;
    geometry.uvDy = uvDy;
    geometry.normal = normal;
    geometry.geoNormal = geoNormal;
    geometry.tangent = basisTangent;
    geometry.bitangent = basisBitangent;
    geometry.position = RTInterpolatePoint(p0, p1, p2, trace.barycentrics);
    geometry.areaNormal = areaNormal;
    geometry.bladeVariance = bladeVariance;
    geometry.bladeObjectId = vertex.bladeObjectId;
    geometry.bladeHash = vertex.bladeHash;
    geometry.proceduralBlade = vertex.proceduralBlade;
    return geometry;
}

struct RTHitSurface
{
    MaterialSurface surface;
    uint flags;
};

float RTPulledDetailAlphaRef(bool wavingCard)
{
    return wavingCard ? DETAIL_PULLED_CARD_ALPHA_REF : DETAIL_STATIC_PATCH_ALPHA_REF;
}

bool RTPulledDetailOpaque(RTSceneParams scene, RTHitGeometry geometry, float coneRadius, bool wavingCard, bool shadowRay)
{
    if (!HasDetailAtlas(scene))
        return true;

    if (shadowRay && wavingCard)
        return GetBindlessTexture(scene.detailAtlasIndex).SampleLevel(smp_linear, geometry.uv, 0.0).a >= RTPulledDetailAlphaRef(true);

    float mip = clamp(log2(max(coneRadius * 128.0, 1.0)), 0.0, 3.0);
    return GetBindlessTexture(scene.detailAtlasIndex).SampleLevel(smp_linear, geometry.uv, mip).a >= RTPulledDetailAlphaRef(wavingCard);
}

RTHitSurface RTResolvePulledDetail(RTSceneParams scene, RTHitGeometry geometry, bool wavingCard)
{
    RTHitSurface result;
    result.flags = 0;
    result.surface.shadingClass = wavingCard ? SHADING_CLASS_FOLIAGE : SHADING_CLASS_STANDARD;
    result.surface.transmission = wavingCard ? foliage_params.y : 0.0;
    result.surface.emissive = 0.0;
    result.surface.albedo = HasDetailAtlas(scene)
        ? GetBindlessTexture(scene.detailAtlasIndex).SampleGrad(smp_linear, geometry.uv,
            geometry.uvDx, geometry.uvDy).rgb
        : float3(0.0, 0.0, 0.0);

    float3 baseNormal = wavingCard ? geometry.geoNormal : float3(0.0, 1.0, 0.0);
    float3 N = baseNormal;
    float gloss = 0.0;
    float variance = 0.0;
    if (HasDetailBump(scene))
    {
        BumpSample bump = DecodeBump(GetBindlessTexture(scene.detailBumpIndex).SampleGrad(smp_linear,
            geometry.uv, geometry.uvDx, geometry.uvDy));
        N = RTSafeNormalize(mul(bump.normal, float3x3(geometry.tangent, geometry.bitangent, baseNormal)), baseNormal);
        gloss = bump.gloss;
        variance = bump.variance;
    }

    float metallic = 0.0;
    float roughness = 1.0 - gloss;
    float ao = 1.0;
    if (HasDetailPbr(scene))
    {
        float4 pbr = GetBindlessTexture(scene.detailPbrIndex).SampleGrad(smp_linear, geometry.uv,
            geometry.uvDx, geometry.uvDy);
        metallic = pbr.r;
        roughness = pbr.g;
        ao = pbr.b;
    }

    result.surface.N = N;
    result.surface.roughness = RoughnessWithVariance(roughness, variance);
    result.surface.metallic = metallic;
    result.surface.ao = ao;
    return result;
}

RTHitSurface RTResolveBladeMaterial(RTHitGeometry geometry)
{
    RTHitSurface result;
    result.flags = 0;

    float4 base = g_GrassMaterials[0];
    float4 tip = g_GrassMaterials[1];
    float3 tint = g_GrassMaterials[RT_GRASS_MATERIAL_TINT_BASE + geometry.bladeObjectId].rgb;
    float4 vein = BLADE_NEUTRAL_VEIN;
    float heightParam = 1.0 - geometry.uv.y;
    float widthPercent = geometry.uv.x;

    float3 albedo = BladeBaseAlbedo(base.rgb, tip.rgb, tint, base.w, geometry.bladeHash, heightParam);
    albedo = BladeVeinAlbedo(albedo, vein, vein.a);
    result.surface.albedo = BladeDistanceFade(albedo, base.rgb, tip.rgb, geometry.position);
    result.surface.N = geometry.normal;
    result.surface.roughness = BladeRoughness(heightParam, vein.a, geometry.bladeVariance);
    result.surface.metallic = 0.0;
    result.surface.ao = BladeAmbientOcclusion(heightParam, widthPercent, vein.a);
    result.surface.emissive = 0.0;
    result.surface.shadingClass = SHADING_CLASS_FOLIAGE;
    result.surface.transmission = foliage_params.x;
    return result;
}

RTHitGeometry RTFetchHitGeometryFast(RTSceneParams scene, RTSceneTrace trace, float3 rayDirection)
{
    RTHitGeometry geometry = (RTHitGeometry)0;
    uint i0, i1, i2;
    float3 p0, p1, p2, n0, n1, n2;
    float2 uv0, uv1, uv2;
    bool worldSpaceVertices = RTBatchVerticesInWorldSpace(scene, trace.batchIdx);
    if (IsGrassBatch(scene, trace.batchIdx))
    {
#ifdef RTGI_FAST_TRACE
        bool procedural = RTGrassBatchProcedural(scene, trace.batchIdx);
        RTLoadTriangleIndices(g_GrassIB, trace.info, trace.primitiveIndex, i0, i1, i2);
        RTTriangleVertex v0 = RTLoadGrassVertex(g_GrassVB, i0, procedural);
        RTTriangleVertex v1 = RTLoadGrassVertex(g_GrassVB, i1, procedural);
        RTTriangleVertex v2 = RTLoadGrassVertex(g_GrassVB, i2, procedural);
        float w0 = 1.0 - trace.barycentrics.x - trace.barycentrics.y;
        float3 areaNormal = cross(v1.position - v0.position, v2.position - v0.position);
        float3 geoNormal = RTSafeNormalize(areaNormal, float3(0.0, 1.0, 0.0));
        if (dot(geoNormal, rayDirection) > 0.0)
            geoNormal = -geoNormal;
        float3 normal = RTSafeNormalize(v0.normal * w0 + v1.normal * trace.barycentrics.x + v2.normal * trace.barycentrics.y, geoNormal);
        if (dot(normal, geoNormal) < 0.0)
            normal = -normal;
        if (dot(normal, rayDirection) >= 0.0)
            normal = geoNormal;
        geometry.uv = RTInterpolateUV(v0.uv, v1.uv, v2.uv, trace.barycentrics);
        geometry.normal = normal;
        geometry.geoNormal = geoNormal;
        geometry.position = RTInterpolatePoint(v0.position, v1.position, v2.position, trace.barycentrics);
        geometry.areaNormal = areaNormal;
        geometry.bladeVariance = 0.05;
        geometry.bladeObjectId = v0.bladeObjectId;
        geometry.bladeHash = v0.bladeHash;
        geometry.proceduralBlade = procedural;
        return geometry;
#else
        return RTFetchHitGeometry(scene, trace, rayDirection);
#endif
    }
    else if (IsSkinnedBatch(scene, trace.batchIdx))
    {
        RTLoadTriangleIndices(g_SkinnedIB, trace.info, trace.primitiveIndex, i0, i1, i2);
        uint a0 = i0 * RT_SKINNED_VERTEX_STRIDE;
        uint a1 = i1 * RT_SKINNED_VERTEX_STRIDE;
        uint a2 = i2 * RT_SKINNED_VERTEX_STRIDE;
        p0 = asfloat(g_SkinnedVB.Load3(a0));
        p1 = asfloat(g_SkinnedVB.Load3(a1));
        p2 = asfloat(g_SkinnedVB.Load3(a2));
        n0 = DecodePackedNormal(g_SkinnedVB.Load(a0 + 12u));
        n1 = DecodePackedNormal(g_SkinnedVB.Load(a1 + 12u));
        n2 = DecodePackedNormal(g_SkinnedVB.Load(a2 + 12u));
        uv0 = asfloat(g_SkinnedVB.Load2(a0 + 16u));
        uv1 = asfloat(g_SkinnedVB.Load2(a1 + 16u));
        uv2 = asfloat(g_SkinnedVB.Load2(a2 + 16u));
    }
    else
    {
        RTLoadTriangleIndices(g_MegaIB, trace.info, trace.primitiveIndex, i0, i1, i2);
        uint a0 = i0 * RT_STATIC_VERTEX_STRIDE;
        uint a1 = i1 * RT_STATIC_VERTEX_STRIDE;
        uint a2 = i2 * RT_STATIC_VERTEX_STRIDE;
        p0 = TransformPointToWorld(asfloat(g_MegaVB.Load3(a0)), trace.objectToWorld);
        p1 = TransformPointToWorld(asfloat(g_MegaVB.Load3(a1)), trace.objectToWorld);
        p2 = TransformPointToWorld(asfloat(g_MegaVB.Load3(a2)), trace.objectToWorld);
        n0 = asfloat(g_MegaVB.Load3(a0 + 12u));
        n1 = asfloat(g_MegaVB.Load3(a1 + 12u));
        n2 = asfloat(g_MegaVB.Load3(a2 + 12u));
        uv0 = asfloat(g_MegaVB.Load2(a0 + 24u));
        uv1 = asfloat(g_MegaVB.Load2(a1 + 24u));
        uv2 = asfloat(g_MegaVB.Load2(a2 + 24u));
    }

    float w0 = 1.0 - trace.barycentrics.x - trace.barycentrics.y;
    float3 areaNormal = cross(p1 - p0, p2 - p0);
    float3 geoNormal = RTSafeNormalize(areaNormal, float3(0.0, 1.0, 0.0));
    if (dot(geoNormal, rayDirection) > 0.0)
        geoNormal = -geoNormal;
    float3 normal = n0 * w0 + n1 * trace.barycentrics.x + n2 * trace.barycentrics.y;
    if (RTPackedVectorValid(normal))
        normal = worldSpaceVertices ? normal : TransformNormalToWorld(normal, trace.objectToWorld);
    else
        normal = geoNormal;
    normal = RTSafeNormalize(normal, geoNormal);
    if (dot(normal, geoNormal) < 0.0)
        normal = -normal;
    if (dot(normal, rayDirection) >= 0.0)
        normal = geoNormal;

    geometry.uv = RTInterpolateUV(uv0, uv1, uv2, trace.barycentrics);
    geometry.normal = normal;
    geometry.geoNormal = geoNormal;
    geometry.position = RTInterpolatePoint(p0, p1, p2, trace.barycentrics);
    geometry.areaNormal = areaNormal;
    return geometry;
}

RTHitSurface RTResolveHitSurface(RTSceneParams scene, RTSceneTrace trace, RTHitGeometry geometry)
{
    RTHitSurface result;
    result.flags = 0;
    result.surface.shadingClass = SHADING_CLASS_STANDARD;
    result.surface.transmission = 0.0;
    result.surface.emissive = 0.0;

    if (IsGrassBatch(scene, trace.batchIdx))
    {
        if (IsStaticDetailBatch(scene, trace.batchIdx))
            return RTResolvePulledDetail(scene, geometry, false);

        if (IsDetailMeshBatch(scene, trace.batchIdx))
            return RTResolvePulledDetail(scene, geometry, true);

        return RTResolveBladeMaterial(geometry);
    }

    if (IsTerrainBatch(scene, trace.batchIdx))
    {
        result.surface = EvalTerrainMaterial(g_TerrainMaterials[trace.info.materialID], geometry.uv,
            geometry.uvDx, geometry.uvDy, geometry.normal, geometry.tangent, geometry.bitangent);
        return result;
    }

    MaterialData mat = g_Materials[trace.info.materialID];
    result.flags = mat.flags;
    float3 albedo = SampleDiffuseGrad(mat, geometry.uv, geometry.uvDx, geometry.uvDy).rgb;
    result.surface = EvalStandardMaterial(mat, albedo, geometry.uv, geometry.uvDx, geometry.uvDy,
        geometry.normal, geometry.tangent, geometry.bitangent);
    return result;
}

RTHitSurface RTResolveHitSurfaceFast(RTSceneParams scene, RTSceneTrace trace, RTHitGeometry geometry)
{
    float radius = trace.coneWidth + trace.coneSpread * max(trace.t, 0.0);
    float mip = clamp(log2(max(radius * 64.0, 1.0)), 0.0, 4.0);

    if (IsGrassBatch(scene, trace.batchIdx))
    {
#ifdef RTGI_FAST_TRACE
        if (IsStaticDetailBatch(scene, trace.batchIdx) || IsDetailMeshBatch(scene, trace.batchIdx))
        {
            bool wavingCard = IsDetailMeshBatch(scene, trace.batchIdx);
            RTHitSurface g = (RTHitSurface)0;
            g.surface.albedo = HasDetailAtlas(scene)
                ? GetBindlessTexture(scene.detailAtlasIndex).SampleLevel(smp_linear, geometry.uv, mip).rgb
                : float3(0.0, 0.0, 0.0);
            g.surface.N = wavingCard ? geometry.geoNormal : float3(0.0, 1.0, 0.0);
            g.surface.roughness = 0.7;
            g.surface.metallic = 0.0;
            g.surface.ao = 1.0;
            g.surface.shadingClass = wavingCard ? SHADING_CLASS_FOLIAGE : SHADING_CLASS_STANDARD;
            g.surface.transmission = wavingCard ? foliage_params.y : 0.0;
            return g;
        }
        return RTResolveBladeMaterial(geometry);
#else
        return RTResolveHitSurface(scene, trace, geometry);
#endif
    }

    RTHitSurface result = (RTHitSurface)0;
    if (IsTerrainBatch(scene, trace.batchIdx))
    {
        TerrainMaterialData tmat = g_TerrainMaterials[trace.info.materialID];
        result.surface.albedo = tmat.baseAlbedoIndex != INVALID_TEXTURE_INDEX
            ? GetBindlessTexture(tmat.baseAlbedoIndex).SampleLevel(smp_linear, geometry.uv, mip).rgb
            : float3(0.5, 0.5, 0.5);
        result.surface.N = geometry.normal;
        result.surface.roughness = 0.65;
        result.surface.metallic = 0.0;
        result.surface.ao = 1.0;
        result.surface.emissive = 0.0;
        result.surface.shadingClass = SHADING_CLASS_STANDARD;
        result.surface.transmission = 0.0;
        return result;
    }

    MaterialData mat = g_Materials[trace.info.materialID];
    if ((mat.flags & MAT_FLAG_WATER) != 0u)
    {
        result.flags = mat.flags;
        result.surface.albedo = 0.0;
        result.surface.N = geometry.normal;
        result.surface.roughness = 0.02;
        result.surface.metallic = 0.0;
        result.surface.ao = 1.0;
        result.surface.emissive = 0.0;
        result.surface.shadingClass = SHADING_CLASS_STANDARD;
        result.surface.transmission = 0.0;
        return result;
    }
    result.flags = mat.flags;
    float3 albedo = mat.diffuseIndex != INVALID_TEXTURE_INDEX
        ? GetBindlessTexture(mat.diffuseIndex).SampleLevel(smp_linear, geometry.uv, mip).rgb
        : float3(1.0, 0.0, 1.0);
    result.surface.albedo = albedo;
    result.surface.N = geometry.normal;
    result.surface.roughness = 0.6;
    result.surface.metallic = 0.0;
    result.surface.ao = 1.0;
    result.surface.emissive = (mat.flags & MAT_FLAG_EMISSIVE) != 0u
        ? albedo * g_Variants[mat.shaderVariant].emissive
        : 0.0;
    bool foliage = (mat.flags & MAT_FLAG_FOLIAGE) != 0u;
    result.surface.shadingClass = foliage ? SHADING_CLASS_FOLIAGE : SHADING_CLASS_STANDARD;
    result.surface.transmission = foliage ? foliage_params.z : 0.0;
    return result;
}

float3 RTEvaluateEmitter(RTSceneParams scene, uint batchIdx, RTBatchInfo info, float2 uv, float2 uvDx,
    float2 uvDy, bool sampledLight)
{
    if (IsGrassBatch(scene, batchIdx) || IsTerrainBatch(scene, batchIdx))
        return 0.0;

    MaterialData mat = g_Materials[info.materialID];
    VariantData variant = g_Variants[mat.shaderVariant];
    bool additive = (variant.flags & VARIANT_FLAG_ADDITIVE_EMISSION) != 0;
    bool variantEmissive = (variant.flags & VARIANT_FLAG_EMISSIVE) != 0;
    if (!additive && !variantEmissive && (mat.flags & MAT_FLAG_EMISSIVE) == 0)
        return 0.0;

#ifdef RTGI_FAST_TRACE
    float4 diffuseSample = SampleDiffuseLevel(mat, uv);
    if (MaterialAlphaTestRejects(mat, diffuseSample.a))
        return 0.0;

    float3 albedo = diffuseSample.rgb;
#else
    float4 diffuseSample = SampleDiffuseGrad(mat, uv, uvDx, uvDy);
    if (MaterialAlphaTestRejects(mat, diffuseSample.a))
        return 0.0;

    float3 albedo = diffuseSample.rgb;
    if ((mat.flags & MAT_FLAG_HAS_DETAIL) != 0)
        albedo = ApplyDetailModulation(albedo, SampleDetailGrad(mat, uv, uvDx, uvDy).rgb);
#endif

    float coverage = 1.0;
    if (additive)
    {
        if ((variant.flags & VARIANT_FLAG_EMISSION_ALPHA) != 0)
            coverage = saturate(diffuseSample.a);
    }
    else if (sampledLight && (mat.flags & MAT_FLAG_ALPHA_BLEND) != 0)
    {
        coverage = saturate(diffuseSample.a);
    }

    return albedo * variant.emissive * coverage;
}

#endif
