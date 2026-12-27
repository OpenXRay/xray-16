#define SM_6_0
#include "common.h"
#include "shared/volumetric.h"

Texture3D<float4> g_Resolved : register(t0);
RWTexture3D<float4> g_Accum : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= g_VolGridX || id.y >= g_VolGridY)
        return;

    float3 scattering = 0.0;
    float transmittance = 1.0;
    for (uint z = 0; z < g_VolGridZ; ++z)
    {
        uint3 cell = uint3(id.xy, z);
        float4 media = g_Resolved[cell];
        float z0 = VolSliceDepth(float(z));
        float z1 = VolSliceDepth(float(z + 1u));
        float halfStep = max((z1 - z0) * 0.5, 1e-4);
        float extinction = max(media.a, 0.0);

        // First half-step: integrate up to slice center so texel center Z matches exact accumulated integral
        float halfT = exp(-extinction * halfStep);
        float3 halfInt = extinction > 1e-4 ? media.rgb * (1.0 - halfT) / extinction : media.rgb * halfStep;
        scattering += transmittance * halfInt;
        transmittance *= halfT;
        g_Accum[cell] = float4(scattering, transmittance);

        // Second half-step: advance to far face of slice for the next cell
        scattering += transmittance * halfInt;
        transmittance *= halfT;
    }
}
