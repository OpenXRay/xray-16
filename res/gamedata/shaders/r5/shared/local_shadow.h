#ifndef SHARED_LOCAL_SHADOW_H
#define SHARED_LOCAL_SHADOW_H

#include "local_shadow_common.h"

#ifdef LOCAL_SHADOW_RECEIVER

StructuredBuffer<LocalShadowView> g_LocalShadowTiles : register(t34);
Texture2DArray<float> g_LocalShadowStatic : register(t35);
Texture2DArray<float> g_LocalShadowDyn : register(t36);
Texture2D<float> g_LocalShadowHud : register(t38);

uint LocalShadowCachedSlot(uint baseSlot, bool pointLight, float3 worldPos)
{
    LocalShadowView base = g_LocalShadowTiles[baseSlot];
    if (base.zparams.w != 1.0)
        return 0xFFFFFFFFu;
    if (!pointLight)
        return baseSlot;
    float3 d = worldPos - base.lightPos.xyz;
    float3 a = abs(d);
    uint face = (a.x >= a.y && a.x >= a.z) ? (d.x >= 0.0 ? 0u : 1u)
              : (a.y >= a.z) ? (d.y >= 0.0 ? 2u : 3u) : (d.z >= 0.0 ? 4u : 5u);
    return baseSlot + face;
}

float LocalShadowLinearDepth(float z, float n, float f)
{
    return n * f / (n + z * (f - n));
}

// C2-continuous cubic B-spline 4-tap weights (sums to 1.0 identically for all f in [0, 1])
float4 LocalShadowBSplineWeights(float f)
{
    float f2 = f * f;
    float f3 = f2 * f;
    float om = 1.0 - f;
    return float4(
        (om * om * om) * (1.0 / 6.0),
        (3.0 * f3 - 6.0 * f2 + 4.0) * (1.0 / 6.0),
        (-3.0 * f3 + 3.0 * f2 + 3.0 * f + 1.0) * (1.0 / 6.0),
        f3 * (1.0 / 6.0));
}

float2 LocalShadowHudLayer(LocalShadowView t, float3 wp, float3 N)
{
    float4 c0 = mul(t.hudViewProj, float4(wp, 1.0));
    if (c0.w <= t.hudZ.x)
        return float2(1.0, 0.0);
    float4 c = mul(t.hudViewProj, float4(wp + N * (c0.w * t.hudZ.z), 1.0));
    if (c.w <= 0.0)
        return float2(1.0, 0.0);
    float2 ndc = c.xy / c.w;
    if (any(abs(ndc) > 1.0))
        return float2(1.0, 0.0);

    float tileW = t.hud.w;
    float2 pl = clamp((ndc * 0.5 + 0.5) * tileW, 1.5, tileW - 1.5) - 0.5;
    int2 base = int2(floor(pl));
    float2 f = pl - float2(base);
    float4 wx = LocalShadowBSplineWeights(f.x);
    float4 wy = LocalShadowBSplineWeights(f.y);
    int2 origin = int2(t.hud.yz);
    int maxT = max(int(tileW) - 2, 1);

    float dRef = c.w - t.hudZ.w;
    float dSurf = c0.w - t.hudZ.w;
    float lit = 0.0;
    float thickSum = 0.0;
    float thickW = 0.0;

    [unroll]
    for (int dy = 0; dy < 4; ++dy)
    {
        int cy = clamp(base.y + dy - 1, 1, maxT);
        [unroll]
        for (int dx = 0; dx < 4; ++dx)
        {
            int cx = clamp(base.x + dx - 1, 1, maxT);
            float w = wx[dx] * wy[dy];
            float dOcc = LocalShadowLinearDepth(g_LocalShadowHud.Load(int3(origin + int2(cx, cy), 0)), t.hudZ.x, t.hudZ.y);
            if (dOcc >= dRef)
            {
                lit += w;
            }
            else
            {
                thickSum += max(dSurf - dOcc, 0.0) * w;
                thickW += w;
            }
        }
    }
    return float2(lit, thickW > 1e-4 ? thickSum / thickW : 0.0);
}

float2 LocalShadow(uint slot, float3 wp, float3 N, bool hudReceiver)
{
    LocalShadowView t = g_LocalShadowTiles[slot];
    if (t.zparams.w != 1.0)
        return float2(1.0, 0.0);
    bool hudSpot = t.shape.z > 0.5;
    float2 hud = (hudReceiver || hudSpot) && t.hud.x > 0.5 ? LocalShadowHudLayer(t, wp, N) : float2(1.0, 0.0);
    float4 c0 = mul(t.viewProj, float4(wp, 1.0));
    if (c0.w <= t.zparams.x)
        return hud;
    float4 c = mul(t.viewProj, float4(wp + N * (c0.w * t.zparams.z), 1.0));
    if (c.w <= 0.0)
        return hud;
    float2 ndc = c.xy / c.w;
    if (any(abs(ndc) > 1.0))
        return hud;

    float tileW = t.rect.z;
    float2 pl = clamp((ndc * 0.5 + 0.5) * tileW, 1.5, tileW - 1.5) - 0.5;
    int2 base = int2(floor(pl));
    float2 f = pl - float2(base);
    float4 wx = LocalShadowBSplineWeights(f.x);
    float4 wy = LocalShadowBSplineWeights(f.y);
    int2 origin = int2(t.rect.xy);
    int maxT = max(int(tileW) - 2, 1);
    int layer = int(t.shape.y);

    float dRef = c.w - t.rect.w;
    float dSurf = c0.w - t.rect.w;
    float lit = 0.0;
    float thickSum = 0.0;
    float thickW = 0.0;

    // 4x4 C2 cubic B-spline PCF: completely eliminates sawtooth staircase pixelation with zero noise or jitter
    [unroll]
    for (int dy = 0; dy < 4; ++dy)
    {
        int cy = clamp(base.y + dy - 1, 1, maxT);
        [unroll]
        for (int dx = 0; dx < 4; ++dx)
        {
            int cx = clamp(base.x + dx - 1, 1, maxT);
            float w = wx[dx] * wy[dy];
            int4 coord = int4(origin + int2(cx, cy), layer, 0);
            float z = max(g_LocalShadowStatic.Load(coord), g_LocalShadowDyn.Load(coord));
            float dOcc = LocalShadowLinearDepth(z, t.zparams.x, t.zparams.y);
            if (dOcc >= dRef)
            {
                lit += w;
            }
            else
            {
                thickSum += max(dSurf - dOcc, 0.0) * w;
                thickW += w;
            }
        }
    }
    return float2(min(lit, hud.x), max(thickW > 1e-4 ? thickSum / thickW : 0.0, hud.y));
}

// Fast 2x2 bilinear PCF local shadow lookup for volumetric froxels (4x fewer atlas loads; trilinear + temporal filtering smooths edges)
float LocalShadowFast(uint slot, float3 wp)
{
    LocalShadowView t = g_LocalShadowTiles[slot];
    if (t.zparams.w != 1.0)
        return 1.0;
    float4 c = mul(t.viewProj, float4(wp, 1.0));
    if (c.w <= t.zparams.x)
        return 1.0;
    float2 ndc = c.xy / c.w;
    if (any(abs(ndc) > 1.0))
        return 1.0;

    float tileW = t.rect.z;
    float2 pl = clamp((ndc * 0.5 + 0.5) * tileW, 1.0, tileW - 1.0) - 0.5;
    int2 base = int2(floor(pl));
    float2 f = pl - float2(base);
    int2 origin = int2(t.rect.xy);
    int maxT = max(int(tileW) - 2, 1);
    int layer = int(t.shape.y);
    float dRef = c.w - t.rect.w;

    int cx0 = clamp(base.x, 1, maxT);
    int cx1 = clamp(base.x + 1, 1, maxT);
    int cy0 = clamp(base.y, 1, maxT);
    int cy1 = clamp(base.y + 1, 1, maxT);

    float z00 = max(g_LocalShadowStatic.Load(int4(origin + int2(cx0, cy0), layer, 0)),
                    g_LocalShadowDyn.Load(int4(origin + int2(cx0, cy0), layer, 0)));
    float z10 = max(g_LocalShadowStatic.Load(int4(origin + int2(cx1, cy0), layer, 0)),
                    g_LocalShadowDyn.Load(int4(origin + int2(cx1, cy0), layer, 0)));
    float z01 = max(g_LocalShadowStatic.Load(int4(origin + int2(cx0, cy1), layer, 0)),
                    g_LocalShadowDyn.Load(int4(origin + int2(cx0, cy1), layer, 0)));
    float z11 = max(g_LocalShadowStatic.Load(int4(origin + int2(cx1, cy1), layer, 0)),
                    g_LocalShadowDyn.Load(int4(origin + int2(cx1, cy1), layer, 0)));

    float l00 = LocalShadowLinearDepth(z00, t.zparams.x, t.zparams.y) >= dRef ? 1.0 : 0.0;
    float l10 = LocalShadowLinearDepth(z10, t.zparams.x, t.zparams.y) >= dRef ? 1.0 : 0.0;
    float l01 = LocalShadowLinearDepth(z01, t.zparams.x, t.zparams.y) >= dRef ? 1.0 : 0.0;
    float l11 = LocalShadowLinearDepth(z11, t.zparams.x, t.zparams.y) >= dRef ? 1.0 : 0.0;
    return lerp(lerp(l00, l10, f.x), lerp(l01, l11, f.x), f.y);
}

#else

uint LocalShadowCachedSlot(uint baseSlot, bool pointLight, float3 worldPos)
{
    return 0xFFFFFFFFu;
}

float2 LocalShadow(uint slot, float3 wp, float3 N, bool hudReceiver)
{
    return float2(1.0, 0.0);
}

float LocalShadowFast(uint slot, float3 wp)
{
    return 1.0;
}

#endif

#endif
