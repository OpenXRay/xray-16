#include "rtgi_reconstruct_common.h"

cbuffer RTGIFilterParams
{
    uint g_Width, g_Height, g_StepSize, g_Iteration;
    float g_PhiColor, g_PhiNormal, g_FilterPad0, g_FilterPad1;
};

Texture2D<float4> t_Diffuse;
Texture2D<float4> t_Specular;
Texture2D<float4> t_NormalRoughness;
Texture2D<float> t_DepthGuide;

RWTexture2D<float4> u_Diffuse;
RWTexture2D<float4> u_Specular;

static const float RTGI_ATROUS_KERNEL[2] = { 0.5, 0.25 };

bool RTGIAtrousInside(int2 pixel)
{
    return pixel.x >= 0 && pixel.y >= 0 && pixel.x < int(g_Width) && pixel.y < int(g_Height);
}

float RTGIAtrousGuide(int2 pixel)
{
    return RTGIAtrousInside(pixel) ? t_DepthGuide.Load(int3(pixel, 0)) : 0.0;
}

float2 RTGIAtrousVarianceCenter(int2 pixel, float2 centerVariance)
{
    float2 sum = centerVariance * 0.5;
    float sumWeight = 0.5;
    static const int2 kCross[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int2 tap = pixel + kCross[i];
        if (!RTGIAtrousInside(tap))
            continue;
        sum += 0.125 * float2(t_Diffuse.Load(int3(tap, 0)).a, t_Specular.Load(int3(tap, 0)).a);
        sumWeight += 0.125;
    }
    return sum / sumWeight;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchID : SV_DispatchThreadID)
{
    int2 pixel = int2(dispatchID.xy);
    if (!RTGIAtrousInside(pixel))
        return;

    float4 diffuse = t_Diffuse.Load(int3(pixel, 0));
    float4 specular = t_Specular.Load(int3(pixel, 0));
    float guide = t_DepthGuide.Load(int3(pixel, 0));
    if (guide == 0.0)
    {
        u_Diffuse[pixel] = diffuse;
        u_Specular[pixel] = specular;
        return;
    }

    float4 normalRoughness = t_NormalRoughness.Load(int3(pixel, 0));
    float3 N = normalize(normalRoughness.xyz);
    float roughness = normalRoughness.w;
    float depth = abs(guide);
    int step = int(max(g_StepSize, 1u));
    float2 varianceCenter = RTGIAtrousVarianceCenter(pixel, float2(diffuse.a, specular.a));
    float2 phiLum = g_PhiColor * sqrt(max(varianceCenter, 0.0) + 1e-10);
    float gradient = RTGIReconDepthGradient(guide, RTGIAtrousGuide(pixel + int2(-1, 0)), RTGIAtrousGuide(pixel + int2(1, 0)),
        RTGIAtrousGuide(pixel + int2(0, -1)), RTGIAtrousGuide(pixel + int2(0, 1)));
    float phiDepth = max(gradient, 1e-8) * float(step);
    float diffuseLum = RTGIReconSignalLuminance(diffuse.rgb);
    float specularLum = RTGIReconSignalLuminance(specular.rgb);

    float centerWeight = RTGI_ATROUS_KERNEL[0] * RTGI_ATROUS_KERNEL[0];
    float3 sumDiffuse = diffuse.rgb * centerWeight;
    float3 sumSpecular = specular.rgb * centerWeight;
    float sumDiffuseVariance = diffuse.a * centerWeight * centerWeight;
    float sumSpecularVariance = specular.a * centerWeight * centerWeight;
    float sumWeightDiffuse = centerWeight;
    float sumWeightSpecular = centerWeight;
    [unroll]
    for (int yy = -1; yy <= 1; ++yy)
    {
        [unroll]
        for (int xx = -1; xx <= 1; ++xx)
        {
            if (xx == 0 && yy == 0)
                continue;
            int2 tap = pixel + int2(xx, yy) * step;
            if (!RTGIAtrousInside(tap))
                continue;
            float tapGuide = t_DepthGuide.Load(int3(tap, 0));
            if (!RTGIReconGuideCompatible(guide, tapGuide))
                continue;
            float4 tapDiffuse = t_Diffuse.Load(int3(tap, 0));
            float4 tapSpecular = t_Specular.Load(int3(tap, 0));
            float4 tapNormalRoughness = t_NormalRoughness.Load(int3(tap, 0));
            if (!all(isfinite(tapDiffuse)) || !all(isfinite(tapSpecular)) || !all(isfinite(tapNormalRoughness)) ||
                dot(tapNormalRoughness.xyz, tapNormalRoughness.xyz) < 0.25)
                continue;
            float kernel = RTGI_ATROUS_KERNEL[abs(xx)] * RTGI_ATROUS_KERNEL[abs(yy)];
            float weightNormal = RTGIReconNormalWeight(dot(N, normalize(tapNormalRoughness.xyz)), g_PhiNormal);
            float weightDepth = abs(depth - abs(tapGuide)) / (phiDepth * length(float2(xx, yy)) + RTGI_RECON_WEIGHT_EPSILON);
            float weightDiffuse = exp(-weightDepth - abs(diffuseLum - RTGIReconSignalLuminance(tapDiffuse.rgb)) /
                (phiLum.x + RTGI_RECON_WEIGHT_EPSILON)) * weightNormal * kernel;
            float weightSpecular = exp(-weightDepth - abs(specularLum - RTGIReconSignalLuminance(tapSpecular.rgb)) /
                (phiLum.y + RTGI_RECON_WEIGHT_EPSILON)) * weightNormal * kernel *
                exp(-abs(roughness - tapNormalRoughness.w) * RTGI_RECON_ROUGHNESS_SCALE);
            sumDiffuse += tapDiffuse.rgb * weightDiffuse;
            sumDiffuseVariance += tapDiffuse.a * weightDiffuse * weightDiffuse;
            sumWeightDiffuse += weightDiffuse;
            sumSpecular += tapSpecular.rgb * weightSpecular;
            sumSpecularVariance += tapSpecular.a * weightSpecular * weightSpecular;
            sumWeightSpecular += weightSpecular;
        }
    }

    float4 outDiffuse = diffuse;
    float4 outSpecular = specular;
    if (sumWeightDiffuse > RTGI_RECON_WEIGHT_EPSILON)
        outDiffuse = float4(sumDiffuse / sumWeightDiffuse, sumDiffuseVariance / (sumWeightDiffuse * sumWeightDiffuse));
    if (sumWeightSpecular > RTGI_RECON_WEIGHT_EPSILON)
        outSpecular = float4(sumSpecular / sumWeightSpecular, sumSpecularVariance / (sumWeightSpecular * sumWeightSpecular));
    if (!all(isfinite(outDiffuse)))
        outDiffuse = diffuse;
    if (!all(isfinite(outSpecular)))
        outSpecular = specular;
    u_Diffuse[pixel] = outDiffuse;
    u_Specular[pixel] = outSpecular;
}
