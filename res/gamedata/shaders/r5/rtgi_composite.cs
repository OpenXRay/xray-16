#include "shared/common.h"
#include "rtgi_reconstruct_common.h"

cbuffer RTGICompositeParams
{
    uint width, height, remodulate, applyFog;
};

Texture2D<float4> t_Diffuse;
Texture2D<float4> t_Specular;
Texture2D<float4> t_Emission;
Texture2D<float4> t_AlbedoMetallic;
Texture2D<float4> t_SurfaceData;

RWTexture2D<float4> u_SceneColor;

[numthreads(8, 8, 1)]
void main(uint3 dispatchID : SV_DispatchThreadID)
{
    uint2 pixel = dispatchID.xy;
    if (pixel.x >= width || pixel.y >= height)
        return;

    float3 emission = t_Emission.Load(int3(pixel, 0)).rgb;
    float3 diffuse = t_Diffuse.Load(int3(pixel, 0)).rgb;
    float3 specular = t_Specular.Load(int3(pixel, 0)).rgb;
    if (!all(isfinite(emission)))
        emission = 0.0;
    if (!all(isfinite(diffuse)))
        diffuse = 0.0;
    if (!all(isfinite(specular)))
        specular = 0.0;
    if (remodulate != 0u)
    {
        float4 albedoMetallic = t_AlbedoMetallic.Load(int3(pixel, 0));
        if (!all(isfinite(albedoMetallic)))
            albedoMetallic = 0.0;
        diffuse *= RTGIReconDiffuseFactor(albedoMetallic);
        specular *= RTGIReconSpecularFactor(albedoMetallic);
    }

    float3 color = emission + diffuse + specular;
    if (applyFog != 0u)
    {
        float4 surfaceData = t_SurfaceData.Load(int3(pixel, 0));
        if (all(isfinite(surfaceData)) && surfaceData.z > 0.5 && surfaceData.w < 0.5)
        {
            float3 sky = u_SceneColor[pixel].rgb;
            if (!all(isfinite(sky)))
                sky = 0.0;
            float fog = saturate(surfaceData.x * fog_params.w + fog_params.x);
            color = lerp(color, fog_color.rgb, fog);
            color = lerp(color, sky, saturate(fog * fog));
        }
    }
    if (!all(isfinite(color)))
        color = 0.0;
    u_SceneColor[pixel] = float4(color, 1.0);
}
