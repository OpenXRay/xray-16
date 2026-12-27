#define SM_6_0
#include "shared/shading_class.h"

cbuffer PostDofMblurParams : register(b0)
{
    float4 g_Screen;      // outW, outH, 1/outW, 1/outH
    float4 g_DofParams;   // near, focus, far, kernelPx
    float4 g_Extra;       // dofSky, mblurStrength, hasMotion, dofEnabled
    float4x4 g_InvViewProj;
    float4 g_EyePos;
    float4 g_CamDir;
};

Texture2D<float4> g_Scene : register(t0);
Texture2D<float> g_Depth : register(t1);
Texture2D<float4> g_Material : register(t2);
Texture2D<float2> g_Motion : register(t3);
SamplerState smp_rtlinear : register(s0);
RWTexture2D<float4> g_Output : register(u0);

float ViewDepthAtUV(float2 uv, int2 depthDim, out bool isHud)
{
    int2 dPx = clamp(int2(uv * float2(depthDim)), int2(0, 0), depthDim - int2(1, 1));
    float d = g_Depth.Load(int3(dPx, 0));
    if (d <= 0.0)
    {
        isHud = false;
        return max(g_Extra.x, 30.0);
    }
    isHud = GBufferIsHud(g_Material.Load(int3(dPx, 0)));
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    float4 wp = mul(g_InvViewProj, clip);
    float3 worldPos = wp.xyz / max(wp.w, 1e-6);
    return max(dot(worldPos - g_EyePos.xyz, g_CamDir.xyz), 0.1);
}

float ComputeCoC(float viewZ, bool isHud)
{
    if (g_Extra.w < 0.5 || g_DofParams.w <= 0.05)
        return 0.0;
    // HUD weapon stays sharp unless an explicit near-focus reload/dialog blur is active
    if (isHud && g_DofParams.x < 0.25)
        return 0.0;

    float nearPlane = g_DofParams.x;
    float focusPlane = g_DofParams.y;
    float farPlane = g_DofParams.z;

    float coc = 0.0;
    if (viewZ < focusPlane && nearPlane > 0.0)
        coc = saturate((focusPlane - viewZ) / max(focusPlane - nearPlane, 0.1));
    else if (viewZ > focusPlane)
        coc = saturate((viewZ - focusPlane) / max(farPlane - focusPlane, 0.25));
    return coc * g_DofParams.w;
}

float3 SanitizeColor(float3 c)
{
    return all(isfinite(c)) ? max(c, 0.0) : float3(0.0, 0.0, 0.0);
}

[numthreads(8, 8, 1)]
void main(uint3 dtID : SV_DispatchThreadID)
{
    int2 px = int2(dtID.xy);
    int2 dim = int2(g_Screen.xy);
    if (px.x >= dim.x || px.y >= dim.y)
        return;

    float2 uv = (float2(px) + 0.5) * g_Screen.zw;
    float4 centerRaw = g_Scene.Load(int3(px, 0));
    float3 color = SanitizeColor(centerRaw.rgb);

    uint depthW, depthH;
    g_Depth.GetDimensions(depthW, depthH);
    int2 depthDim = int2(depthW, depthH);

    bool centerHud = false;
    float centerZ = ViewDepthAtUV(uv, depthDim, centerHud);
    float coc = ComputeCoC(centerZ, centerHud);

    // 1. Depth of Field (12-tap Vogel disk bokeh with depth-aware foreground bleeding guard)
    if (coc > 0.35)
    {
        float radius = min(coc, 12.0);
        float3 sum = color;
        float wSum = 1.0;
        const uint kTaps = 12u;
        float ign = frac(52.9829189 * frac(dot(float2(px), float2(0.06711056, 0.00583715))));
        float baseAngle = ign * 6.2831853;

        [unroll]
        for (uint i = 0u; i < kTaps; ++i)
        {
            float r = sqrt((float(i) + 0.5) / float(kTaps)) * radius;
            float a = float(i) * 2.39996323 + baseAngle;
            float2 sUV = clamp(uv + float2(cos(a), sin(a)) * r * g_Screen.zw, 0.5 * g_Screen.zw, 1.0 - 0.5 * g_Screen.zw);

            bool sHud = false;
            float sZ = ViewDepthAtUV(sUV, depthDim, sHud);
            float sCoc = ComputeCoC(sZ, sHud);

            // Prevent sharp foreground objects from bleeding into blurred background
            float w = (sZ < centerZ - 0.35) ? saturate(sCoc / max(radius, 0.5)) : 1.0;
            if (sHud != centerHud)
                w *= 0.15;

            float3 sCol = SanitizeColor(g_Scene.SampleLevel(smp_rtlinear, sUV, 0).rgb);
            sum += sCol * w;
            wSum += w;
        }
        color = sum / max(wSum, 1e-4);
    }

    // 2. Camera / Object Motion Blur (r2_mblur) along per-pixel velocity vectors (HUD excluded)
    if (g_Extra.y > 0.001 && g_Extra.z > 0.5 && !centerHud)
    {
        uint mvW, mvH;
        g_Motion.GetDimensions(mvW, mvH);
        int2 mvPx = clamp(int2(uv * float2(mvW, mvH)), int2(0, 0), int2(mvW, mvH) - int2(1, 1));
        float2 vel = g_Motion.Load(int3(mvPx, 0));
        if (all(isfinite(vel)))
        {
            float2 blurUV = vel * (g_Extra.y * 0.45);
            float blurPx = length(blurUV * g_Screen.xy);
            if (blurPx > 0.75)
            {
                float clampScale = (blurPx > 22.0) ? (22.0 / blurPx) : 1.0;
                blurUV *= clampScale;

                float3 sum = color;
                float wSum = 1.0;
                const int kHalf = 3;
                [unroll]
                for (int i = -kHalf; i <= kHalf; ++i)
                {
                    if (i == 0)
                        continue;
                    float t = float(i) / float(kHalf);
                    float2 sUV = clamp(uv + blurUV * t, 0.5 * g_Screen.zw, 1.0 - 0.5 * g_Screen.zw);
                    bool sHud = false;
                    ViewDepthAtUV(sUV, depthDim, sHud);
                    if (sHud)
                        continue;
                    float3 sCol = SanitizeColor(g_Scene.SampleLevel(smp_rtlinear, sUV, 0).rgb);
                    sum += sCol;
                    wSum += 1.0;
                }
                color = sum / max(wSum, 1.0);
            }
        }
    }

    g_Output[px] = float4(color, centerRaw.a);
}
