#include "rtgi_reconstruct_common.h"

cbuffer DLSSGuideParams
{
    float4x4 g_InvViewProj;
    float4 g_CameraPos;
    uint g_Width, g_Height, g_RtWidth, g_RtHeight;
    uint g_HasRtGuides, g_HasWaterHitDist, g_Pad1, g_Pad2;
};

Texture2D<float4> t_BaseColor;
Texture2D<float4> t_Normal;
Texture2D<float4> t_Material;
Texture2D<float> t_Depth;
Texture2D<float4> t_RtAlbedoMetallic;
Texture2D<float4> t_RtNormalRoughness;
Texture2D<float4> t_RtPathData;
Texture2D<float> t_WaterHitDist;

RWTexture2D<float4> u_DiffuseAlbedo;
RWTexture2D<float4> u_SpecularAlbedo;
RWTexture2D<float4> u_NormalRoughness;
RWTexture2D<float> u_Roughness;
RWTexture2D<float> u_DiffuseHitDist;
RWTexture2D<float> u_SpecularHitDist;

float3 ReconstructWorldPos(uint2 pixel, float depth)
{
    float2 uv = (float2(pixel) + 0.5) / float2(max(g_Width, 1u), max(g_Height, 1u));
    float4 clip = float4(uv * 2.0 - 1.0, depth, 1.0);
    clip.y = -clip.y;
    float4 world = mul(g_InvViewProj, clip);
    return world.xyz / max(abs(world.w), 1e-6) * (world.w >= 0.0 ? 1.0 : -1.0);
}

// Karis / NVIDIA EnvBRDFApprox2 for DLSS-RR specular albedo guide
float3 EnvBRDFApprox2(float3 F0, float alpha, float NoV)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = alpha * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    float2 AB = float2(-1.04, 1.04) * a004 + r.zw;
    return saturate(F0 * AB.x + AB.y);
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint2 pixel = dtid.xy;
    if (pixel.x >= g_Width || pixel.y >= g_Height)
        return;

    float depth = t_Depth.Load(int3(pixel, 0));
    if (depth <= 0.0)
    {
        // Sky pixel
        u_DiffuseAlbedo[pixel] = float4(1.0, 1.0, 1.0, 1.0);
        u_SpecularAlbedo[pixel] = float4(0.0, 0.0, 0.0, 1.0);
        u_NormalRoughness[pixel] = float4(0.0, 0.0, 1.0, 1.0);
        u_Roughness[pixel] = 1.0;
        u_DiffuseHitDist[pixel] = 0.0;
        u_SpecularHitDist[pixel] = 0.0;
        return;
    }

    uint2 rtPixel = uint2(
        min(max(g_RtWidth, 1u) - 1u, pixel.x * max(g_RtWidth, 1u) / max(g_Width, 1u)),
        min(max(g_RtHeight, 1u) - 1u, pixel.y * max(g_RtHeight, 1u) / max(g_Height, 1u)));

    float4 baseColor = t_BaseColor.Load(int3(pixel, 0));
    float4 gNormal = t_Normal.Load(int3(pixel, 0));
    float4 gMat = t_Material.Load(int3(pixel, 0));
    if (!all(isfinite(baseColor))) baseColor = 0.0;
    if (!all(isfinite(gNormal))) gNormal = float4(0.0, 1.0, 0.0, 0.5);
    if (!all(isfinite(gMat))) gMat = float4(0.5, 0.0, 0.0, 0.0);

    float3 albedo = saturate(baseColor.rgb * baseColor.rgb);
    float roughness = clamp(abs(gNormal.w), 0.04, 1.0);
    float metallic = saturate(baseColor.a);
    float3 N = dot(gNormal.xyz, gNormal.xyz) >= 0.01 ? normalize(gNormal.xyz) : float3(0.0, 1.0, 0.0);

    float diffHit = 0.0;
    float specHit = 0.0;
    if (g_HasRtGuides != 0u)
    {
        float4 rtAlb = t_RtAlbedoMetallic.Load(int3(rtPixel, 0));
        float4 rtNR = t_RtNormalRoughness.Load(int3(rtPixel, 0));
        float4 rtPath = t_RtPathData.Load(int3(rtPixel, 0));
        if (all(isfinite(rtAlb)) && dot(rtAlb.rgb, rtAlb.rgb) > 0.0)
        {
            albedo = saturate(rtAlb.rgb);
            metallic = saturate(rtAlb.a);
        }
        if (all(isfinite(rtNR)))
        {
            if (dot(rtNR.xyz, rtNR.xyz) >= 0.25)
                N = normalize(rtNR.xyz);
            roughness = clamp(abs(rtNR.w), 0.04, 1.0);
        }
        if (all(isfinite(rtPath)))
        {
            diffHit = max(rtPath.x, 0.0);
            specHit = max(rtPath.y, 0.0);
        }
    }

    float waterHit = 0.0;
    if (g_HasWaterHitDist != 0u)
    {
        float wh = t_WaterHitDist.Load(int3(pixel, 0));
        if (isfinite(wh) && wh > 0.0)
            waterHit = wh;
    }

    float3 worldPos = ReconstructWorldPos(pixel, depth);
    float3 V = normalize(g_CameraPos.xyz - worldPos);
    float NoV = saturate(dot(N, V));
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 diffAlbedo = albedo * (1.0 - metallic);
    float3 specAlbedo = EnvBRDFApprox2(F0, roughness * roughness, NoV);

    if (waterHit > 0.0)
    {
        // Water pixel with RT reflections: supply crisp surface normal, Fresnel F0=0.02, and reflection hit distance
        // so DLSS Ray Reconstruction denoises ripples and reflections cleanly without smearing underwater terrain.
        float3 Nw = dot(gNormal.xyz, gNormal.xyz) >= 0.01 ? normalize(gNormal.xyz) : float3(0.0, 1.0, 0.0);
        float wRough = clamp(abs(gNormal.w), 0.015, 0.25);
        float wNoV = saturate(dot(Nw, V));
        N = Nw;
        roughness = wRough;
        diffAlbedo = float3(0.0, 0.0, 0.0);
        specAlbedo = EnvBRDFApprox2(float3(0.02, 0.02, 0.02), wRough * wRough, wNoV);
        diffHit = 0.0;
        specHit = waterHit;
    }

    u_DiffuseAlbedo[pixel] = float4(diffAlbedo, 1.0);
    u_SpecularAlbedo[pixel] = float4(specAlbedo, 1.0);
    u_NormalRoughness[pixel] = float4(N, roughness);
    u_Roughness[pixel] = roughness;
    u_DiffuseHitDist[pixel] = diffHit;
    u_SpecularHitDist[pixel] = specHit;
}
