#include "rtgi_reconstruct_common.h"

cbuffer MetalFXGuideParams
{
    uint g_Width, g_Height, g_RtWidth, g_RtHeight;
    uint g_FullWidth, g_FullHeight, g_Pad0, g_Pad1;
};

Texture2D<float4> t_BaseColor;
Texture2D<float4> t_Normal;
Texture2D<float4> t_AlbedoMetallic;
Texture2D<float4> t_NormalRoughness;
Texture2D<float> t_Depth;
Texture2D<float2> t_Motion;

RWTexture2D<float4> u_DiffuseAlbedo;
RWTexture2D<float4> u_SpecularAlbedo;
RWTexture2D<float4> u_Normal;
RWTexture2D<float> u_Roughness;
RWTexture2D<float> u_Depth;
RWTexture2D<float2> u_Motion;

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint2 pixel = dtid.xy;
    if (pixel.x >= g_Width || pixel.y >= g_Height)
        return;

    uint2 fullPixel = uint2(
        min(g_FullWidth - 1u, (pixel.x * g_FullWidth + g_Width / 2u) / max(g_Width, 1u)),
        min(g_FullHeight - 1u, (pixel.y * g_FullHeight + g_Height / 2u) / max(g_Height, 1u)));
    uint2 rtPixel = uint2(
        min(g_RtWidth - 1u, pixel.x * g_RtWidth / max(g_Width, 1u)),
        min(g_RtHeight - 1u, pixel.y * g_RtHeight / max(g_Height, 1u)));

    float4 baseColor = t_BaseColor.Load(int3(fullPixel, 0));
    baseColor.rgb *= baseColor.rgb;
    float4 albedoMetallic = t_AlbedoMetallic.Load(int3(rtPixel, 0));
    float4 normalRoughness = t_NormalRoughness.Load(int3(rtPixel, 0));
    float4 gbufferNormal = t_Normal.Load(int3(fullPixel, 0));

    if (!all(isfinite(baseColor)))
        baseColor = 0.0;
    if (!all(isfinite(albedoMetallic)))
        albedoMetallic = float4(saturate(baseColor.rgb), saturate(baseColor.a));
    if (!all(isfinite(normalRoughness)))
        normalRoughness = float4(gbufferNormal.xyz, 0.5);
    if (!all(isfinite(gbufferNormal)))
        gbufferNormal = float4(0.0, 0.0, 1.0, 0.0);

    float3 N = dot(gbufferNormal.xyz, gbufferNormal.xyz) >= 0.25 ? normalize(gbufferNormal.xyz)
        : (dot(normalRoughness.xyz, normalRoughness.xyz) >= 0.25 ? normalize(normalRoughness.xyz) : float3(0.0, 0.0, 1.0));

    u_DiffuseAlbedo[pixel] = float4(RTGIReconDiffuseFactor(albedoMetallic), 1.0);
    u_SpecularAlbedo[pixel] = float4(RTGIReconSpecularFactor(albedoMetallic), 1.0);
    u_Normal[pixel] = float4(N, 0.0);
    u_Roughness[pixel] = saturate(normalRoughness.w);
    u_Depth[pixel] = t_Depth.Load(int3(fullPixel, 0));
    float2 motion = t_Motion.Load(int3(fullPixel, 0));
    u_Motion[pixel] = all(isfinite(motion)) ? motion : 0.0;
}
