#ifndef SHARED_VOLUMETRIC_H
#define SHARED_VOLUMETRIC_H

cbuffer VolumetricParams : register(b3)
{
    uint g_VolGridX;
    uint g_VolGridY;
    uint g_VolGridZ;
    uint g_VolFlags;
    float g_VolNear;
    float g_VolFar;
    float g_VolFogDensity;
    float g_VolFogHeight;
    uint g_VolFrameIndex;
    float g_VolCameraMotion;
    float g_VolFogStart;
    float g_VolTime;
    uint g_VolLightCount;
    uint g_VolHistoryValid;
    uint g_VolModifierCount;
    uint g_VolHasSkyProbes;
    float4x4 g_VolPrevViewProj;
    float4x4 g_VolPrevView;
    float4x4 g_VolInvViewProj;
};

static const uint VOL_FLAG_FOG = 1u;
static const uint VOL_FLAG_LIGHTS = 2u;
static const uint VOL_FLAG_SMOKE = 4u;
static const uint VOL_FLAG_VSM_ACTIVE = 8u;
static const uint VOL_FLAG_VSM_DYN = 16u;
static const uint VOL_FLAG_HAS_SUNSHAFTS = 32u;

float VolSliceDepth(float sliceCoord)
{
    float t = saturate(sliceCoord / float(g_VolGridZ));
    return g_VolNear * pow(max(g_VolFar / max(g_VolNear, 1e-3), 1.001), t);
}

float VolSliceZ(uint z)
{
    return VolSliceDepth(float(z) + 0.5);
}

float VolSliceTFromViewZ(float viewZ)
{
    return log(max(viewZ / max(g_VolNear, 1e-3), 1.0)) / log(max(g_VolFar / max(g_VolNear, 1e-3), 1.001));
}

float3 VolRayDirFromUV(float2 uv)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 clip = float4(ndc, 0.5, 1.0);
    float4 world = mul(g_VolInvViewProj, clip);
    float3 farPos = world.xyz / max(world.w, 1e-6);
    return normalize(farPos - eye_position);
}

// Per-froxel spatial-temporal IGN jitter so slices never band or jump uniformly across screen
float3 VolCellJitter(uint3 cell, uint frameIndex)
{
    float phase = float(frameIndex & 15u);
    float2 p = float2(cell.xy) + float2(float(cell.z) * 1.7, float(cell.z) * 3.1) + phase * 5.588238;
    float jx = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))) - 0.5;
    float jy = frac(52.9829189 * frac(dot(p + float2(17.3, 41.7), float2(0.06711056, 0.00583715)))) - 0.5;
    float jz = frac(52.9829189 * frac(dot(p + float2(73.1, 19.9), float2(0.06711056, 0.00583715)))) - 0.5;
    return float3(jx * 0.25, jy * 0.25, jz * 0.50);
}

float3 VolWorldPosAtViewZ(uint2 cellXY, float2 jitterXY, float viewZ)
{
    float2 uv = (float2(cellXY) + 0.5 + jitterXY) / float2(g_VolGridX, g_VolGridY);
    float3 dir = VolRayDirFromUV(uv);
    float rayLen = viewZ / max(dot(dir, camera_direction.xyz), 1e-3);
    return eye_position + dir * rayLen;
}

float3 VolWorldPos(uint3 cell, float3 jitter)
{
    float viewZ = VolSliceDepth(float(cell.z) + 0.5 + jitter.z);
    return VolWorldPosAtViewZ(cell.xy, jitter.xy, viewZ);
}

float VolHash(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float VolNoise(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = VolHash(i);
    float n100 = VolHash(i + float3(1, 0, 0));
    float n010 = VolHash(i + float3(0, 1, 0));
    float n110 = VolHash(i + float3(1, 1, 0));
    float n001 = VolHash(i + float3(0, 0, 1));
    float n101 = VolHash(i + float3(1, 0, 1));
    float n011 = VolHash(i + float3(0, 1, 1));
    float n111 = VolHash(i + float3(1, 1, 1));
    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    return lerp(lerp(nx00, nx10, f.y), lerp(nx01, nx11, f.y), f.z);
}

float VolHG(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4);
    return (1.0 - g2) / (4.0 * 3.14159265 * denom * sqrt(denom));
}

#endif
