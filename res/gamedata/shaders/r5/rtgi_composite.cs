#include "rtgi_reconstruct_common.h"

cbuffer RTGICompositeParams
{
    uint width, height, remodulate, scale;
    uint radiance, additiveMode, pad1, pad2;
};

Texture2D<float4> t_Diffuse;
Texture2D<float4> t_Specular;
Texture2D<float4> t_Emission;
Texture2D<float4> t_AlbedoMetallic;
Texture2D<float> t_Depth;
Texture2D<float4> t_Normal;
Texture2D<float4> t_BaseColor;
Texture2D<float4> t_RTNormalRoughness;
Texture2D<float4> t_RTSurfaceData;

RWTexture2D<float4> u_SceneColor;

[numthreads(8, 8, 1)]
void main(uint3 dispatchID : SV_DispatchThreadID)
{
    uint2 pixel = dispatchID.xy;
    if (pixel.x >= width || pixel.y >= height)
        return;

    if (radiance != 0u && scale <= 1u)
    {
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
        if (!all(isfinite(color)))
            color = 0.0;
        u_SceneColor[pixel] = float4(color, 1.0);
        return;
    }

    if (scale <= 1u)
    {
        float3 baseCol = additiveMode != 0u ? u_SceneColor[pixel].rgb : t_Emission.Load(int3(pixel, 0)).rgb;
        float3 diffuse = t_Diffuse.Load(int3(pixel, 0)).rgb;
        float3 specular = t_Specular.Load(int3(pixel, 0)).rgb;
        if (!all(isfinite(baseCol)))
            baseCol = 0.0;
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

        float3 color = baseCol + diffuse + specular;
        if (!all(isfinite(color)))
            color = 0.0;
        u_SceneColor[pixel] = float4(color, 1.0);
        return;
    }

    float3 emission = u_SceneColor[pixel].rgb;
    if (!all(isfinite(emission)))
        emission = 0.0;

    float depth = t_Depth.Load(int3(pixel, 0));
    float4 normalData = t_Normal.Load(int3(pixel, 0));
    if (!isfinite(depth) || depth <= 0.0 || !all(isfinite(normalData.xyz)) || dot(normalData.xyz, normalData.xyz) < 0.25)
    {
        u_SceneColor[pixel] = float4(emission, 1.0);
        return;
    }

    float3 fullN = normalize(normalData.xyz);
    float4 baseColorData = t_BaseColor.Load(int3(pixel, 0));
    baseColorData.rgb *= baseColorData.rgb;
    float4 albedoMetallic = float4(saturate(baseColorData.rgb), baseColorData.a);
    if (!all(isfinite(albedoMetallic)))
        albedoMetallic = 0.0;

    uint rtW, rtH;
    t_Diffuse.GetDimensions(rtW, rtH);
    int2 rtMax = int2(int(max(rtW, 1u)) - 1, int(max(rtH, 1u)) - 1);

    float2 rtPos = (float2(pixel) + 0.5) / float(scale) - 0.5;
    int2 base = int2(floor(rtPos));
    float2 fracPos = rtPos - float2(base);

    float3 diffSum = 0.0;
    float3 specSum = 0.0;
    float weightSum = 0.0;
    float3 diffBilin = 0.0;
    float3 specBilin = 0.0;
    float bilinSum = 0.0;
    float depthTol = max(depth * 0.05, 1e-4);

    for (int oy = 0; oy <= 1; ++oy)
    {
        float wy = oy == 0 ? (1.0 - fracPos.y) : fracPos.y;
        for (int ox = 0; ox <= 1; ++ox)
        {
            float wx = ox == 0 ? (1.0 - fracPos.x) : fracPos.x;
            float bw = wx * wy;
            int2 tap = clamp(base + int2(ox, oy), int2(0, 0), rtMax);

            float3 d = t_Diffuse.Load(int3(tap, 0)).rgb;
            float3 s = radiance != 0u ? 0.0 : t_Specular.Load(int3(tap, 0)).rgb;
            if (!all(isfinite(d))) d = 0.0;
            if (!all(isfinite(s))) s = 0.0;
            diffBilin += d * bw;
            specBilin += s * bw;
            bilinSum += bw;

            float4 tapNR = t_RTNormalRoughness.Load(int3(tap, 0));
            float4 tapSurf = t_RTSurfaceData.Load(int3(tap, 0));
            float tapDepth = tapSurf.y;
            if (!isfinite(tapDepth) || tapDepth <= 0.0 || !all(isfinite(tapNR.xyz)) || dot(tapNR.xyz, tapNR.xyz) < 0.25)
                continue;

            float wn = pow(saturate(dot(fullN, normalize(tapNR.xyz))), 16.0);
            float wd = exp(-abs(depth - tapDepth) / depthTol);
            float w = bw * wn * wd;
            diffSum += d * w;
            specSum += s * w;
            weightSum += w;
        }
    }

    float3 diffuse = weightSum > 1e-5 ? (diffSum / weightSum) : (bilinSum > 0.0 ? diffBilin / bilinSum : 0.0);
    float3 specular = weightSum > 1e-5 ? (specSum / weightSum) : (bilinSum > 0.0 ? specBilin / bilinSum : 0.0);

    if (radiance != 0u)
    {
        float3 color = emission + diffuse;
        if (!all(isfinite(color)))
            color = 0.0;
        u_SceneColor[pixel] = float4(color, 1.0);
        return;
    }

    if (remodulate != 0u)
    {
        diffuse *= RTGIReconDiffuseFactor(albedoMetallic);
        specular *= RTGIReconSpecularFactor(albedoMetallic);
    }

    float3 color = emission + diffuse + specular;
    if (!all(isfinite(color)))
        color = 0.0;
    u_SceneColor[pixel] = float4(color, 1.0);
}
