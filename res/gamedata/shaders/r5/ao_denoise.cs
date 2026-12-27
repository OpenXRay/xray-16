#define SM_6_0
#include "common.h"

cbuffer AoDenoiseParams : register(b4)
{
    float4 g_Screen;       // width, height, 1/width, 1/height
    uint g_HasHistory;
    uint g_UseMultiBounce;
    uint g_Pad0;
    uint g_Pad1;
};

Texture2D<float> g_AoRaw : register(t0);
Texture2D<float> g_Depth : register(t1);
Texture2D<float4> g_Normal : register(t2);
Texture2D<float4> g_BaseColor : register(t3);
Texture2D<float> g_History : register(t5);
Texture2D<float2> g_Motion : register(t6);
RWTexture2D<float> g_AoHistOut : register(u0);
RWTexture2D<float4> u_SceneColor : register(u1);

// Jimenez 2016 GTAO multi-bounce approximation (scalar albedo luminance)
float MultiBounceAO(float ao, float albedoLuma)
{
    float a = 2.0404 * albedoLuma - 0.3324;
    float b = -4.7951 * albedoLuma + 0.6417;
    float c = 2.7552 * albedoLuma + 0.6903;
    return saturate(max(ao, ((ao * a + b) * ao + c) * ao));
}

[numthreads(8, 8, 1)]
void main(uint3 dtID : SV_DispatchThreadID)
{
    int2 px = int2(dtID.xy);
    int2 dim = int2(g_Screen.xy);
    if (px.x >= dim.x || px.y >= dim.y)
        return;

    float depthC = g_Depth.Load(int3(px, 0));
    if (depthC <= 0.0)
    {
        g_AoHistOut[px] = 1.0;
        return;
    }

    float3 nC = g_Normal.Load(int3(px, 0)).xyz;
    float nCLen = dot(nC, nC);
    bool hasN = nCLen > 0.25;
    if (hasN)
        nC *= rsqrt(nCLen);

    uint rawW, rawH;
    g_AoRaw.GetDimensions(rawW, rawH);
    int2 halfDim = int2(rawW, rawH);
    int2 baseHalf = clamp(px / 2, int2(0, 0), halfDim - int2(1, 1));
    float aoCenter = g_AoRaw.Load(int3(baseHalf, 0));
    float depthTol = max(depthC * 0.035, 1e-4);

    float sum = 0.0;
    float wSum = 0.0;
    float aoMin = 1.0;
    float aoMax = 0.0;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    [unroll]
    for (int dx = -1; dx <= 1; ++dx)
    {
        int2 hq = clamp(baseHalf + int2(dx, dy), int2(0, 0), halfDim - int2(1, 1));
        int2 q = min(hq * 2, dim - int2(1, 1));
        float dQ = g_Depth.Load(int3(q, 0));
        if (dQ <= 0.0)
            continue;
        float aoQ = g_AoRaw.Load(int3(hq, 0));
        float wD = exp(-abs(dQ - depthC) / depthTol);
        float wN = 1.0;
        if (hasN)
        {
            float3 nQ = g_Normal.Load(int3(q, 0)).xyz;
            float nQLen = dot(nQ, nQ);
            if (nQLen > 0.25)
                wN = pow(saturate(dot(nC, nQ * rsqrt(nQLen))), 12.0);
        }
        float wS = (dx == 0 && dy == 0) ? 1.0 : ((dx == 0 || dy == 0) ? 0.72 : 0.45);
        float w = wS * wD * wN;
        sum += aoQ * w;
        wSum += w;
        if (wD * wN > 0.20)
        {
            aoMin = min(aoMin, aoQ);
            aoMax = max(aoMax, aoQ);
        }
    }

    float ao = (wSum > 1e-4) ? (sum / wSum) : aoCenter;
    if (aoMin > aoMax)
    {
        aoMin = ao;
        aoMax = ao;
    }

    if (g_HasHistory != 0u)
    {
        float2 currUV = (float2(px) + 0.5) * g_Screen.zw;
        float2 vel = g_Motion.Load(int3(px, 0));
        float2 prevUV = currUV + vel;
        if (all(prevUV >= 0.0) && all(prevUV <= 1.0) && all(isfinite(prevUV)))
        {
            float hist = g_History.SampleLevel(smp_rtlinear, prevUV, 0);
            float pad = 0.06;
            hist = clamp(hist, max(aoMin - pad, 0.0), min(aoMax + pad, 1.0));
            float velPx = length(vel * g_Screen.xy);
            float blend = lerp(0.18, 0.45, saturate(velPx / 10.0));
            ao = lerp(hist, ao, blend);
        }
    }

    g_AoHistOut[px] = ao;

    float aoApplied = ao;
    if (g_UseMultiBounce != 0u)
    {
        float3 albedo = saturate(g_BaseColor.Load(int3(px, 0)).rgb);
        albedo *= albedo;
        float luma = dot(albedo, float3(0.2126, 0.7152, 0.0722));
        aoApplied = MultiBounceAO(ao, luma);
    }

    float4 sc = u_SceneColor[px];
    sc.a *= aoApplied;
    u_SceneColor[px] = sc;
}
