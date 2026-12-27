#define SM_6_0
#define BINDLESS_NO_IMPLICIT_GRAD
#include "common.h"
#include "bindless_common.h"
#include "rt_common.h"

cbuffer RTSunShaftParams
{
    float g_SunShaftIntensity;
    float g_MaxRayDist;
    uint g_SampleCount;
    uint g_Flags;
    uint g_FrameIndex;
    uint g_HistoryValid;
    float2 g_HalfInvSize;
    float4x4 g_InvViewProj;
    float4x4 g_PrevViewProj;
    uint g_HalfW;
    uint g_HalfH;
    uint g_IdentityStaticCount;
    uint g_TerrainBatchCount;
    uint g_SkinnedBatchStart;
    uint g_GrassBatchStart;
    uint g_DetailAtlasIndex;
    uint g_Pad0;
};

Texture2D<float> g_Depth;
Texture2D<float4> g_History;
RaytracingAccelerationStructure g_SceneTLAS;
StructuredBuffer<RTBatchInfo> g_BatchInfo;
ByteAddressBuffer g_MegaVB;
ByteAddressBuffer g_MegaIB;
RWTexture2D<float4> u_ShaftsOut;

uint ShaftPcg(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float3 RayDirFromUV(float2 uv)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world = mul(g_InvViewProj, float4(ndc, 0.5, 1.0));
    return normalize(world.xyz / max(world.w, 1e-6) - eye_position);
}

float SunShaftIGN(float2 pixel, uint frameIndex)
{
    float baseIgn = frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    return frac(baseIgn + float(frameIndex & 15u) * 0.61803399);
}

float TraceShaftSunVis(float3 origin, float3 sunDir, uint rngSeed)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = sunDir;
    ray.TMin = 0.08;
    ray.TMax = 280.0;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_SceneTLAS, RAY_FLAG_NONE, 0x01u, ray);
    uint candidates = 0u;
    uint rng = ShaftPcg(rngSeed);
    while (q.Proceed())
    {
        if (++candidates > 12u)
        {
            q.Abort();
            return 0.0;
        }
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
        {
            uint batchIdx = q.CandidateInstanceID() + q.CandidateGeometryIndex();
            bool isGrass = (g_GrassBatchStart != 0xFFFFFFFFu && batchIdx >= g_GrassBatchStart);
            bool isSkinned = (!isGrass && g_SkinnedBatchStart != 0xFFFFFFFFu && batchIdx >= g_SkinnedBatchStart);
            bool isTerrain = (batchIdx >= g_IdentityStaticCount && batchIdx < g_IdentityStaticCount + g_TerrainBatchCount);
            if (isTerrain || isSkinned)
            {
                q.CommitNonOpaqueTriangleHit();
                q.Abort();
                return 0.0;
            }
            if (isGrass)
            {
                if ((rng & 3u) == 0u)
                {
                    q.CommitNonOpaqueTriangleHit();
                    q.Abort();
                    return 0.0;
                }
                rng = ShaftPcg(rng);
                continue;
            }
            RTBatchInfo info = g_BatchInfo[batchIdx];
            MaterialData mat = g_Materials[info.materialID];
            if ((mat.flags & MAT_FLAG_WATER) != 0u)
                continue;
            if ((mat.flags & MAT_FLAG_ALPHA_TEST) != 0u && mat.diffuseIndex != INVALID_TEXTURE_INDEX)
            {
                uint prim = q.CandidatePrimitiveIndex();
                uint triBase = info.startIndex + prim * 3u;
                uint i0 = g_MegaIB.Load(triBase * 4u + 0u) + uint(info.baseVertex);
                uint i1 = g_MegaIB.Load(triBase * 4u + 4u) + uint(info.baseVertex);
                uint i2 = g_MegaIB.Load(triBase * 4u + 8u) + uint(info.baseVertex);
                float2 uv0 = RTLoadStaticVertexUV(g_MegaVB, i0);
                float2 uv1 = RTLoadStaticVertexUV(g_MegaVB, i1);
                float2 uv2 = RTLoadStaticVertexUV(g_MegaVB, i2);
                float2 uv = RTInterpolateUV(uv0, uv1, uv2, q.CandidateTriangleBarycentrics());
                float alpha = GetBindlessTexture(mat.diffuseIndex).SampleLevel(smp_linear, uv, 1.0).a;
                float r = float(rng & 0xFFFFu) / 65535.0;
                rng = ShaftPcg(rng ^ prim);
                if (alpha >= mat.alphaRef || (alpha > 0.15 && r < alpha))
                {
                    q.CommitNonOpaqueTriangleHit();
                    q.Abort();
                    return 0.0;
                }
            }
            else if ((mat.flags & MAT_FLAG_ALPHA_BLEND) == 0u)
            {
                q.CommitNonOpaqueTriangleHit();
                q.Abort();
                return 0.0;
            }
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint2 px = dtid.xy;
    if (px.x >= g_HalfW || px.y >= g_HalfH)
        return;

    float elevFade = saturate(-L_sun_dir_w.y * 8.0);
    float sunPeak = max(L_sun_color.r, max(L_sun_color.g, L_sun_color.b));
    if (g_SunShaftIntensity <= 0.0001 || elevFade <= 0.001 || sunPeak <= 0.001)
    {
        u_ShaftsOut[px] = float4(0.0, 0.0, 0.0, g_MaxRayDist);
        return;
    }

    float2 uv = (float2(px) + 0.5) * g_HalfInvSize;
    float3 rayDir = RayDirFromUV(uv);

    int2 maxPx = int2(screen_res.xy) - 1;
    int2 basePx = clamp(int2(px) * 2, int2(0, 0), maxPx);
    float d00 = g_Depth.Load(int3(basePx, 0));
    float d10 = g_Depth.Load(int3(min(basePx + int2(1, 0), maxPx), 0));
    float d01 = g_Depth.Load(int3(min(basePx + int2(0, 1), maxPx), 0));
    float d11 = g_Depth.Load(int3(min(basePx + int2(1, 1), maxPx), 0));
    float depth = min(min(d00, d10), min(d01, d11));

    float rayEnd = g_MaxRayDist;
    if (depth > 0.0)
    {
        float3 hitPos = reconstruct_world_pos(float2(basePx) + 1.0, depth);
        rayEnd = min(length(hitPos - eye_position), g_MaxRayDist);
    }

    uint sampleCount = clamp(g_SampleCount, 8u, 24u);
    float jitter = SunShaftIGN(float2(px), g_FrameIndex);
    float startDist = 0.35;
    float3 sunDir = normalize(-L_sun_dir_w);

    float accum = 0.0;
    if (rayEnd > startDist)
    {
        float invN = 1.0 / float(sampleCount);
        uint baseSeed = px.x * 1973u + px.y * 9277u + g_FrameIndex * 26699u;
        for (uint i = 0u; i < sampleCount; ++i)
        {
            float t = (float(i) + jitter) * invN;
            // Slightly denser sampling near camera where godray contrast is highest
            float dist = lerp(startDist, rayEnd, t);
            float3 wp = eye_position + rayDir * dist;
            accum += TraceShaftSunVis(wp, sunDir, baseSeed ^ (i * 7919u));
        }
        accum *= invN;
    }

    float distWeight = depth <= 0.0 ? 1.0 : saturate(rayEnd / 12.0);
    float sunDot = dot(rayDir, sunDir);
    float fSaturation = 0.80 * (0.5 * sunDot + 0.5) + 0.20;
    float mieBoost = 1.0 + 0.38 * pow(saturate(sunDot), 4.0);
    float3 sunTint = L_sun_color / (1.0 + sunPeak * 0.45);

    float shaftStrength = accum * g_SunShaftIntensity * distWeight * fSaturation * mieBoost * elevFade * 0.38;
    float3 curColor = max(shaftStrength, 0.0) * sunTint;

    if (g_HistoryValid != 0u)
    {
        float3 repWorld = eye_position + rayDir * min(rayEnd * 0.65, 55.0);
        float4 prevClip = mul(g_PrevViewProj, float4(repWorld, 1.0));
        if (prevClip.w > 0.0)
        {
            float2 prevUV = (prevClip.xy / prevClip.w) * float2(0.5, -0.5) + 0.5;
            if (all(prevUV >= 0.0) && all(prevUV <= 1.0))
            {
                float4 hist = g_History.SampleLevel(smp_rtlinear, prevUV, 0);
                float depthTol = max(rayEnd * 0.12, 1.5);
                if (abs(hist.a - rayEnd) <= depthTol)
                {
                    float motionPx = length((prevUV - uv) / max(g_HalfInvSize, float2(1e-5, 1e-5)));
                    float lumCur = max(curColor.r, max(curColor.g, curColor.b));
                    float lumHist = max(hist.r, max(hist.g, hist.b));
                    float lumJump = abs(lumCur - lumHist) / max(max(lumCur, lumHist), 0.05);
                    float blend = lerp(0.14, 0.62, saturate(motionPx / 10.0));
                    blend = max(blend, saturate(lumJump - 0.35) * 0.65);
                    curColor = lerp(hist.rgb, curColor, blend);
                }
            }
        }
    }

    u_ShaftsOut[px] = float4(curColor, rayEnd);
}
