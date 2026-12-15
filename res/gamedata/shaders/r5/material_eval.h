#ifndef MATERIAL_EVAL_H
#define MATERIAL_EVAL_H

#include "shared/material_surface.h"
#include "shared/color_space.h"

float4 SampleDiffuseGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (mat.diffuseIndex == INVALID_TEXTURE_INDEX)
        return float4(1, 0, 1, 1);
    return GetBindlessTexture(mat.diffuseIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy);
}

BumpSample SampleNormalGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (mat.normalIndex == INVALID_TEXTURE_INDEX)
        return DecodeBump(BUMP_FLAT);
    return DecodeBump(GetBindlessTexture(mat.normalIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy));
}

float4 SampleDetailGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (mat.detailIndex == INVALID_TEXTURE_INDEX)
        return float4(SRGB_MID_GRAY_LINEAR, SRGB_MID_GRAY_LINEAR, SRGB_MID_GRAY_LINEAR, 0.5);
    return GetBindlessTexture(mat.detailIndex).SampleGrad(smp_linear, uv * mat.detailScale, uvDdx * mat.detailScale, uvDdy * mat.detailScale);
}

float3 SamplePBRGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (mat.pbrIndex == INVALID_TEXTURE_INDEX)
        return float3(0.0, 0.5, 1.0);
    return GetBindlessTexture(mat.pbrIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy).rgb;
}

MaterialSurface EvalStandardMaterial(MaterialData mat, float3 diffuse, float2 uv, float2 uvDdx, float2 uvDdy, float3 vertexNormal, float3 tangent, float3 bitangent)
{
    MaterialSurface s;
    s.albedo = diffuse;
    s.N = normalize(vertexNormal);
    float gloss = 0.0;
    float variance = 0.0;
    if ((mat.flags & MAT_FLAG_HAS_NORMAL) != 0u)
    {
        BumpSample bump = SampleNormalGrad(mat, uv, uvDdx, uvDdy);
        float3x3 TBN = float3x3(normalize(tangent), normalize(bitangent), s.N);
        s.N = normalize(mul(bump.normal, TBN));
        gloss = bump.gloss;
        variance = bump.variance;
    }
    if ((mat.flags & MAT_FLAG_HAS_DETAIL) != 0u)
    {
        float4 detailSample = SampleDetailGrad(mat, uv, uvDdx, uvDdy);
        s.albedo = ApplyDetailModulation(s.albedo, detailSample.rgb);
    }
    s.metallic = 0.0;
    s.roughness = 1.0 - gloss;
    s.ao = 1.0;
    if ((mat.flags & MAT_FLAG_HAS_PBR) != 0u)
    {
        float3 pbrSample = SamplePBRGrad(mat, uv, uvDdx, uvDdy);
        s.metallic = pbrSample.r;
        s.roughness = pbrSample.g;
        s.ao = pbrSample.b;
    }
    s.roughness = RoughnessWithVariance(s.roughness, variance);
    s.emissive = ((mat.flags & MAT_FLAG_EMISSIVE) != 0u) ? s.albedo * g_Variants[mat.shaderVariant].emissive : 0.0;
    bool foliage = (mat.flags & MAT_FLAG_FOLIAGE) != 0;
    s.shadingClass = foliage ? SHADING_CLASS_FOLIAGE : SHADING_CLASS_STANDARD;
    s.transmission = foliage ? foliage_params.z : 0.0;
    return s;
}

float4 SampleTerrainTextureGrad(uint index, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (index == INVALID_TEXTURE_INDEX)
        return float4(0.5, 0.5, 0.5, 1.0);
    return GetBindlessTexture(index).SampleGrad(smp_linear, uv, uvDdx, uvDdy);
}

float3 SampleTerrainDetailGrad(uint index, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (index == INVALID_TEXTURE_INDEX)
        return SRGB_MID_GRAY_LINEAR;
    return GetBindlessTexture(index).SampleGrad(smp_linear, uv, uvDdx, uvDdy).rgb;
}

BumpSample SampleTerrainNormalGrad(uint index, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (index == INVALID_TEXTURE_INDEX)
        return DecodeBump(BUMP_FLAT);
    return DecodeBump(GetBindlessTexture(index).SampleGrad(smp_linear, uv, uvDdx, uvDdy));
}

void AccumulateTerrainLayer(float weight, uint detailIdx, uint normalIdx, uint pbrIdx, bool hasPbr,
    float2 uv, float2 ddx, float2 ddy, inout float3 detail, inout float3 normalSum, inout float variance, inout float3 pbr)
{
    if (weight <= 0.001)
        return;
    detail += SampleTerrainDetailGrad(detailIdx, uv, ddx, ddy) * weight;
    BumpSample n = SampleTerrainNormalGrad(normalIdx, uv, ddx, ddy);
    normalSum += n.normal * weight;
    variance += n.variance * weight;
    if (hasPbr)
        pbr += SampleTerrainTextureGrad(pbrIdx, uv, ddx, ddy).rgb * weight;
}

MaterialSurface EvalTerrainMaterial(TerrainMaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy, float3 vertexNormal, float3 tangent, float3 bitangent)
{
    float2 detailUV = uv * mat.detailScale;
    float2 detailDdx = uvDdx * mat.detailScale;
    float2 detailDdy = uvDdy * mat.detailScale;

    float4 baseSample = SampleTerrainTextureGrad(mat.baseAlbedoIndex, uv, uvDdx, uvDdy);
    float4 mask = SampleTerrainTextureGrad(mat.blendMaskIndex, uv, uvDdx, uvDdy);
    float maskSum = dot(mask, float4(1, 1, 1, 1));
    mask = maskSum > 0.001 ? mask / maskSum : float4(0.25, 0.25, 0.25, 0.25);

    bool hasPbr = (mat.flags & MAT_FLAG_HAS_PBR_LAYER) != 0u;
    float3 blendedDetail = 0.0, blendSum = 0.0, blendedPBR = hasPbr ? 0.0 : float3(0.0, 0.5, 1.0);
    float variance = 0.0;
    // Explicit SampleGrad allows safely skipping zero-weight splat layers without mip artifacts.
    AccumulateTerrainLayer(mask.r, mat.detailR_Index, mat.normalR_Index, mat.pbrR_Index, hasPbr, detailUV, detailDdx, detailDdy, blendedDetail, blendSum, variance, blendedPBR);
    AccumulateTerrainLayer(mask.g, mat.detailG_Index, mat.normalG_Index, mat.pbrG_Index, hasPbr, detailUV, detailDdx, detailDdy, blendedDetail, blendSum, variance, blendedPBR);
    AccumulateTerrainLayer(mask.b, mat.detailB_Index, mat.normalB_Index, mat.pbrB_Index, hasPbr, detailUV, detailDdx, detailDdy, blendedDetail, blendSum, variance, blendedPBR);
    AccumulateTerrainLayer(mask.a, mat.detailA_Index, mat.normalA_Index, mat.pbrA_Index, hasPbr, detailUV, detailDdx, detailDdy, blendedDetail, blendSum, variance, blendedPBR);

    MaterialSurface s;
    s.albedo = ApplyDetailModulation(baseSample.rgb, blendedDetail);

    float3 N = normalize(vertexNormal);
    float blendLen = max(length(blendSum), 1e-4);
    variance += (1.0 - min(blendLen, 1.0)) / blendLen;
    float3x3 TBN = float3x3(normalize(tangent), normalize(bitangent), N);
    s.N = normalize(mul(blendSum / blendLen, TBN));

    s.metallic = blendedPBR.r;
    s.roughness = RoughnessWithVariance(blendedPBR.g, variance);
    s.ao = blendedPBR.b;
    s.emissive = 0.0;
    s.shadingClass = SHADING_CLASS_STANDARD;
    s.transmission = 0.0;
    return s;
}

#endif
