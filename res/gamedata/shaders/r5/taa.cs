#define SM_6_0
#include "common.h"
#include "shared/shading_class.h"

cbuffer TaaParams : register(b4)
{
    float4 g_Screen;      // width, height, 1/width, 1/height
    float g_JitterX;
    float g_JitterY;
    uint g_HistoryValid;
    uint g_HasMaterial;
};

Texture2D<float4> g_Color : register(t0);
Texture2D<float4> g_History : register(t1);
Texture2D<float2> g_Motion : register(t2);
Texture2D<float> g_Depth : register(t3);
Texture2D<float4> g_Material : register(t5);
RWTexture2D<float4> g_Output : register(u0);

float3 SanitizeHdr(float3 c)
{
    return all(isfinite(c)) ? clamp(c, 0.0, 64.0) : float3(0.0, 0.0, 0.0);
}

float TaaLuma(float3 c)
{
    return dot(max(c, 0.0), float3(0.2126, 0.7152, 0.0722));
}

float TaaPeak(float3 c)
{
    return max(c.r, max(c.g, c.b));
}

// Max-channel Karis/Reinhard tonemap guarantees every channel stays strictly in [0, 1)
float3 TaaTonemap(float3 c)
{
    float3 s = SanitizeHdr(c);
    return s / (1.0 + TaaPeak(s));
}

float3 TaaUntonemap(float3 c)
{
    float3 s = max(c, 0.0);
    float peak = min(TaaPeak(s), 0.992);
    return s / max(1.0 - peak, 0.008);
}

float3 RgbToYCoCg(float3 c)
{
    return float3(
        0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
        0.5 * c.r - 0.5 * c.b,
        -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 YCoCgToRgb(float3 ycc)
{
    float tmp = ycc.x - ycc.z;
    return float3(tmp + ycc.y, ycc.x + ycc.z, tmp - ycc.y);
}

// Ray-AABB clip from the true midpoint of [aabbMin, aabbMax] with strict containment
float3 ClipAabb(float3 aabbMin, float3 aabbMax, float3 history)
{
    float3 boxCenter = 0.5 * (aabbMin + aabbMax);
    float3 boxExt = max(0.5 * (aabbMax - aabbMin), float3(1e-5, 1e-5, 1e-5));
    float3 dir = history - boxCenter;
    float3 unit = abs(dir / boxExt);
    float maxComp = max(unit.x, max(unit.y, unit.z));
    float3 clipped = (maxComp > 1.0) ? (boxCenter + dir / maxComp) : history;
    return clamp(clipped, aabbMin, aabbMax);
}

// 5-tap Catmull-Rom bicubic filter preserves crisp texture detail without blurring history
float3 SampleHistoryCatmullRom(float2 uv)
{
    float2 texSize = g_Screen.xy;
    float2 invSize = g_Screen.zw;
    float2 samplePos = uv * texSize;
    float2 texPos1 = floor(samplePos - 0.5) + 0.5;
    float2 f = samplePos - texPos1;

    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    float2 w3 = f * f * (-0.5 + 0.5 * f);

    float2 w12 = w1 + w2;
    float2 offset12 = w2 / max(w12, float2(1e-5, 1e-5));

    float2 tc0 = clamp((texPos1 - 1.0) * invSize, 0.5 * invSize, 1.0 - 0.5 * invSize);
    float2 tc3 = clamp((texPos1 + 2.0) * invSize, 0.5 * invSize, 1.0 - 0.5 * invSize);
    float2 tc12 = clamp((texPos1 + offset12) * invSize, 0.5 * invSize, 1.0 - 0.5 * invSize);

    float3 result = 0.0;
    result += SanitizeHdr(g_History.SampleLevel(smp_rtlinear, float2(tc12.x, tc0.y), 0).rgb) * (w12.x * w0.y);
    result += SanitizeHdr(g_History.SampleLevel(smp_rtlinear, float2(tc0.x, tc12.y), 0).rgb) * (w0.x * w12.y);
    result += SanitizeHdr(g_History.SampleLevel(smp_rtlinear, float2(tc12.x, tc12.y), 0).rgb) * (w12.x * w12.y);
    result += SanitizeHdr(g_History.SampleLevel(smp_rtlinear, float2(tc3.x, tc12.y), 0).rgb) * (w3.x * w12.y);
    result += SanitizeHdr(g_History.SampleLevel(smp_rtlinear, float2(tc12.x, tc3.y), 0).rgb) * (w12.x * w3.y);

    float wSum = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return SanitizeHdr(result / max(wSum, 1e-5));
}

bool IsHudPixel(int2 q, float depth)
{
    if (g_HasMaterial == 0u || depth <= 0.0)
        return false;
    return GBufferIsHud(g_Material.Load(int3(q, 0)));
}

[numthreads(8, 8, 1)]
void main(uint3 dtID : SV_DispatchThreadID)
{
    int2 px = int2(dtID.xy);
    int2 dim = int2(g_Screen.xy);
    if (px.x >= dim.x || px.y >= dim.y)
        return;

    float4 centerRaw = g_Color.Load(int3(px, 0));
    float3 centerColor = SanitizeHdr(centerRaw.rgb);
    float centerDepth = g_Depth.Load(int3(px, 0));
    bool centerHud = IsHudPixel(px, centerDepth);

    // 3x3 neighborhood stats in tonemapped YCoCg + HUD-safe closest-depth velocity dilation
    // + jitter-aligned Blackman-Harris/Gaussian reconstruction for moving/disoccluded pixels
    float3 m1 = 0.0;
    float3 m2 = 0.0;
    float3 min9 = float3(1e9, 1e9, 1e9);
    float3 max9 = float3(-1e9, -1e9, -1e9);
    float3 min5 = float3(1e9, 1e9, 1e9);
    float3 max5 = float3(-1e9, -1e9, -1e9);

    float3 filtSum = 0.0;
    float filtW = 0.0;

    float bestDepth = centerDepth;
    int2 bestVelPx = px;

    float2 jitterPx = float2(g_JitterX, g_JitterY);

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    [unroll]
    for (int dx = -1; dx <= 1; ++dx)
    {
        int2 q = clamp(px + int2(dx, dy), int2(0, 0), dim - int2(1, 1));
        float d = g_Depth.Load(int3(q, 0));
        bool qHud = IsHudPixel(q, d);
        if (qHud == centerHud && d > bestDepth)
        {
            bestDepth = d;
            bestVelPx = q;
        }

        float3 col = SanitizeHdr(g_Color.Load(int3(q, 0)).rgb);
        float3 tm = TaaTonemap(col);
        float3 ycc = RgbToYCoCg(tm);

        m1 += ycc;
        m2 += ycc * ycc;
        min9 = min(min9, ycc);
        max9 = max(max9, ycc);
        if (dx == 0 || dy == 0)
        {
            min5 = min(min5, ycc);
            max5 = max(max5, ycc);
        }

        // ApplyProjectionJitter shifts image content by +jitterPx, so sample q=(px+d) sits at unjittered offset (d - jitterPx)
        float2 off = float2(float(dx), float(dy)) - jitterPx;
        float w = exp(-3.0 * dot(off, off)) / (1.0 + TaaPeak(col));
        filtSum += tm * w;
        filtW += w;
    }

    float3 filteredTm = filtSum / max(filtW, 1e-5);
    float3 filteredRgb = SanitizeHdr(TaaUntonemap(filteredTm));

    if (g_HistoryValid == 0u)
    {
        g_Output[px] = float4(filteredRgb, centerRaw.a);
        return;
    }

    float2 currUV = (float2(px) + 0.5) * g_Screen.zw;
    float2 vel = g_Motion.Load(int3(bestVelPx, 0));
    if (!all(isfinite(vel)))
        vel = float2(0.0, 0.0);
    float2 prevUV = currUV + vel;

    if (any(prevUV < 0.0) || any(prevUV > 1.0) || !all(isfinite(prevUV)))
    {
        g_Output[px] = float4(filteredRgb, centerRaw.a);
        return;
    }

    // Stationary: keep full 3x3 hull [min9, max9] so sub-pixel projection jitter NEVER clips valid unjittered
    // history back and forth (kills whole-screen shake/shift). Moving: tighten to rounded cross+variance AABB.
    float3 roundedMin = 0.5 * (min9 + min5);
    float3 roundedMax = 0.5 * (max9 + max5);
    float3 mean = m1 * (1.0 / 9.0);
    float3 sigma = sqrt(max(m2 * (1.0 / 9.0) - mean * mean, 0.0));

    float velPx = length(vel * g_Screen.xy);
    float motionT = saturate(velPx / 5.0);
    float3 baseMin = lerp(min9, roundedMin, smoothstep(0.10, 0.55, motionT));
    float3 baseMax = lerp(max9, roundedMax, smoothstep(0.10, 0.55, motionT));
    float gamma = lerp(2.25, 0.95, motionT);
    float3 clipMin = max(baseMin, mean - sigma * gamma);
    float3 clipMax = min(baseMax, mean + sigma * gamma);

    float3 curYcc = RgbToYCoCg(TaaTonemap(centerColor));
    float3 filteredYcc = RgbToYCoCg(filteredTm);
    clipMin = min(clipMin, filteredYcc);
    clipMax = max(clipMax, filteredYcc);

    float3 histRgb = SampleHistoryCatmullRom(prevUV);
    float3 rawHistYcc = RgbToYCoCg(TaaTonemap(histRgb));
    float3 histYcc = ClipAabb(clipMin, clipMax, rawHistYcc);

    // Disocclusion / transparent / animated-surface detector via clip distance
    float clipDist = length(histYcc - rawHistYcc);
    float disocc = saturate(clipDist * 3.5);

    // Sub-pixel reprojection distance
    float2 fracPrev = frac(prevUV * g_Screen.xy - 0.5) - 0.5;
    float subpixel = saturate(length(fracPrev) * 1.414);

    // Always anchor current input to jitter-compensated filteredYcc so edges stay locked to exact pixel centers
    float alpha = lerp(0.06, 0.22, motionT);
    alpha = max(alpha, disocc * 0.30);
    alpha = lerp(alpha, min(alpha + 0.05, 0.35), subpixel * motionT);

    float lumaDiff = abs(filteredYcc.x - histYcc.x) / max(max(filteredYcc.x, histYcc.x), 0.15);
    float flickerDamp = (1.0 - motionT) * (1.0 - disocc) * saturate(lumaDiff);
    alpha *= lerp(1.0, 0.50, flickerDamp);

    float3 curBlendYcc = lerp(filteredYcc, curYcc, 0.15 * (1.0 - motionT));
    float3 resolvedYcc = lerp(histYcc, curBlendYcc, saturate(alpha));
    float3 resolvedRgb = SanitizeHdr(TaaUntonemap(max(YCoCgToRgb(resolvedYcc), 0.0)));

    // Write PURE unsharpened TAA result to history (optional CAS runs in a separate non-recursive pass)
    g_Output[px] = float4(resolvedRgb, centerRaw.a);
}
