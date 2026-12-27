#define SM_6_0
#include "common.h"
#include "shared/volumetric.h"

RWTexture3D<float4> g_Density : register(u0);

struct VolModifier
{
    float4 posRadius;
    float fogDensity;
    float power;
    uint flags;
    uint pad;
};
StructuredBuffer<VolModifier> g_VolModifiers : register(t1);
Texture2D<float> g_Depth : register(t2);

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

float SampleOutdoorMask(float3 wp)
{
    if (g_VolHasSkyProbes == 0u || sky_probe_dims.w < 0.5 || sky_probe_origin.w <= 0.0)
        return 1.0;

    float3 gridPos = (wp - sky_probe_origin.xyz) / sky_probe_origin.w;
    if (any(gridPos < 0.0) || any(gridPos > sky_probe_dims.xyz - 1.0))
        return 1.0;

    // Sample with zero normal/view bias so air froxels near ceilings never shift through roofs into outdoor probes
    SkyProbeVisibility vis = SkyProbeSample(wp, float3(0.0, 0.0, 0.0), float3(0.0, 0.0, 0.0));
    if (!vis.valid)
        return 0.0;

    float skyUp = SkyProbeVisibilityToward(vis, float3(0.0, 1.0, 0.0));
    float skyAvg = saturate(vis.c0 * SKY_VISIBILITY_SH_Y0);
    // Indoors (Skadovsk, bunkers, tunnels) have ~0 sky visibility; smooth fade across doorways/windows
    return smoothstep(0.10, 0.45, max(skyUp, skyAvg * 0.85));
}

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID)
{
    if (gtid.z == 0u)
    {
        if ((g_VolFlags & VOL_FLAG_FOG) != 0u && cell.x < g_VolGridX && cell.y < g_VolGridY)
            gs_TileMaxZ[gtid.y][gtid.x] = TileMaxViewZ(cell.xy);
        else
            gs_TileMaxZ[gtid.y][gtid.x] = g_VolFar;
    }
    GroupMemoryBarrierWithGroupSync();

    if (cell.x >= g_VolGridX || cell.y >= g_VolGridY || cell.z >= g_VolGridZ)
        return;

    float3 albedo = fog_color.rgb;
    if ((g_VolFlags & VOL_FLAG_FOG) == 0u || VolSliceDepth(float(cell.z)) > gs_TileMaxZ[gtid.y][gtid.x] + 0.05)
    {
        g_Density[cell] = float4(albedo, 0.0);
        return;
    }

    float3 jitter = VolCellJitter(cell, g_VolFrameIndex);
    float3 wp = VolWorldPos(cell, jitter);
    float density = 0.0;

    {
        float outdoorMask = SampleOutdoorMask(wp);
        if (outdoorMask > 0.001)
        {
            float distFromEye = length(wp - eye_position);
            float nearRamp = g_VolFogStart > 0.5
                ? smoothstep(g_VolFogStart * 0.25, g_VolFogStart, distFromEye)
                : smoothstep(0.5, 4.0, distFromEye);

            float relHeight = max(wp.y - (eye_position.y - 3.0), 0.0);
            float heightScale = lerp(0.55, 1.25, exp(-relHeight * g_VolFogHeight));
            float baseFog = max(g_VolFogDensity, 0.0) * heightScale * nearRamp * outdoorMask;

            float modPower = 0.0;
            float modDensity = 0.0;
            for (uint m = 0; m < g_VolModifierCount; ++m)
            {
                VolModifier mod = g_VolModifiers[m];
                if ((mod.flags & 4u) == 0u)
                    continue;
                float dist = length(wp - mod.posRadius.xyz);
                if (dist >= mod.posRadius.w)
                    continue;
                float att = 1.0 - dist / max(mod.posRadius.w, 1e-3);
                float p = mod.power * att;
                modPower += p;
                modDensity += mod.fogDensity * p;
            }
            if (modPower > 0.0)
                baseFog = (baseFog + modDensity * outdoorMask) / (modPower + 1.0);
            density += max(baseFog, 0.0);

            if ((g_VolFlags & VOL_FLAG_SMOKE) != 0u)
            {
                float3 drift = float3(g_VolTime * 0.14, -g_VolTime * 0.03, g_VolTime * 0.10);
                float n0 = VolNoise(wp * 0.032 + drift);
                float n1 = VolNoise(wp * 0.075 - drift * 1.4);
                density *= 0.78 + 0.44 * (n0 * 0.65 + n1 * 0.35);
            }
            else
            {
                density *= 0.92 + 0.16 * VolNoise(wp * 0.03);
            }
        }
    }

    g_Density[cell] = float4(albedo, max(density, 0.0));
}
