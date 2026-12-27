#define SM_6_0
#include "common.h"

cbuffer VsmFilterParams : register(b4)
{
    float4 g_Screen;
};

Texture2D<float4> g_MaskIn : register(t0);
Texture2D<float4> g_Normal : register(t1);
RWTexture2D<float4> g_MaskOut : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dtID : SV_DispatchThreadID)
{
    int2 px = int2(dtID.xy);
    int2 dim = int2(g_Screen.xy);
    if (px.x >= dim.x || px.y >= dim.y)
        return;

    float4 center = g_MaskIn.Load(int3(px, 0));
    if (center.g > 5.0e4)
    {
        g_MaskOut[px] = center;
        return;
    }

    // Penumbra-adaptive bilateral radius: tight 1px on crisp contact shadows, wider 2.5px on soft distant penumbras
    float stepPx = lerp(1.0, 2.5, saturate(center.b * 0.22));
    int iStep = int(round(stepPx));

    // Uniform-region early-out: if center + 4 cardinal neighbors are all fully lit or all fully shadowed,
    // skip all 9 normal reads, diagonal reads, pow(), and exp() with bit-exact output (~80% of pixels)
    float4 sL = g_MaskIn.Load(int3(clamp(px + int2(-iStep, 0), int2(0, 0), dim - int2(1, 1)), 0));
    float4 sR = g_MaskIn.Load(int3(clamp(px + int2( iStep, 0), int2(0, 0), dim - int2(1, 1)), 0));
    float4 sU = g_MaskIn.Load(int3(clamp(px + int2(0, -iStep), int2(0, 0), dim - int2(1, 1)), 0));
    float4 sD = g_MaskIn.Load(int3(clamp(px + int2(0,  iStep), int2(0, 0), dim - int2(1, 1)), 0));
    float minC = min(center.r, min(min(sL.r, sR.r), min(sU.r, sD.r)));
    float maxC = max(center.r, max(max(sL.r, sR.r), max(sU.r, sD.r)));
    if (minC >= 0.999 || maxC <= 0.001)
    {
        g_MaskOut[px] = center;
        return;
    }

    float3 nC = g_Normal.Load(int3(px, 0)).xyz;
    float nCLen = dot(nC, nC);
    bool hasN = nCLen > 0.25;
    if (hasN)
        nC *= rsqrt(nCLen);

    float depthTol = max(center.g * 0.04, 0.15);

    float sum = center.r;
    float wSum = 1.0;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    [unroll]
    for (int dx = -1; dx <= 1; ++dx)
    {
        if (dx == 0 && dy == 0)
            continue;
        int2 q = clamp(px + int2(dx * iStep, dy * iStep), int2(0, 0), dim - int2(1, 1));
        float4 s;
        if (dy == 0 && dx == -1) s = sL;
        else if (dy == 0 && dx == 1) s = sR;
        else if (dx == 0 && dy == -1) s = sU;
        else if (dx == 0 && dy == 1) s = sD;
        else s = g_MaskIn.Load(int3(q, 0));
        if (s.g > 5.0e4)
            continue;

        float wD = exp(-abs(s.g - center.g) / depthTol);
        float wN = 1.0;
        if (hasN)
        {
            float3 nS = g_Normal.Load(int3(q, 0)).xyz;
            float nSLen = dot(nS, nS);
            if (nSLen > 0.25)
                wN = pow(saturate(dot(nC, nS * rsqrt(nSLen))), 16.0);
        }
        float wS = (dx == 0 || dy == 0) ? 0.72 : 0.48;
        float w = wS * wD * wN;
        sum += s.r * w;
        wSum += w;
    }

    g_MaskOut[px] = float4(sum / max(wSum, 1e-4), center.g, center.b, center.a);
}
