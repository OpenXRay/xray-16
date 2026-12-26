#ifndef SHARED_SKY_IBL_H
#define SHARED_SKY_IBL_H

#include "shared/sky_visibility.h"

#ifdef SKY_PROBE_DIAGNOSTICS
#include "shared/sky_visibility_debug_data.h"
#endif

StructuredBuffer<float4> g_SkyIrradiance : register(t46);
TextureCube<float4> g_SkySpecular : register(t47);
Texture2D<float4> g_SkyDFG : register(t48);
StructuredBuffer<SkyProbeRecord> g_SkyProbes : register(t49);
StructuredBuffer<uint> g_SkyProbeBricks : register(t52);
StructuredBuffer<SkyFineProbeRecord> g_SkyFineProbes : register(t53);

#define SKY_PROBE_RAY_MASK_STATIC 0x04u
#ifdef SKY_PROBE_RAY_QUERY
RaytracingAccelerationStructure g_SkyProbeTLAS : register(t50);
#endif

struct SkyProbeVisibility
{
    float c0;
    float3 c1;
    float confidence;
    bool valid;
};

bool SkyLightingEnabled()
{
    return sky_ibl.x > 0.5;
}

float3 SkyIrradiance(float3 n)
{
    float3 e = g_SkyIrradiance[0].rgb * 0.282095
        + g_SkyIrradiance[1].rgb * (0.488603 * n.y)
        + g_SkyIrradiance[2].rgb * (0.488603 * n.z)
        + g_SkyIrradiance[3].rgb * (0.488603 * n.x)
        + g_SkyIrradiance[4].rgb * (1.092548 * n.x * n.y)
        + g_SkyIrradiance[5].rgb * (1.092548 * n.y * n.z)
        + g_SkyIrradiance[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0))
        + g_SkyIrradiance[7].rgb * (1.092548 * n.x * n.z)
        + g_SkyIrradiance[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(e, 0.0);
}

struct SkyProbeCorner
{
    uint index;
    float weight;
    float unfilteredWeight;
    float trilinearWeight;
    float visibility;
    float c0;
    float3 c1;
    float3 position;
    bool valid;
#ifdef SKY_PROBE_DIAGNOSTICS
    float facingWeight;
    float preCubicWeight;
    uint sampleState;
    float4 moment;
#endif
};

float3 SkyProbeBiasedPositionForSpacing(float3 worldPos, float3 N, float3 V, float spacing)
{
    float maxViewOffset = min(0.18 * spacing, 0.25);
    return worldPos + N * min(0.06 * spacing, 0.10) + V * min(maxViewOffset, 0.35 * length(eye_position - worldPos));
}

float3 SkyProbeBiasedPosition(float3 worldPos, float3 N, float3 V)
{
    return SkyProbeBiasedPositionForSpacing(worldPos, N, V, sky_probe_origin.w);
}

bool SkyProbeFindFineBrick(float3 worldPos, float3 N, float3 V, out float3 fineBiased, out int3 coarseCell,
    out uint brick, out int3 localBase, out float3 localFrac)
{
    fineBiased = worldPos;
    coarseCell = int3(0, 0, 0);
    brick = SKY_PROBE_BRICK_NONE;
    localBase = int3(0, 0, 0);
    localFrac = 0.0;
    if (sky_ibl.w < 0.5)
        return false;
    int3 cellDims = int3(sky_probe_dims.xyz) - 1;
    if (any(cellDims <= 0))
        return false;
    float coarseSpacing = sky_probe_origin.w;
    float fineSpacing = coarseSpacing * (1.0 / float(SKY_PROBE_FINE_SUBDIV));
    fineBiased = SkyProbeBiasedPositionForSpacing(worldPos, N, V, fineSpacing);
    // Select the coarse brick cell from a view-independent normal-biased position so view-ray
    // biasing cannot eject near-boundary surface points out of their fine brick.
    float3 lookupLocal = (worldPos + N * min(0.06 * fineSpacing, 0.10) - sky_probe_origin.xyz) / coarseSpacing;
    if (any(lookupLocal < 0.0) || any(lookupLocal >= float3(cellDims)))
        return false;
    coarseCell = int3(floor(lookupLocal));
    uint cellIdx = uint(coarseCell.x) + uint(cellDims.x) * (uint(coarseCell.y) + uint(cellDims.y) * uint(coarseCell.z));
    brick = g_SkyProbeBricks[cellIdx];
    if (brick == SKY_PROBE_BRICK_NONE)
        return false;

    float3 coarseLocal = (fineBiased - sky_probe_origin.xyz) / coarseSpacing;
    float3 cellFine = clamp((coarseLocal - float3(coarseCell)) * float(SKY_PROBE_FINE_SUBDIV), 0.0, float(SKY_PROBE_FINE_SUBDIV));
    localBase = min(int3(floor(cellFine)), int(SKY_PROBE_FINE_SUBDIV) - 1);
    localFrac = cellFine - float3(localBase);
    return true;
}

void SkyProbeFinalizeCorner(inout SkyProbeCorner result, float3 worldPos, float3 N, float visibility, float4 moment, bool fine)
{
    float3 toProbe = result.position - worldPos;
    float cosAngle = dot(toProbe, N) / max(length(toProbe), 1e-4);
    float facing = saturate((cosAngle + 0.05) / 1.05);
    float facingWeight = facing * facing;
    result.visibility = visibility;
    float weight = facingWeight * visibility;
#ifdef SKY_PROBE_DIAGNOSTICS
    result.facingWeight = facingWeight;
    result.moment = moment;
    result.preCubicWeight = weight;
    result.sampleState = 4u;
#endif
    if (weight < 0.2)
        weight *= weight * weight * 25.0;
    // A common floor cancels during normalization when every fine probe is blocked.
    // Keep the coarse path unchanged for low-weight, grazing ground samples.
    result.unfilteredWeight = weight * result.trilinearWeight;
    result.weight = fine ? result.unfilteredWeight * smoothstep(0.05, 0.25, visibility)
                         : max(weight, 1e-7) * result.trilinearWeight;
    result.valid = true;
}

SkyProbeCorner SkyProbeEvaluateFineCorner(float3 worldPos, float3 N, float3 biased, int3 coarseCell, uint brick,
    int3 localBase, float3 localFrac, uint corner)
{
    SkyProbeCorner result = (SkyProbeCorner)0;
    float fineSpacing = sky_probe_origin.w * (1.0 / float(SKY_PROBE_FINE_SUBDIV));
    int3 offset = int3(corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u);
    int3 localCell = localBase + offset;
    float3 trilinear = lerp(1.0 - localFrac, localFrac, float3(offset));
    result.index = brick * SKY_PROBE_FINE_BRICK_PROBES + uint(localCell.x) +
        SKY_PROBE_FINE_BRICK_SIDE * (uint(localCell.y) + SKY_PROBE_FINE_BRICK_SIDE * uint(localCell.z));
    result.trilinearWeight = trilinear.x * trilinear.y * trilinear.z;
#ifdef SKY_PROBE_DIAGNOSTICS
    result.sampleState = 1u;
#endif
    if (result.trilinearWeight <= 0.0)
        return result;
    SkyFineProbeRecord record = g_SkyFineProbes[result.index];
    SkyVisibilityUnpack(uint2(record.visibility[0], record.visibility[1]), result.c0, result.c1);
#ifdef SKY_PROBE_DIAGNOSTICS
    result.sampleState = SkyVisibilityBaked(result.c0) ? 3u : 2u;
#endif
    if (!SkyVisibilityValid(result.c0))
        return result;
    int3 fineCell = coarseCell * int(SKY_PROBE_FINE_SUBDIV) + localCell;
    result.position = sky_probe_origin.xyz + float3(fineCell) * fineSpacing + SkyProbeUnpackOffset(record.visibility[2], fineSpacing);
    float4 moment;
    float visibility = SkyFineProbeChebyshev(record, result.position, biased, fineSpacing, moment);
    SkyProbeFinalizeCorner(result, worldPos, N, visibility, moment, true);
    return result;
}

SkyProbeCorner SkyProbeEvaluateCorner(float3 worldPos, float3 N, float3 biased, uint corner)
{
    SkyProbeCorner result = (SkyProbeCorner)0;
    float spacing = sky_probe_origin.w;
    int3 dims = int3(sky_probe_dims.xyz);
    float3 local = clamp((biased - sky_probe_origin.xyz) / spacing, 0.0, sky_probe_dims.xyz - 1.0);
    int3 base = min(int3(floor(local)), max(dims - 2, 0));
    float3 f = local - float3(base);
    int3 offset = int3(corner & 1u, (corner >> 1) & 1u, (corner >> 2) & 1u);
    int3 cell = min(base + offset, dims - 1);
    float3 trilinear = lerp(1.0 - f, f, float3(offset));
    result.index = uint(cell.x) + uint(dims.x) * (uint(cell.y) + uint(dims.y) * uint(cell.z));
    result.trilinearWeight = trilinear.x * trilinear.y * trilinear.z;
#ifdef SKY_PROBE_DIAGNOSTICS
    result.sampleState = 1u;
#endif
    if (result.trilinearWeight <= 0.0)
        return result;
    SkyProbeRecord record = g_SkyProbes[result.index];
    SkyVisibilityUnpack(record.visibility.xy, result.c0, result.c1);
#ifdef SKY_PROBE_DIAGNOSTICS
    result.sampleState = SkyVisibilityBaked(result.c0) ? 3u : 2u;
#endif
    if (!SkyVisibilityValid(result.c0))
        return result;
    result.position = sky_probe_origin.xyz + float3(cell) * spacing + SkyProbeUnpackOffset(record.visibility.z, spacing);
    float4 moment;
    float visibility = SkyProbeChebyshev(record, result.position, biased + N * min(0.03 * spacing, 0.15), spacing, moment);
    SkyProbeFinalizeCorner(result, worldPos, N, visibility, moment, false);
    return result;
}

float SkyProbeCornerSupport(SkyProbeCorner corner)
{
    return corner.weight > 0.0 ? corner.visibility * saturate(corner.trilinearWeight * 16.0) : 0.0;
}

void SkyProbeAccumulateCorner(SkyProbeCorner corner, inout SkyProbeVisibility result, inout float weightSum, inout float bestVis)
{
    if (!corner.valid)
        return;
    result.c0 += corner.c0 * corner.weight;
    result.c1 += corner.c1 * corner.weight;
    weightSum += corner.weight;
    bestVis = max(bestVis, SkyProbeCornerSupport(corner));
}

void SkyProbeNormalizeVisibility(inout SkyProbeVisibility result, float weightSum, float bestVis, float confidenceLimit)
{
    if (weightSum > 1e-12)
    {
        result.c0 /= weightSum;
        result.c1 /= weightSum;
        result.confidence = min(saturate(bestVis * 4.0), confidenceLimit);
    }
    result.c0 *= result.confidence;
    result.c1 *= result.confidence;
}

SkyProbeVisibility SkyProbeSampleCoarse(float3 worldPos, float3 N, float3 V)
{
    SkyProbeVisibility result = (SkyProbeVisibility)0;
    result.valid = true;
    float3 biased = SkyProbeBiasedPosition(worldPos, N, V);
    float weightSum = 0.0, bestVis = 0.0;
    for (uint i = 0u; i < 8u; ++i)
        SkyProbeAccumulateCorner(SkyProbeEvaluateCorner(worldPos, N, biased, i), result, weightSum, bestVis);
    SkyProbeNormalizeVisibility(result, weightSum, bestVis, 1.0);
    return result;
}

SkyProbeVisibility SkyProbeSample(float3 worldPos, float3 N, float3 V)
{
    SkyProbeVisibility result = (SkyProbeVisibility)0;
    if (sky_probe_dims.w < 0.5)
        return result;
    result.valid = true;

    float3 fineBiased, localFrac;
    int3 coarseCell, localBase;
    uint brick;
    if (SkyProbeFindFineBrick(worldPos, N, V, fineBiased, coarseCell, brick, localBase, localFrac))
    {
        float weightSum = 0.0, bestVis = 0.0, unfilteredSum = 0.0;
        bool hasValidFine = false;
        for (uint i = 0u; i < 8u; ++i)
        {
            SkyProbeCorner corner = SkyProbeEvaluateFineCorner(worldPos, N, fineBiased, coarseCell, brick, localBase, localFrac, i);
            hasValidFine = hasValidFine || corner.valid;
            unfilteredSum += corner.unfilteredWeight;
            SkyProbeAccumulateCorner(corner, result, weightSum, bestVis);
        }
        // A valid but fully occluded stencil must stay dark, even if the coarse grid sees sky.
        if (!hasValidFine)
            return SkyProbeSampleCoarse(worldPos, N, V);
        // Keep the visibility fade after normalizing. A weak surviving corner cannot certify itself.
        float confidenceLimit = weightSum / max(unfilteredSum, 1e-12);
        SkyProbeNormalizeVisibility(result, weightSum, bestVis, confidenceLimit);
        return result;
    }
    return SkyProbeSampleCoarse(worldPos, N, V);
}

SkyProbeVisibility SkyVisibilityUniform(float visibility)
{
    SkyProbeVisibility result;
    result.c0 = saturate(visibility) / SKY_VISIBILITY_SH_Y0;
    result.c1 = 0.0;
    result.confidence = 1.0;
    result.valid = true;
    return result;
}

float SkyProbeVisibilityToward(SkyProbeVisibility visibility, float3 direction)
{
    return visibility.valid ? SkyVisibilityCosine(visibility.c0, visibility.c1, direction) : 1.0;
}

float SkySpecularOcclusion(float NdotV, float ao, float roughness)
{
    return saturate(pow(NdotV + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao);
}

float3 SkyAmbient(float3 albedo, float3 N, float3 V, float metallic, float roughness, float ao,
    SkyProbeVisibility visibility)
{
    float NdotV = max(dot(N, V), 1e-4);
    float3 F0 = CalculateF0(albedo, metallic);
    float2 dfg = g_SkyDFG.SampleLevel(smp_rtlinear, float2(NdotV, roughness), 0).rg;
    float3 specularWeight = F0 * dfg.x + dfg.y;
    specularWeight *= 1.0 + F0 * (1.0 / max(dfg.x + dfg.y, 1e-4) - 1.0);
    float3 R = normalize(lerp(reflect(-V, N), N, roughness * roughness));
    float3 specular = g_SkySpecular.SampleLevel(smp_rtlinear, R, roughness * sky_ibl.y).rgb
        * specularWeight * SkySpecularOcclusion(NdotV, ao, roughness) * SkyProbeVisibilityToward(visibility, R);
    float3 diffuse = saturate(1.0 - specularWeight) * (1.0 - metallic) * albedo * SkyIrradiance(N) * ao
        * SkyProbeVisibilityToward(visibility, N);
    return diffuse + specular;
}

#endif
