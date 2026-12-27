#ifndef SHARED_WATER_COMMON_H
#define SHARED_WATER_COMMON_H

#define W_POSITION_SHIFT_HEIGHT (1.0 / 60.0)
#define W_POSITION_SHIFT_SPEED  (25.0)
#define W_DISTORT_BASE_TILE_0   (1.0)
#define W_DISTORT_BASE_TILE_1   (1.1)
#define W_DISTORT_AMP_0         (+0.15)
#define W_DISTORT_AMP_1         (+0.55)

#define WATER_SSR_EDGE_ATTENUATION 0.14
#define WATER_SSR_JITTER_INTENSITY 0.35

float4 WaterMove(float4 worldPos, float time)
{
    float3 wave1 = float3(0.11, 0.13, 0.07) * W_POSITION_SHIFT_SPEED;
    float dh = sin(time + dot(worldPos.xyz, wave1));
    worldPos.y += dh * W_POSITION_SHIFT_HEIGHT;
    return worldPos;
}

float2 WaterMoveTC(float2 base, float2 posXZ, float amp, float timeSlow)
{
    float2 wave1 = float2(0.2111, 0.2333) * amp;
    float angle = timeSlow + dot(posXZ, wave1);
    float du = sin(angle);
    float dv = cos(angle);
    return base + amp * float2(du, dv);
}

float WaterRayAttenBorder(float2 uv, float border)
{
    float2 edge = min(uv, 1.0 - uv);
    float ax = smoothstep(0.0, border, edge.x);
    float ay = smoothstep(0.0, border, edge.y);
    return ax * ay;
}

float WaterIGN(float2 pixel, float time)
{
    float2 p = pixel + frac(time * 7.13) * 53.7;
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

#endif
