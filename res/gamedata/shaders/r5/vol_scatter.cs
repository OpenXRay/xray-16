#define SM_6_0
#define CLUSTERED_LIGHTING_FORWARD
#define LOCAL_SHADOW_RECEIVER
#include "common.h"
#include "bindless_common.h"
#include "shared/clustered_lighting.h"
#include "shared/vsm_sample.h"
#include "shared/volumetric.h"

Texture3D<float4> g_Density : register(t0);
Texture2D<float> g_Depth : register(t1);
RWTexture3D<float4> g_Scatter : register(u0);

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

    // Never evaluate lights or fog in froxels strictly behind solid geometry (prevents hull/wall bleed)
    if (z0 > tileMaxZ + 0.05)
    {
        g_Scatter[cell] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    float3 jitter = VolCellJitter(cell, g_VolFrameIndex);
    float rawViewZ = VolSliceDepth(float(cell.z) + 0.5 + jitter.z);
    // Clamp sample inside the visible air in front of the wall so jitter never crosses behind walls
    float clampedViewZ = min(rawViewZ, max(tileMaxZ - 0.04, g_VolNear));
    float3 wp = VolWorldPosAtViewZ(cell.xy, jitter.xy, clampedViewZ);

    float4 media = g_Density[cell];
    float density = media.a;

    float3 viewDir = normalize(wp - eye_position);
    float3 sunDir = normalize(-L_sun_dir_w);

    bool vsmActive = (g_VolFlags & VOL_FLAG_VSM_ACTIVE) != 0u;
    bool vsmDyn = (g_VolFlags & VOL_FLAG_VSM_DYN) != 0u;
    bool hasSunShafts = (g_VolFlags & VOL_FLAG_HAS_SUNSHAFTS) != 0u;

    float3 scatter = 0.0;
    if (density > 1e-5)
    {
        float sunVis = SampleVSMWorld(wp, vsmActive, vsmDyn);
        float sunCos = dot(viewDir, sunDir);
        float sunPhase = lerp(VolHG(sunCos, 0.62) * 12.5663706, 1.0, 0.30);
        float sunScale = hasSunShafts ? 0.16 : 0.42;
        float sunElevFade = saturate(-L_sun_dir_w.y * 6.0 + 0.15);

        float3 baseFog = media.rgb * lerp(0.62, 1.0, sunVis * 0.65 + 0.35);
        float3 sunGlow = L_sun_color * sunPhase * sunVis * sunScale * sunElevFade;
        scatter = density * (baseFog + sunGlow * lerp(float3(1.0, 1.0, 1.0), media.rgb, 0.35));
    }

    if ((g_VolFlags & VOL_FLAG_LIGHTS) != 0u && g_VolLightCount > 0u)
    {
        float2 screenPos = (float2(cell.xy) + 0.5) / float2(g_VolGridX, g_VolGridY) * screen_res.xy;
        uint cluster = GetClusterIndex(screenPos, clampedViewZ, cluster_params.xyz, cluster_scales);
        uint2 clusterData = g_ClusterGrid[cluster];
        uint count = min(clusterData.y, 64u);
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
            // Smooth near-emitter ramp + near-eye fade + quadratic range falloff prevents blinding cones
            float nearSoft = smoothstep(0.0, 0.85, dist);
            atten *= volFade * volFade * nearSoft * eyeFade;
            if (atten <= 1e-4)
                continue;

            uint slot = LocalShadowSlot(light, wp);
            if (slot != 0xffffffffu)
                atten *= LocalShadowFast(slot, wp);

            float lightPhase = lerp(VolHG(dot(viewDir, L), 0.42) * 12.5663706, 1.0, 0.50);
            localLighting += light.colorAndRange.rgb * atten * light.areaLength.z * lightPhase * 0.16;
        }

        if (dot(localLighting, localLighting) > 1e-10)
        {
            float3 drift = float3(g_VolTime * 0.10, -g_VolTime * 0.14, g_VolTime * 0.08);
            float dustNoise = 0.72 + 0.56 * VolNoise(wp * 0.28 + drift);
            // Subtle atmospheric indoor dust scattering with soft knee compression
            float lightMedia = max(density * 1.1, 0.016) * dustNoise;
            float3 localScatter = lerp(float3(1.0, 1.0, 1.0), media.rgb, 0.15) * lightMedia * localLighting;
            localScatter = localScatter / (1.0 + localScatter * 2.5);
            scatter += localScatter;
        }
    }

    g_Scatter[cell] = float4(scatter, density);
}
