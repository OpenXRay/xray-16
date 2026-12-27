#define SM_6_0

cbuffer TaaSharpenParams : register(b0)
{
    float4 g_Screen;      // width, height, 1/width, 1/height
    float g_Sharpness;
    uint3 g_Pad;
};

Texture2D<float4> g_Input : register(t0);
RWTexture2D<float4> g_Output : register(u0);

float3 SanitizeHdr(float3 c)
{
    return all(isfinite(c)) ? clamp(c, 0.0, 64.0) : float3(0.0, 0.0, 0.0);
}

float Peak(float3 c)
{
    return max(c.r, max(c.g, c.b));
}

float3 Tonemap(float3 c)
{
    float3 s = SanitizeHdr(c);
    return s / (1.0 + Peak(s));
}

float3 Untonemap(float3 c)
{
    float3 s = max(c, 0.0);
    float p = min(Peak(s), 0.992);
    return s / max(1.0 - p, 0.008);
}

// Non-recursive AMD FidelityFX CAS (Contrast-Adaptive Sharpening) on resolved TAA output
[numthreads(8, 8, 1)]
void main(uint3 dtID : SV_DispatchThreadID)
{
    int2 px = int2(dtID.xy);
    int2 dim = int2(g_Screen.xy);
    if (px.x >= dim.x || px.y >= dim.y)
        return;

    int2 maxPx = dim - int2(1, 1);
    float4 cRaw = g_Input.Load(int3(px, 0));
    float3 c = Tonemap(cRaw.rgb);
    float3 n = Tonemap(g_Input.Load(int3(clamp(px + int2(0, -1), int2(0, 0), maxPx), 0)).rgb);
    float3 s = Tonemap(g_Input.Load(int3(clamp(px + int2(0,  1), int2(0, 0), maxPx), 0)).rgb);
    float3 w = Tonemap(g_Input.Load(int3(clamp(px + int2(-1, 0), int2(0, 0), maxPx), 0)).rgb);
    float3 e = Tonemap(g_Input.Load(int3(clamp(px + int2( 1, 0), int2(0, 0), maxPx), 0)).rgb);

    float3 minRgb = min(c, min(min(n, s), min(w, e)));
    float3 maxRgb = max(c, max(max(n, s), max(w, e)));

    float3 rcpMax = 1.0 / max(maxRgb, float3(1e-4, 1e-4, 1e-4));
    float3 amp = sqrt(saturate(min(minRgb, 1.0 - maxRgb) * rcpMax));

    float peakWeight = -1.0 / lerp(10.0, 5.5, saturate(g_Sharpness));
    float3 weight = amp * peakWeight;
    float3 rcpW = 1.0 / max(1.0 + 4.0 * weight, float3(0.25, 0.25, 0.25));

    float3 sharpened = saturate(((n + s + w + e) * weight + c) * rcpW);
    g_Output[px] = float4(SanitizeHdr(Untonemap(sharpened)), cRaw.a);
}
