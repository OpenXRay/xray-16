#include "common.h"
#include "visbuffer_common.h"

cbuffer MotionVectorParams {
    float4x4 g_InvViewProj;
    float4x4 g_PrevViewProj;
    float2 g_ScreenSize;
    float2 g_InvScreenSize;
    uint g_HasVis;
    uint g_MotionValid;
    uint2 g_MotionPad;
};

Texture2D<float> t_Depth;
Texture2D<uint> t_VisID;
Texture2D<float> t_VisDepth;
RWTexture2D<float2> u_MotionVectors;

float3 ReconstructWorldPos(uint2 pixel, float depth)
{
    float2 uv = (float2(pixel) + 0.5) * g_InvScreenSize;
    float4 clip = float4(uv * 2.0 - 1.0, depth, 1.0);
    clip.y = -clip.y;
    float4 world = mul(g_InvViewProj, clip);
    return world.xyz / world.w;
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint2 pixel = dtid.xy;
    if (pixel.x >= (uint)g_ScreenSize.x || pixel.y >= (uint)g_ScreenSize.y)
        return;

    float depth = t_Depth.Load(int3(pixel, 0));

    if (g_MotionValid == 0u) {
        u_MotionVectors[pixel] = float2(0, 0);
        return;
    }

    // Sky (reversed-Z far plane) still reprojects with camera rotation so temporal upscaling does not smear it.
    if (depth > 0.0 && g_HasVis != 0u && VisIDValid(t_VisID.Load(int3(pixel, 0))) && asuint(t_VisDepth.Load(int3(pixel, 0))) == asuint(depth))
        return;

    float3 worldPos = ReconstructWorldPos(pixel, depth);

    if (!all(isfinite(worldPos))) {
        u_MotionVectors[pixel] = float2(0, 0);
        return;
    }
    float4 prevClip = mul(g_PrevViewProj, float4(worldPos, 1.0));
    if (!(prevClip.w > 0.0)) {
        u_MotionVectors[pixel] = float2(0, 0);
        return;
    }
    float2 prevNDC = prevClip.xy / prevClip.w;
    prevNDC.y = -prevNDC.y;
    float2 prevUV = prevNDC * 0.5 + 0.5;

    float2 currUV = (float2(pixel) + 0.5) * g_InvScreenSize;

    u_MotionVectors[pixel] = prevUV - currUV;
}
