#define SM_6_0
#define BINDLESS_NO_IMPLICIT_GRAD
#include "common.h"
#include "bindless_common.h"

RaytracingAccelerationStructure g_SceneTLAS;

cbuffer RTAoParams
{
    float4 g_Screen;       // (halfW, halfH, 1/halfW, 1/halfH)
    float4 g_ProjParams;   // (fullW, fullH, radius, intensity)
    float4x4 g_InvViewProj;
    float4 g_CameraPos;
    uint g_SampleCount;
    uint g_FrameIndex;
    uint g_RayMask;
    uint g_Pad;
};

Texture2D<float> g_Depth;
Texture2D<float4> g_Normal;
Texture2D<float4> g_Material;
RWTexture2D<float> g_AoOut;

uint pcg_hash_ao(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float rand_ao(inout uint rng)
{
    rng = pcg_hash_ao(rng);
    return float(rng) * (1.0 / 4294967296.0);
}

float3 SampleCosineHemisphere(float2 u, float3 N)
{
    float phi = 6.28318530718 * u.x;
    float cosTheta = sqrt(saturate(1.0 - u.y));
    float sinTheta = sqrt(saturate(u.y));
    float3 up = abs(N.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 T = normalize(cross(up, N));
    float3 B = cross(N, T);
    return normalize(T * (cos(phi) * sinTheta) + B * (sin(phi) * sinTheta) + N * cosTheta);
}

float3 ReconstructWorldPosAO(uint2 fullPixel, float depth)
{
    float2 uv = (float2(fullPixel) + 0.5) / max(g_ProjParams.xy, float2(1.0, 1.0));
    float4 clip = float4(uv * 2.0 - 1.0, depth, 1.0);
    clip.y = -clip.y;
    float4 world = mul(g_InvViewProj, clip);
    return world.xyz / world.w;
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint2 hp = dtid.xy;
    if (hp.x >= uint(g_Screen.x) || hp.y >= uint(g_Screen.y))
        return;

    uint2 fullMax = uint2(max(1u, uint(g_ProjParams.x)) - 1u, max(1u, uint(g_ProjParams.y)) - 1u);
    uint2 fp = min(hp * 2u, fullMax);

    float depth = g_Depth.Load(int3(fp, 0));
    if (!isfinite(depth) || depth <= 0.0)
    {
        g_AoOut[hp] = 1.0;
        return;
    }

    float4 mat = g_Material.Load(int3(fp, 0));
    if (GBufferIsHud(mat))
    {
        g_AoOut[hp] = 1.0;
        return;
    }

    float4 nData = g_Normal.Load(int3(fp, 0));
    if (!all(isfinite(nData.xyz)) || dot(nData.xyz, nData.xyz) < 0.25)
    {
        g_AoOut[hp] = 1.0;
        return;
    }

    float3 N = normalize(nData.xyz);
    float3 geoN = GBufferGeometricNormal(mat, N);
    float3 worldPos = ReconstructWorldPosAO(fp, depth);
    if (!all(isfinite(worldPos)))
    {
        g_AoOut[hp] = 1.0;
        return;
    }

    float dist = length(worldPos - g_CameraPos.xyz);
    float bias = max(0.015, dist * 0.0025);
    float3 origin = worldPos + geoN * bias;
    float radius = max(g_ProjParams.z, 0.2);
    uint samples = clamp(g_SampleCount, 1u, 8u);

    uint rng = pcg_hash_ao(hp.x + hp.y * 1973u + g_FrameIndex * 26699u);
    float unoccluded = 0.0;

    for (uint i = 0u; i < samples; ++i)
    {
        float2 u = float2(
            frac((float(i) + rand_ao(rng)) / float(samples)),
            rand_ao(rng));
        float3 dir = SampleCosineHemisphere(u, N);
        if (dot(dir, geoN) <= 0.02)
            dir = normalize(dir + geoN * 0.15);

        RayDesc ray;
        ray.Origin = origin;
        ray.Direction = dir;
        ray.TMin = 0.005;
        ray.TMax = radius;

        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE> q;
        q.TraceRayInline(g_SceneTLAS, RAY_FLAG_NONE, g_RayMask, ray);
        q.Proceed();

        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
        {
            float hitT = q.CommittedRayT();
            // Smooth distance falloff so far occluders softly fade out
            float tNorm = saturate(hitT / radius);
            unoccluded += tNorm * tNorm;
        }
        else
        {
            unoccluded += 1.0;
        }
    }

    float ao = saturate(unoccluded / float(samples));
    float intensity = max(g_ProjParams.w, 0.0);
    g_AoOut[hp] = pow(ao, intensity);
}
