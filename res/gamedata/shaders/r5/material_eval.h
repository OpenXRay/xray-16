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
    float4 Nu = GetBindlessTexture(mat.normalIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy);
    if ((mat.flags & MAT_FLAG_HAS_HEIGHT) != 0u && mat.heightIndex != INVALID_TEXTURE_INDEX)
    {
        float4 NuE = GetBindlessTexture(mat.heightIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy);
        return DecodeBumpWithError(Nu, NuE);
    }
    return DecodeBump(Nu);
}

float4 SampleDetailGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (mat.detailIndex == INVALID_TEXTURE_INDEX)
        return float4(SRGB_MID_GRAY_LINEAR, SRGB_MID_GRAY_LINEAR, SRGB_MID_GRAY_LINEAR, 0.5);
    return GetBindlessTexture(mat.detailIndex).SampleGrad(smp_linear, uv * mat.detailScale, uvDdx * mat.detailScale, uvDdy * mat.detailScale);
}

BumpSample SampleDetailBumpGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (mat.detailBumpIndex == INVALID_TEXTURE_INDEX)
        return DecodeBump(BUMP_FLAT);
    return DecodeBump(GetBindlessTexture(mat.detailBumpIndex).SampleGrad(smp_linear, uv * mat.detailScale, uvDdx * mat.detailScale, uvDdy * mat.detailScale));
}

float3 SamplePBRGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if (mat.pbrIndex == INVALID_TEXTURE_INDEX)
        return float3(0.0, 0.5, 1.0);
    return GetBindlessTexture(mat.pbrIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy).rgb;
}

float SampleHeightGrad(MaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy)
{
    if ((mat.flags & MAT_FLAG_HAS_HEIGHT) != 0u && mat.heightIndex != INVALID_TEXTURE_INDEX)
        return GetBindlessTexture(mat.heightIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy).a;
    if ((mat.flags & MAT_FLAG_HAS_PBR) != 0u && mat.pbrIndex != INVALID_TEXTURE_INDEX)
        return GetBindlessTexture(mat.pbrIndex).SampleGrad(smp_linear, uv, uvDdx, uvDdy).a;
    return 0.5;
}

// Safe Gram-Schmidt tangent frame that never produces NaNs on degenerate dynamic/skinned vertices
void BuildSafeTBN(float3 vertexNormal, float3 tangent, float3 bitangent, out float3 outT, out float3 outB, out float3 outN)
{
    float nLen2 = dot(vertexNormal, vertexNormal);
    outN = (nLen2 > 1e-8 && isfinite(nLen2)) ? (vertexNormal * rsqrt(nLen2)) : float3(0.0, 1.0, 0.0);

    float3 tOrtho = tangent - outN * dot(tangent, outN);
    float tLen2 = dot(tOrtho, tOrtho);
    if (tLen2 > 1e-8 && isfinite(tLen2))
    {
        outT = tOrtho * rsqrt(tLen2);
    }
    else
    {
        float3 refAxis = (abs(outN.y) < 0.99) ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        outT = normalize(cross(refAxis, outN));
    }

    float3 bOrtho = bitangent - outN * dot(bitangent, outN);
    float bLen2 = dot(bOrtho, bOrtho);
    float handedness = (bLen2 > 1e-8 && isfinite(bLen2))
        ? ((dot(cross(outN, outT), bOrtho) < 0.0) ? -1.0 : 1.0)
        : 1.0;
    outB = cross(outN, outT) * handedness;
}

// Steep Parallax Occlusion Mapping (POM) with secant refinement using a pre-built TBN frame
float2 ApplyParallaxOcclusionTBN(
    MaterialData mat,
    float2 uv,
    float2 uvDdx,
    float2 uvDdy,
    float3 toEye,
    float3 T,
    float3 B,
    float3 N)
{
    if (parallax.z < 0.5)
        return uv;
    if ((mat.flags & MAT_FLAG_HAS_NORMAL) == 0u || mat.normalIndex == INVALID_TEXTURE_INDEX || (mat.flags & MAT_FLAG_FOLIAGE) != 0u)
        return uv;
    bool hasHeight = ((mat.flags & MAT_FLAG_HAS_HEIGHT) != 0u && mat.heightIndex != INVALID_TEXTURE_INDEX)
        || ((mat.flags & MAT_FLAG_HAS_PBR) != 0u && mat.pbrIndex != INVALID_TEXTURE_INDEX);
    if (!hasHeight)
        return uv;

    float dist = length(toEye);
    float maxDist = min(max(parallax.w, 12.0), 24.0);
    if (dist <= 1e-4 || dist >= maxDist)
        return uv;

    float distFade = smoothstep(maxDist, maxDist * 0.45, dist);
    float3 V = toEye / dist;

    float3 viewTS = float3(dot(V, T), dot(V, B), dot(V, N));
    if (viewTS.z <= 0.14)
        return uv;

    float heightScale = clamp(parallax.x, 0.0, 0.08) * distFade * smoothstep(0.14, 0.35, viewTS.z);
    if (heightScale <= 1e-4)
        return uv;

    // Limit UV travel per step so steep grazing angles never tear/stretch textures
    float2 maxOffset = (viewTS.xy / max(viewTS.z, 0.25)) * heightScale;
    float maxOffsetLen = length(maxOffset);
    if (maxOffsetLen > 0.09)
        maxOffset *= (0.09 / maxOffsetLen);

    uint steps = uint(clamp(round(lerp(8.0, 4.0, saturate(viewTS.z))), 4.0, 8.0));
    float layerDepth = 1.0 / float(steps);
    float2 deltaUV = maxOffset * layerDepth;

    // Start shifted half-height outward so mid-height (0.5) stays anchored to original geometry UVs
    float2 curUV = uv + maxOffset * 0.5;
    float curLayer = 0.0;
    float curHeight = 1.0 - SampleHeightGrad(mat, curUV, uvDdx, uvDdy);
    float prevHeight = curHeight;
    float prevLayer = curLayer;

    for (uint i = 0u; i < steps; ++i)
    {
        if (curLayer >= curHeight)
            break;
        prevHeight = curHeight;
        prevLayer = curLayer;
        curUV -= deltaUV;
        curLayer += layerDepth;
        curHeight = 1.0 - SampleHeightGrad(mat, curUV, uvDdx, uvDdy);
    }

    float2 prevUV = curUV + deltaUV;
    float afterDepth = curHeight - curLayer;
    float beforeDepth = prevHeight - prevLayer;
    float denom = afterDepth - beforeDepth;
    float weight = (abs(denom) > 1e-5) ? saturate(afterDepth / denom) : 0.0;
    return lerp(curUV, prevUV, weight);
}

float2 ApplyParallaxOcclusion(
    MaterialData mat,
    float2 uv,
    float2 uvDdx,
    float2 uvDdy,
    float3 toEye,
    float3 vertexNormal,
    float3 tangent,
    float3 bitangent)
{
    if (parallax.z < 0.5 || (mat.flags & MAT_FLAG_HAS_NORMAL) == 0u || mat.normalIndex == INVALID_TEXTURE_INDEX
        || (mat.flags & MAT_FLAG_FOLIAGE) != 0u)
        return uv;
    float3 T, B, N;
    BuildSafeTBN(vertexNormal, tangent, bitangent, T, B, N);
    return ApplyParallaxOcclusionTBN(mat, uv, uvDdx, uvDdy, toEye, T, B, N);
}

MaterialSurface EvalStandardMaterialTBN(MaterialData mat, float3 diffuse, float2 uv, float2 uvDdx, float2 uvDdy, float3 T, float3 B, float3 N, bool hasTBN)
{
    MaterialSurface s;
    s.albedo = diffuse;
    s.N = N;
    float gloss = 0.0;
    float variance = 0.0;
    bool hasMainBump = (mat.flags & MAT_FLAG_HAS_NORMAL) != 0u && mat.normalIndex != INVALID_TEXTURE_INDEX;
    bool hasDetailBump = foliage_params2.z > 0.5 && (mat.flags & MAT_FLAG_HAS_DETAIL_BUMP) != 0u && mat.detailBumpIndex != INVALID_TEXTURE_INDEX;
    if (hasMainBump)
    {
        BumpSample bump = SampleNormalGrad(mat, uv, uvDdx, uvDdy);
        float3 tsN = bump.normal;
        gloss = bump.gloss;
        variance = bump.variance;
        if (hasDetailBump)
        {
            BumpSample detBump = SampleDetailBumpGrad(mat, uv, uvDdx, uvDdy);
            // Whiteout normal blending combines macro bump + micro detail bump cleanly
            tsN = normalize(float3(tsN.xy + detBump.normal.xy * 0.65, max(tsN.z * detBump.normal.z, 0.05)));
            variance += detBump.variance * 0.5;
        }
        float3x3 TBN = float3x3(T, B, N);
        s.N = normalize(mul(tsN, TBN));
    }
    else if (hasDetailBump)
    {
        BumpSample detBump = SampleDetailBumpGrad(mat, uv, uvDdx, uvDdy);
        float3x3 TBN = float3x3(T, B, N);
        s.N = normalize(mul(detBump.normal, TBN));
        gloss = detBump.gloss * 0.5;
        variance = detBump.variance;
    }
    if ((mat.flags & MAT_FLAG_HAS_DETAIL) != 0u)
    {
        float4 detailSample = SampleDetailGrad(mat, uv, uvDdx, uvDdy);
        s.albedo = ApplyDetailModulation(s.albedo, detailSample.rgb);
    }
    s.metallic = 0.0;
    s.roughness = hasMainBump ? (1.0 - gloss) : 0.84;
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

MaterialSurface EvalStandardMaterial(MaterialData mat, float3 diffuse, float2 uv, float2 uvDdx, float2 uvDdy, float3 vertexNormal, float3 tangent, float3 bitangent)
{
    bool needTBN = ((mat.flags & MAT_FLAG_HAS_NORMAL) != 0u && mat.normalIndex != INVALID_TEXTURE_INDEX)
        || (foliage_params2.z > 0.5 && (mat.flags & MAT_FLAG_HAS_DETAIL_BUMP) != 0u && mat.detailBumpIndex != INVALID_TEXTURE_INDEX);
    float3 T = float3(1.0, 0.0, 0.0);
    float3 B = float3(0.0, 0.0, 1.0);
    float3 N;
    if (needTBN)
        BuildSafeTBN(vertexNormal, tangent, bitangent, T, B, N);
    else
    {
        float nLen2 = dot(vertexNormal, vertexNormal);
        N = (nLen2 > 1e-8 && isfinite(nLen2)) ? (vertexNormal * rsqrt(nLen2)) : float3(0.0, 1.0, 0.0);
    }
    return EvalStandardMaterialTBN(mat, diffuse, uv, uvDdx, uvDdy, T, B, N, needTBN);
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

MaterialSurface EvalTerrainMaterial(TerrainMaterialData mat, float2 uv, float2 uvDdx, float2 uvDdy, float3 vertexNormal, float3 tangent, float3 bitangent)
{
    float2 detailUV = uv * mat.detailScale;
    float2 detailDdx = uvDdx * mat.detailScale;
    float2 detailDdy = uvDdy * mat.detailScale;

    float4 baseSample = SampleTerrainTextureGrad(mat.baseAlbedoIndex, uv, uvDdx, uvDdy);
    float4 mask = SampleTerrainTextureGrad(mat.blendMaskIndex, uv, uvDdx, uvDdy);
    float maskSum = dot(mask, float4(1, 1, 1, 1));
    if (maskSum > 0.001)
        mask = mask / maskSum;
    else
        mask = float4(0.25, 0.25, 0.25, 0.25);

    float3 detailR = SampleTerrainDetailGrad(mat.detailR_Index, detailUV, detailDdx, detailDdy);
    float3 detailG = SampleTerrainDetailGrad(mat.detailG_Index, detailUV, detailDdx, detailDdy);
    float3 detailB = SampleTerrainDetailGrad(mat.detailB_Index, detailUV, detailDdx, detailDdy);
    float3 detailA = SampleTerrainDetailGrad(mat.detailA_Index, detailUV, detailDdx, detailDdy);
    float3 blendedDetail = detailR * mask.r + detailG * mask.g + detailB * mask.b + detailA * mask.a;

    MaterialSurface s;
    s.albedo = ApplyDetailModulation(baseSample.rgb, blendedDetail);

    float3 N = normalize(vertexNormal);
    BumpSample normalR = SampleTerrainNormalGrad(mat.normalR_Index, detailUV, detailDdx, detailDdy);
    BumpSample normalG = SampleTerrainNormalGrad(mat.normalG_Index, detailUV, detailDdx, detailDdy);
    BumpSample normalB = SampleTerrainNormalGrad(mat.normalB_Index, detailUV, detailDdx, detailDdy);
    BumpSample normalA = SampleTerrainNormalGrad(mat.normalA_Index, detailUV, detailDdx, detailDdy);
    float3 blendSum = normalR.normal * mask.r + normalG.normal * mask.g + normalB.normal * mask.b + normalA.normal * mask.a;
    float blendLen = max(length(blendSum), 1e-4);
    float variance = normalR.variance * mask.r + normalG.variance * mask.g + normalB.variance * mask.b + normalA.variance * mask.a
        + (1.0 - min(blendLen, 1.0)) / blendLen;
    float3x3 TBN = float3x3(normalize(tangent), normalize(bitangent), N);
    s.N = normalize(mul(blendSum / blendLen, TBN));

    s.metallic = 0.0;
    s.roughness = 0.5;
    s.ao = 1.0;
    if ((mat.flags & MAT_FLAG_HAS_PBR_LAYER) != 0u)
    {
        float3 pbrR = SampleTerrainTextureGrad(mat.pbrR_Index, detailUV, detailDdx, detailDdy).rgb;
        float3 pbrG = SampleTerrainTextureGrad(mat.pbrG_Index, detailUV, detailDdx, detailDdy).rgb;
        float3 pbrB = SampleTerrainTextureGrad(mat.pbrB_Index, detailUV, detailDdx, detailDdy).rgb;
        float3 pbrA = SampleTerrainTextureGrad(mat.pbrA_Index, detailUV, detailDdx, detailDdy).rgb;
        float3 blendedPBR = pbrR * mask.r + pbrG * mask.g + pbrB * mask.b + pbrA * mask.a;
        s.metallic = blendedPBR.r;
        s.roughness = blendedPBR.g;
        s.ao = blendedPBR.b;
    }
    s.roughness = RoughnessWithVariance(s.roughness, variance);
    s.emissive = 0.0;
    s.shadingClass = SHADING_CLASS_STANDARD;
    s.transmission = 0.0;
    return s;
}

#endif
