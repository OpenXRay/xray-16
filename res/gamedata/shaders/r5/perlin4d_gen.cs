#include "noise4d.h"

cbuffer Perlin4DGenParams
{
    float g_time;
    float g_tileScale;
    uint  g_textureSize;
    float g_pad0;
};

RWTexture3D<float4> g_output;

[numthreads(4, 4, 4)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid >= g_textureSize))
        return;

    float3 uvw = float3(dtid) / float(g_textureSize);
    float4 p = float4(uvw * g_tileScale, g_time);

    float3 d = fbm4D3Tileable(p, max(uint(g_tileScale), 1u));

    g_output[dtid] = float4(d * 0.5 + 0.5, 1.0);
}
