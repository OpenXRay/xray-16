#ifndef DEFERRED_LIGHT_BODY_H
#define DEFERRED_LIGHT_BODY_H

#define SM_6_0
#if TILE_LIGHTS
#define CLUSTERED_LIGHTING_FORWARD
#define LOCAL_SHADOW_RECEIVER
#endif
#if TILE_SUN_MIXED
#define SUN_SHADOW_RECEIVER
#endif
#include "common.h"
#include "bindless_common.h"
#include "deferred_tiles.h"

Texture2D<float> g_GBufferDepth : register(t30);
Texture2D<float4> g_GBufferNormal : register(t31);
Texture2D<float4> g_GBufferBaseColor : register(t32);
Texture2D<float4> g_GBufferMaterial : register(t37);
StructuredBuffer<uint> g_TileList : register(t33);
RWTexture2D<float4> g_SceneColor : register(u0);

[numthreads(TILE_SIZE, TILE_SIZE, 1)]
void main(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    uint tile = g_TileList[listBase + gid.x];
    uint2 p = uint2(tile % tilesX, tile / tilesX) * TILE_SIZE + gtid.xy;
    uint width, height;
    g_GBufferDepth.GetDimensions(width, height);
    if (p.x >= width || p.y >= height)
        return;

    float4 n = g_GBufferNormal[p];
    if (dot(n.xyz, n.xyz) < 0.25)
        return;

    float depth = g_GBufferDepth[p];

    float4 bc = g_GBufferBaseColor[p];
    bc.rgb = saturate(bc.rgb);
    bc.rgb *= bc.rgb;
    float4 m = g_GBufferMaterial[p];
    float4 c = g_SceneColor[p];
    float2 pixel = float2(p) + 0.5;
    bool hudReceiver = GBufferIsHud(m);
    float3 worldPos = reconstruct_world_pos(pixel, depth, hudReceiver);
#if TILE_SUN_MIXED
    float sunVis = -1.0;
#else
    float sunVis = 1.0;
#endif
    float3 shadingN = normalize(n.xyz);
    float3 geometricN = GBufferGeometricNormal(m, shadingN);
    float3 lit = c.rgb + shade_pbr(bc.rgb, shadingN, worldPos, bc.a, abs(n.w), c.a, float4(pixel, depth, 1.0), sunVis,
        GBufferShadingClass(m), m.y, true, 0.0, geometricN, GBufferSkyVisibility(m), hudReceiver, hybridSkipMask);
#if TILE_SUN_MIXED
    if (dev_param_3.y > 0.5)
        lit = SunShadowDebugColor(lit, worldPos, hudReceiver);
#endif
    g_SceneColor[p] = float4(lit, 1.0);
}

#endif
