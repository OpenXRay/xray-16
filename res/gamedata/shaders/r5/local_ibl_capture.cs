#define SM_6_0
#include "common.h"

cbuffer LocalIblParams : register(b3)
{
    float4 g_ProbePos;
    uint g_Face;
    uint g_Size;
    uint g_Pad0;
    uint g_Pad1;
};

TextureCube<float4> g_Sky : register(t0);
RWTexture2DArray<float4> g_Capture : register(u0);

float3 FaceDir(uint face, float2 uv)
{
    float2 p = uv * 2.0 - 1.0;
    if (face == 0) return normalize(float3(1, -p.y, -p.x));
    if (face == 1) return normalize(float3(-1, -p.y, p.x));
    if (face == 2) return normalize(float3(p.x, 1, p.y));
    if (face == 3) return normalize(float3(p.x, -1, -p.y));
    if (face == 4) return normalize(float3(p.x, -p.y, 1));
    return normalize(float3(-p.x, -p.y, -1));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_Size || id.y >= g_Size)
        return;
    float2 uv = (float2(id.xy) + 0.5) / float(g_Size);
    float3 dir = FaceDir(g_Face, uv);
    float3 sky = g_Sky.SampleLevel(smp_rtlinear, dir, 0).rgb;
    g_Capture[uint3(id.xy, g_Face)] = float4(sky, 1);
}
