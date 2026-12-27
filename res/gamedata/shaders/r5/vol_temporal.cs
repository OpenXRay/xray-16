#define SM_6_0
#include "common.h"
#include "shared/volumetric.h"

Texture3D<float4> g_Scatter : register(t0);
Texture3D<float4> g_History : register(t1);
RWTexture3D<float4> g_Resolved : register(u0);

float4 LoadScatter(int3 cell)
{
    cell = clamp(cell, int3(0, 0, 0), int3(g_VolGridX, g_VolGridY, g_VolGridZ) - 1);
    return g_Scatter[cell];
}

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    if (cell.x >= g_VolGridX || cell.y >= g_VolGridY || cell.z >= g_VolGridZ)
        return;

    int3 p = int3(cell);
    float4 current = LoadScatter(p);
    if (g_VolHistoryValid == 0u)
    {
        g_Resolved[cell] = current;
        return;
    }

    float3 wp = VolWorldPos(cell, 0.0);
    float4 prevClip = mul(g_VolPrevViewProj, float4(wp, 1.0));
    float3 prevNdc = prevClip.xyz / max(prevClip.w, 1e-6);
    float2 prevUV = float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
    float prevViewZ = mul(g_VolPrevView, float4(wp, 1.0)).z;
    float prevT = VolSliceTFromViewZ(prevViewZ);
    float3 prevUVW = float3(prevUV, saturate(prevT));

    if (any(prevUV < 0.0) || any(prevUV > 1.0) || prevClip.w <= 0.0 || prevViewZ < g_VolNear || prevViewZ > g_VolFar)
    {
        g_Resolved[cell] = current;
        return;
    }

    float4 history = g_History.SampleLevel(smp_rtlinear, prevUVW, 0);

    // Measure exact per-froxel screen + depth displacement so fast camera turns never lag behind
    float2 currUV = (float2(cell.xy) + 0.5) / float2(g_VolGridX, g_VolGridY);
    float currT = (float(cell.z) + 0.5) / float(g_VolGridZ);
    float2 froxelDeltaXY = (prevUV - currUV) * float2(g_VolGridX, g_VolGridY);
    float froxelDeltaZ = (prevT - currT) * float(g_VolGridZ);
    float froxelSpeed = length(float3(froxelDeltaXY, froxelDeltaZ * 0.5));
    float speedT = saturate(max(g_VolCameraMotion, froxelSpeed * 0.45));

    // 7-tap 3D cross variance clamp (center + 6 axial neighbors): 3.85x fewer 3D texture reads than 3x3x3
    float4 n0 = current;
    float4 n1 = LoadScatter(p + int3(-1, 0, 0));
    float4 n2 = LoadScatter(p + int3( 1, 0, 0));
    float4 n3 = LoadScatter(p + int3( 0,-1, 0));
    float4 n4 = LoadScatter(p + int3( 0, 1, 0));
    float4 n5 = LoadScatter(p + int3( 0, 0,-1));
    float4 n6 = LoadScatter(p + int3( 0, 0, 1));
    float4 mean = (n0 + n1 + n2 + n3 + n4 + n5 + n6) * (1.0 / 7.0);
    float4 m2 = (n0 * n0 + n1 * n1 + n2 * n2 + n3 * n3 + n4 * n4 + n5 * n5 + n6 * n6) * (1.0 / 7.0);
    float4 sigma = sqrt(max(m2 - mean * mean, 0.0));
    float gamma = lerp(1.30, 0.50, speedT);
    float4 minBound = max(mean - sigma * gamma, 0.0);
    float4 maxBound = mean + sigma * gamma;
    float4 clampedHistory = clamp(history, minBound, maxBound);

    // Snap fast when history disagrees strongly (e.g. geometry occluding/revealing a light cone during turn)
    float clipDelta = length(clampedHistory.rgb - history.rgb) / max(length(mean.rgb) + 0.05, 0.05);
    float disocc = saturate(clipDelta * 1.5);

    float blend = lerp(0.14, 0.58, speedT);
    blend = max(blend, disocc * 0.72);
    // Keep gentle neighborhood smoothing only when stationary so moving cones stay crisp and locked
    float4 smoothedCurrent = lerp(current, mean, lerp(0.28, 0.0, speedT));
    g_Resolved[cell] = lerp(clampedHistory, smoothedCurrent, blend);
}
