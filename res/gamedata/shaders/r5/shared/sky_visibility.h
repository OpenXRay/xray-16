#ifndef SKY_VISIBILITY_H
#define SKY_VISIBILITY_H

#define SKY_VISIBILITY_SH_Y0 0.282094792
#define SKY_VISIBILITY_SH_Y1 0.488602512
#define SKY_PROBE_OFFSET_RANGE 0.45
#define SKY_PROBE_FLAG_RELOCATED 1u
#define SKY_PROBE_FAIL_SHIFT 1u
#define SKY_PROBE_FAIL_UNREACHABLE 1u
#define SKY_PROBE_FAIL_STUCK 2u
#define SKY_PROBE_FLAG_STRUCTURE 8u
#define SKY_PROBE_DEPTH_RES 4
#define SKY_PROBE_DEPTH_TEXELS 16
#define SKY_PROBE_FINE_DEPTH_RES 8
#define SKY_PROBE_FINE_DEPTH_TEXELS 64
#define SKY_PROBE_FINE_SUBDIV 4u
#define SKY_PROBE_FINE_BRICK_SIDE 5u
#define SKY_PROBE_FINE_BRICK_PROBES 125u
#define SKY_PROBE_BRICK_NONE 0xFFFFFFFFu
#define SKY_PROBE_DEPTH_SCALE 0.35
#define SKY_PROBE_DEPTH_BACKFACE_SCALE 0.2

struct SkyProbeRecord
{
    uint4 visibility;
    uint4 depthMean;
    uint4 depthSigma;
};

struct SkyFineProbeRecord
{
    uint visibility[4];
    uint depthMean[16];
    uint depthSigma[16];
};

float SkyProbeWarpDepth(float distance, float spacing)
{
    float c = SKY_PROBE_DEPTH_SCALE * spacing;
    return distance / (distance + c);
}

float2 SkyProbeSignNotZero(float2 v)
{
    return float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
}

float2 SkyProbeOctEncode(float3 direction)
{
    float denom = abs(direction.x) + abs(direction.y) + abs(direction.z);
    if (denom < 1e-6)
        return float2(0.0, 0.0);
    float2 p = direction.xz / denom;
    if (direction.y < 0.0)
        p = (1.0 - abs(p.yx)) * SkyProbeSignNotZero(p);
    return p;
}

float3 SkyProbeOctDecode(float2 e)
{
    float3 v = float3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (v.y < 0.0)
        v.xz = (1.0 - abs(v.zx)) * SkyProbeSignNotZero(v.xz);
    return normalize(v);
}

float3 SkyProbeDepthTexelDirectionRes(uint texel, uint res)
{
    float2 t = float2(texel % res, texel / res);
    return SkyProbeOctDecode((t + 0.5) * (2.0 / float(res)) - 1.0);
}

uint SkyProbePackUnorm4(float4 v)
{
    uint4 q = uint4(round(saturate(v) * 255.0));
    return q.x | (q.y << 8) | (q.z << 16) | (q.w << 24);
}

float SkyProbeUnpackByte(uint word, uint texel)
{
    return float((word >> ((texel & 3u) * 8u)) & 0xFFu) * (1.0 / 255.0);
}

int2 SkyProbeOctWrapRes(int2 t, int res)
{
    int last = res - 1;
    if (t.x < 0)
        t = int2(0, last - t.y);
    else if (t.x > last)
        t = int2(last, last - t.y);
    if (t.y < 0)
        t = int2(last - t.x, 0);
    else if (t.y > last)
        t = int2(last - t.x, last);
    return t;
}

float2 SkyProbeDepthTexel(SkyProbeRecord record, int2 t)
{
    int2 w = SkyProbeOctWrapRes(t, SKY_PROBE_DEPTH_RES);
    uint texel = uint(w.x + w.y * SKY_PROBE_DEPTH_RES);
    float mean = SkyProbeUnpackByte(record.depthMean[texel >> 2], texel);
    float sigma = SkyProbeUnpackByte(record.depthSigma[texel >> 2], texel) * 0.5;
    return float2(mean, sigma);
}

float2 SkyFineProbeDepthTexel(SkyFineProbeRecord record, int2 t)
{
    int2 w = SkyProbeOctWrapRes(t, SKY_PROBE_FINE_DEPTH_RES);
    uint texel = uint(w.x + w.y * SKY_PROBE_FINE_DEPTH_RES);
    float mean = SkyProbeUnpackByte(record.depthMean[texel >> 2], texel);
    float sigma = SkyProbeUnpackByte(record.depthSigma[texel >> 2], texel) * 0.5;
    return float2(mean, sigma);
}

float2 SkyProbeDepthMoments(SkyProbeRecord record, float3 direction)
{
    float2 coord = (SkyProbeOctEncode(direction) * 0.5 + 0.5) * SKY_PROBE_DEPTH_RES - 0.5;
    int2 base = int2(floor(coord));
    float2 f = coord - float2(base);
    return lerp(lerp(SkyProbeDepthTexel(record, base), SkyProbeDepthTexel(record, base + int2(1, 0)), f.x),
        lerp(SkyProbeDepthTexel(record, base + int2(0, 1)), SkyProbeDepthTexel(record, base + int2(1, 1)), f.x), f.y);
}

float2 SkyFineProbeDepthMoments(SkyFineProbeRecord record, float3 direction)
{
    float2 coord = (SkyProbeOctEncode(direction) * 0.5 + 0.5) * SKY_PROBE_FINE_DEPTH_RES - 0.5;
    int2 base = int2(floor(coord));
    float2 f = coord - float2(base);
    return lerp(lerp(SkyFineProbeDepthTexel(record, base), SkyFineProbeDepthTexel(record, base + int2(1, 0)), f.x),
        lerp(SkyFineProbeDepthTexel(record, base + int2(0, 1)), SkyFineProbeDepthTexel(record, base + int2(1, 1)), f.x), f.y);
}

float SkyProbeChebyshevFromMoments(float2 moments, float pointDistance, float spacing, out float4 detail)
{
    float c = SKY_PROBE_DEPTH_SCALE * spacing;
    float warpedDist = pointDistance / (pointDistance + c);
    float tolWarp = (c / ((pointDistance + c) * (pointDistance + c))) * (0.04 * spacing);
    float variance = moments.y * moments.y + tolWarp * tolWarp;
    float meanWorld = moments.x < 0.995 ? (moments.x / (1.0 - moments.x)) * c : 1e4;
    detail = float4(pointDistance, meanWorld, variance, 1.0);
    if (moments.x >= 0.995 || warpedDist <= moments.x)
        return 1.0;
    float delta = warpedDist - moments.x;
    float chebyshev = variance / (variance + delta * delta);
    detail.w = chebyshev * chebyshev * chebyshev;
    return detail.w;
}

float SkyProbeChebyshev(SkyProbeRecord record, float3 probePosition, float3 samplePosition, float spacing,
    out float4 detail)
{
    float3 delta = samplePosition - probePosition;
    float dist = length(delta);
    if (dist < 1e-4) { detail = float4(dist, 0.0, 0.0, 1.0); return 1.0; }
    return SkyProbeChebyshevFromMoments(SkyProbeDepthMoments(record, delta / dist), dist, spacing, detail);
}

float SkyFineProbeChebyshev(SkyFineProbeRecord record, float3 probePosition, float3 samplePosition, float spacing,
    out float4 detail)
{
    float3 delta = samplePosition - probePosition;
    float dist = length(delta);
    if (dist < 1e-4) { detail = float4(dist, 0.0, 0.0, 1.0); return 1.0; }
    return SkyProbeChebyshevFromMoments(SkyFineProbeDepthMoments(record, delta / dist), dist, spacing, detail);
}

uint SkyProbePackOffset(float3 offset, float spacing)
{
    int3 q = int3(round(clamp(offset / (SKY_PROBE_OFFSET_RANGE * spacing), -1.0, 1.0) * 127.0));
    return (uint(q.x) & 0xFFu) | ((uint(q.y) & 0xFFu) << 8) | ((uint(q.z) & 0xFFu) << 16);
}

float3 SkyProbeUnpackOffset(uint packed, float spacing)
{
    int3 q = int3(int(packed << 24) >> 24, int(packed << 16) >> 24, int(packed << 8) >> 24);
    return float3(q) * (SKY_PROBE_OFFSET_RANGE * spacing / 127.0);
}

uint2 SkyVisibilityPack(float c0, float3 c1)
{
    return uint2(f32tof16(c0) | (f32tof16(c1.x) << 16), f32tof16(c1.y) | (f32tof16(c1.z) << 16));
}

void SkyVisibilityUnpack(uint2 packed, out float c0, out float3 c1)
{
    c0 = f16tof32(packed.x & 0xFFFFu);
    c1 = float3(f16tof32(packed.x >> 16), f16tof32(packed.y & 0xFFFFu), f16tof32(packed.y >> 16));
}

bool SkyVisibilityBaked(float c0)
{
    return !isnan(c0);
}

bool SkyVisibilityValid(float c0)
{
    return SkyVisibilityBaked(c0) && c0 >= 0.0;
}

float SkyVisibilityCosine(float c0, float3 c1, float3 n)
{
    return saturate(SKY_VISIBILITY_SH_Y0 * c0 + (2.0 / 3.0) * SKY_VISIBILITY_SH_Y1 * dot(c1, n));
}

float SkyVisibilityAverage(float c0)
{
    return saturate(SKY_VISIBILITY_SH_Y0 * c0);
}

#endif
