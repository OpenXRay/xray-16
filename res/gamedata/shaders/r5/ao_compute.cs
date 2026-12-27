#define SM_6_0
#include "common.h"
#include "shared/shading_class.h"

cbuffer AoParams : register(b4)
{
    float4 g_Screen;     // width, height, 1/width, 1/height
    float4 g_ProjParams; // projScaleX, projScaleY, worldRadius, intensity
    uint g_Mode;         // 1 = SSAO, 2 = HDAO, 3 = HBAO, 4 = GTAO
    uint g_Quality;      // 1..4
    uint g_FrameIndex;
    uint g_Pad;
};

Texture2D<float> g_Depth : register(t0);
Texture2D<float4> g_Normal : register(t1);
Texture2D<float4> g_Material : register(t2);
RWTexture2D<float> g_AoOut : register(u0);

static const float AO_PI = 3.14159265;
static const float AO_HALF_PI = 1.57079633;

float AoIGN(float2 px, uint frame)
{
    float base = frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715))));
    return frac(base + float(frame & 15u) * 0.61803399);
}

float3 ViewPosAt(int2 px, bool hud)
{
    float d = g_Depth.Load(int3(px, 0));
    if (d <= 0.0)
        return float3(0.0, 0.0, 1e6);
    if (GBufferIsHud(g_Material.Load(int3(px, 0))) != hud)
        return float3(0.0, 0.0, 1e6);
    float3 wp = reconstruct_world_pos(float2(px) + 0.5, d, hud);
    return mul(m_V, float4(wp, 1.0)).xyz;
}

// Jimenez 2016 fast polynomial acos (max error < 6e-5 rad, ~5x faster than transcendental acos)
float FastAcos(float x)
{
    float ax = abs(clamp(x, -1.0, 1.0));
    float res = -0.156583 * ax + AO_HALF_PI;
    res *= sqrt(max(1.0 - ax, 0.0));
    return (x >= 0.0) ? res : (AO_PI - res);
}

// Mode 1: Classic Hemisphere SSAO
float EvalSSAO(int2 px, int2 dim, float3 P, float3 N, float radiusPx, float radiusW, float noise, uint quality, bool hud)
{
    uint samples = (quality >= 4u) ? 16u : ((quality == 3u) ? 12u : ((quality == 2u) ? 8u : 6u));
    float occ = 0.0;
    float baseAngle = noise * 6.2831853;
    for (uint i = 0u; i < samples; ++i)
    {
        float fi = (float(i) + 0.5) / float(samples);
        float angle = float(i) * 2.39996323 + baseAngle;
        float r = sqrt(fi) * radiusPx;
        int2 q = clamp(px + int2(round(float2(cos(angle), sin(angle)) * r)), int2(0, 0), dim - int2(1, 1));
        float3 Q = ViewPosAt(q, hud);
        if (Q.z > 1e5)
            continue;
        float3 diff = Q - P;
        float dist = length(diff);
        if (dist <= 1e-4 || dist > radiusW * 1.5)
            continue;
        float nd = dot(N, diff / dist);
        float falloff = saturate(1.0 - dist / (radiusW * 1.5));
        occ += saturate(nd - 0.08) * falloff * falloff;
    }
    return saturate(1.0 - (occ / float(samples)) * 2.1);
}

// Mode 2: AMD-style HDAO (paired opposite valley / crease occlusion)
float EvalHDAO(int2 px, int2 dim, float3 P, float3 N, float radiusPx, float radiusW, float noise, uint quality, bool hud)
{
    uint pairs = (quality >= 4u) ? 8u : ((quality == 3u) ? 6u : ((quality == 2u) ? 4u : 3u));
    float rejectR = radiusW * 1.15;
    float acceptR = radiusW * 0.035;
    float occ = 0.0;
    float baseAngle = noise * 3.14159265;

    for (uint i = 0u; i < pairs; ++i)
    {
        float fi = (float(i) + 0.5) / float(pairs);
        float angle = fi * AO_PI + baseAngle;
        float r = lerp(0.30, 1.0, frac(fi * 1.61803399 + noise)) * radiusPx;
        float2 off = float2(cos(angle), sin(angle)) * r;

        int2 q0 = clamp(px + int2(round(off)), int2(0, 0), dim - int2(1, 1));
        int2 q1 = clamp(px - int2(round(off)), int2(0, 0), dim - int2(1, 1));
        float3 P0 = ViewPosAt(q0, hud);
        float3 P1 = ViewPosAt(q1, hud);
        if (P0.z > 1e5 || P1.z > 1e5)
            continue;

        float3 d0 = P0 - P;
        float3 d1 = P1 - P;
        float l0 = length(d0);
        float l1 = length(d1);
        float zDiff0 = P.z - P0.z;
        float zDiff1 = P.z - P1.z;

        float v0 = (zDiff0 > acceptR && l0 < rejectR) ? saturate((rejectR - l0) / max(rejectR - acceptR, 1e-4)) : 0.0;
        float v1 = (zDiff1 > acceptR && l1 < rejectR) ? saturate((rejectR - l1) / max(rejectR - acceptR, 1e-4)) : 0.0;

        float n0 = saturate(dot(N, d0 / max(l0, 1e-4)) - 0.05);
        float n1 = saturate(dot(N, d1 / max(l1, 1e-4)) - 0.05);
        // Valley reinforcement: both sides raised gives strong crease occlusion; single side gives standard occlusion
        occ += (v0 * n0 + v1 * n1) * 0.5 + sqrt(v0 * v1) * (n0 + n1) * 0.35;
    }
    return saturate(1.0 - (occ / float(pairs)) * 1.35);
}

// Mode 3: NVIDIA HBAO (horizon elevation angle marching)
float EvalHBAO(int2 px, int2 dim, float3 P, float3 N, float radiusPx, float radiusW, float noise, uint quality, bool hud)
{
    uint dirs = (quality >= 4u) ? 6u : ((quality == 3u) ? 4u : ((quality == 2u) ? 3u : 2u));
    uint steps = (quality >= 4u) ? 5u : ((quality == 3u) ? 4u : 3u);
    float invR2 = 1.0 / max(radiusW * radiusW, 1e-4);
    float stepPx = max(radiusPx / float(steps), 1.0);
    float baseAngle = noise * (6.2831853 / float(dirs));
    float jitterStep = frac(noise * 7.31);
    float occ = 0.0;

    for (uint d = 0u; d < dirs; ++d)
    {
        float angle = baseAngle + float(d) * (6.2831853 / float(dirs));
        float2 dir = float2(cos(angle), sin(angle));
        float maxSin = 0.08;
        float dirOcc = 0.0;

        for (uint s = 0u; s < steps; ++s)
        {
            float distPx = (float(s) + 0.25 + 0.75 * jitterStep) * stepPx;
            int2 q = clamp(px + int2(round(dir * distPx)), int2(0, 0), dim - int2(1, 1));
            float3 Q = ViewPosAt(q, hud);
            if (Q.z > 1e5)
                continue;
            float3 diff = Q - P;
            float len2 = dot(diff, diff);
            if (len2 <= 1e-5 || len2 > radiusW * radiusW * 1.44)
                continue;
            float sinH = dot(N, diff) * rsqrt(len2);
            if (sinH > maxSin)
            {
                float falloff = saturate(1.0 - len2 * invR2);
                dirOcc += (sinH - maxSin) * falloff;
                maxSin = sinH;
            }
        }
        occ += dirOcc;
    }
    return saturate(1.0 - (occ / float(dirs)) * 1.55);
}

// Mode 4: Jimenez 2016 GTAO (Ground-Truth Ambient Occlusion)
float EvalGTAO(int2 px, int2 dim, float3 P, float3 N, float radiusPx, float radiusW, float noise, uint quality, bool hud)
{
    uint slices = (quality >= 4u) ? 4u : ((quality == 3u) ? 3u : 2u);
    uint steps = (quality >= 4u) ? 6u : ((quality == 3u) ? 5u : ((quality == 2u) ? 4u : 3u));

    float3 V = normalize(-P);
    float stepBase = max(radiusPx / float(steps), 1.0);
    float jitterPhi = noise * (AO_PI / float(slices));
    float jitterStep = frac(noise * 5.73);
    float falloffStart = radiusW * 0.35;
    float falloffRange = max(radiusW - falloffStart, 1e-3);

    float visibility = 0.0;

    for (uint s = 0u; s < slices; ++s)
    {
        float phi = jitterPhi + float(s) * (AO_PI / float(slices));
        float2 omega = float2(cos(phi), sin(phi));
        // Screen-Y is down while view-Y is up
        float3 sliceDir = float3(omega.x, -omega.y, 0.0);
        float3 orthoDir = sliceDir - dot(sliceDir, V) * V;
        float3 axis = normalize(cross(sliceDir, V));
        float3 projN = N - axis * dot(N, axis);
        float projNLen = length(projN);
        if (projNLen < 1e-4)
        {
            visibility += 1.0;
            continue;
        }
        float3 projNNorm = projN / projNLen;
        float signN = sign(dot(orthoDir, projN));
        float cosN = clamp(dot(projNNorm, V), -1.0, 1.0);
        float n = signN * FastAcos(cosN);

        float maxCos1 = -1.0;
        float maxCos2 = -1.0;

        for (uint stepIdx = 0u; stepIdx < steps; ++stepIdx)
        {
            float t = (float(stepIdx) + 0.25 + 0.75 * jitterStep) / float(steps);
            float distPx = max(t * t * radiusPx, float(stepIdx) + 1.0);
            float2 off = omega * distPx;

            // Positive slice direction
            int2 q1 = clamp(px + int2(round(off)), int2(0, 0), dim - int2(1, 1));
            float3 Q1 = ViewPosAt(q1, hud);
            if (Q1.z < 1e5)
            {
                float3 diff1 = Q1 - P;
                float len1 = length(diff1);
                if (len1 > 1e-4)
                {
                    float hCos1 = dot(diff1 / len1, V);
                    float w1 = saturate((radiusW - len1) / falloffRange);
                    hCos1 = lerp(-1.0, hCos1, w1);
                    maxCos1 = max(maxCos1, hCos1);
                }
            }

            // Negative slice direction
            int2 q2 = clamp(px - int2(round(off)), int2(0, 0), dim - int2(1, 1));
            float3 Q2 = ViewPosAt(q2, hud);
            if (Q2.z < 1e5)
            {
                float3 diff2 = Q2 - P;
                float len2 = length(diff2);
                if (len2 > 1e-4)
                {
                    float hCos2 = dot(diff2 / len2, V);
                    float w2 = saturate((radiusW - len2) / falloffRange);
                    hCos2 = lerp(-1.0, hCos2, w2);
                    maxCos2 = max(maxCos2, hCos2);
                }
            }
        }

        float h1 = n + max(-FastAcos(maxCos2) - n, -AO_HALF_PI);
        float h2 = n + min(FastAcos(maxCos1) - n, AO_HALF_PI);

        float sinN = sin(n);
        float iArc1 = 0.25 * (-cos(2.0 * h1 - n) + cosN + 2.0 * h1 * sinN);
        float iArc2 = 0.25 * (-cos(2.0 * h2 - n) + cosN + 2.0 * h2 * sinN);
        visibility += projNLen * saturate(iArc1 + iArc2);
    }

    return saturate(visibility / float(slices));
}

[numthreads(8, 8, 1)]
void main(uint3 dtID : SV_DispatchThreadID)
{
    int2 halfPx = int2(dtID.xy);
    int2 halfDim = int2(g_Screen.xy);
    if (halfPx.x >= halfDim.x || halfPx.y >= halfDim.y)
        return;

    uint fullW, fullH;
    g_Depth.GetDimensions(fullW, fullH);
    int2 dim = int2(fullW, fullH);
    int2 px = min(halfPx * 2, dim - int2(1, 1));

    float depth = g_Depth.Load(int3(px, 0));
    if (depth <= 0.0)
    {
        g_AoOut[halfPx] = 1.0;
        return;
    }

    float4 nSample = g_Normal.Load(int3(px, 0));
    if (dot(nSample.xyz, nSample.xyz) < 0.25)
    {
        g_AoOut[halfPx] = 1.0;
        return;
    }

    float4 matVal = g_Material.Load(int3(px, 0));
    bool hud = GBufferIsHud(matVal);
    float3 P = ViewPosAt(px, hud);
    if (P.z > 1e5 || P.z < 0.05)
    {
        g_AoOut[halfPx] = 1.0;
        return;
    }

    float3 worldN = normalize(nSample.xyz);
    float3 viewN = normalize(mul(float3x3(m_V[0].xyz, m_V[1].xyz, m_V[2].xyz), worldN));

    float radiusW = hud ? min(g_ProjParams.z * 0.12, 0.12) : g_ProjParams.z;
    float radiusPx = clamp(radiusW * g_ProjParams.y / max(P.z, 0.2), 3.0, hud ? 28.0 : 72.0);
    float noise = AoIGN(float2(halfPx), g_FrameIndex);

    float ao = 1.0;
    if (g_Mode == 1u)
        ao = EvalSSAO(px, dim, P, viewN, radiusPx, radiusW, noise, g_Quality, hud);
    else if (g_Mode == 2u)
        ao = EvalHDAO(px, dim, P, viewN, radiusPx, radiusW, noise, g_Quality, hud);
    else if (g_Mode == 3u)
        ao = EvalHBAO(px, dim, P, viewN, radiusPx, radiusW, noise, g_Quality, hud);
    else
        ao = EvalGTAO(px, dim, P, viewN, radiusPx, radiusW, noise, g_Quality, hud);

    if (hud)
        ao = lerp(1.0, ao, 0.35);

    ao = pow(saturate(ao), max(g_ProjParams.w, 0.05));
    g_AoOut[halfPx] = ao;
}
