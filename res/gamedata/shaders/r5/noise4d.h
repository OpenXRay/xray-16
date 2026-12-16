#ifndef NOISE4D_H
#define NOISE4D_H

uint _pcg(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float4 _grad4(int4 ip)
{
    uint h = _pcg(asuint(ip.x));
    h = _pcg(h ^ asuint(ip.y));
    h = _pcg(h ^ asuint(ip.z));
    h = _pcg(h ^ asuint(ip.w));

    float4 g;
    g.x = float(h & 0xFFu) / 127.5f - 1.0f;
    g.y = float((h >> 8u) & 0xFFu) / 127.5f - 1.0f;
    g.z = float((h >> 16u) & 0xFFu) / 127.5f - 1.0f;
    g.w = float((h >> 24u) & 0xFFu) / 127.5f - 1.0f;
    return normalize(g);
}

float4 _quintic(float4 t)
{
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

float perlin4D(float4 p)
{
    int4 i = int4(floor(p));
    float4 f = p - floor(p);
    float4 u = _quintic(f);

    float n0000 = dot(_grad4(i + int4(0,0,0,0)), f - float4(0,0,0,0));
    float n1000 = dot(_grad4(i + int4(1,0,0,0)), f - float4(1,0,0,0));
    float n0100 = dot(_grad4(i + int4(0,1,0,0)), f - float4(0,1,0,0));
    float n1100 = dot(_grad4(i + int4(1,1,0,0)), f - float4(1,1,0,0));
    float n0010 = dot(_grad4(i + int4(0,0,1,0)), f - float4(0,0,1,0));
    float n1010 = dot(_grad4(i + int4(1,0,1,0)), f - float4(1,0,1,0));
    float n0110 = dot(_grad4(i + int4(0,1,1,0)), f - float4(0,1,1,0));
    float n1110 = dot(_grad4(i + int4(1,1,1,0)), f - float4(1,1,1,0));
    float n0001 = dot(_grad4(i + int4(0,0,0,1)), f - float4(0,0,0,1));
    float n1001 = dot(_grad4(i + int4(1,0,0,1)), f - float4(1,0,0,1));
    float n0101 = dot(_grad4(i + int4(0,1,0,1)), f - float4(0,1,0,1));
    float n1101 = dot(_grad4(i + int4(1,1,0,1)), f - float4(1,1,0,1));
    float n0011 = dot(_grad4(i + int4(0,0,1,1)), f - float4(0,0,1,1));
    float n1011 = dot(_grad4(i + int4(1,0,1,1)), f - float4(1,0,1,1));
    float n0111 = dot(_grad4(i + int4(0,1,1,1)), f - float4(0,1,1,1));
    float n1111 = dot(_grad4(i + int4(1,1,1,1)), f - float4(1,1,1,1));

    float nx00_w0 = lerp(n0000, n1000, u.x);
    float nx10_w0 = lerp(n0100, n1100, u.x);
    float nx01_w0 = lerp(n0010, n1010, u.x);
    float nx11_w0 = lerp(n0110, n1110, u.x);
    float nx00_w1 = lerp(n0001, n1001, u.x);
    float nx10_w1 = lerp(n0101, n1101, u.x);
    float nx01_w1 = lerp(n0011, n1011, u.x);
    float nx11_w1 = lerp(n0111, n1111, u.x);

    float nxy0_w0 = lerp(nx00_w0, nx10_w0, u.y);
    float nxy1_w0 = lerp(nx01_w0, nx11_w0, u.y);
    float nxy0_w1 = lerp(nx00_w1, nx10_w1, u.y);
    float nxy1_w1 = lerp(nx01_w1, nx11_w1, u.y);

    float nxyz_w0 = lerp(nxy0_w0, nxy1_w0, u.z);
    float nxyz_w1 = lerp(nxy0_w1, nxy1_w1, u.z);

    return lerp(nxyz_w0, nxyz_w1, u.w);
}

float fbm4D(float4 p)
{
    float sum = 0.0f;
    float amp = 1.0f;
    float freq = 1.0f;
    [unroll] for (int i = 0; i < 4; i++)
    {
        sum += amp * perlin4D(p * freq);
        freq *= 2.0f;
        amp *= 0.5f;
    }
    return sum;
}

float3 turbulenceDisplace(float3 worldPos, float evolution,
                          float amount, float frequency,
                          float3 sphereCenter, float sphereRadius)
{
    float4 p = float4(worldPos * frequency, evolution);

    float3 disp;
    disp.x = fbm4D(p);
    disp.y = fbm4D(p + float4(31.416f, -47.853f, 12.679f, 0.0f));
    disp.z = fbm4D(p + float4(-17.236f, 53.147f, -28.912f, 0.0f));

    float dist = length(worldPos - sphereCenter);
    float falloff = 1.0f - smoothstep(0.0f, sphereRadius, dist);

    return disp * amount * falloff;
}

float _grad4Dot(uint h, float4 d)
{
    uint4 bits = uint4(h, h >> 1u, h >> 2u, h >> 3u) & 1u;
    float4 sd = asfloat(asuint(d) ^ (bits << 31u));
    return (sd.x + sd.y) + (sd.z + sd.w);
}

float3 _grad4Dot3(uint h, float4 d)
{
    return float3(
        _grad4Dot(h, d),
        _grad4Dot(h >> 8u, d),
        _grad4Dot(h >> 16u, d)
    );
}

float3 _perlin4DSlice3(
    uint h000, uint h100, uint h010, uint h110,
    uint h001, uint h101, uint h011, uint h111,
    uint wHash, float4 f, float3 u)
{
    float3 nx00 = lerp(_grad4Dot3(_pcg(h000 ^ wHash), f - float4(0, 0, 0, 0)),
                       _grad4Dot3(_pcg(h100 ^ wHash), f - float4(1, 0, 0, 0)), u.x);
    float3 nx10 = lerp(_grad4Dot3(_pcg(h010 ^ wHash), f - float4(0, 1, 0, 0)),
                       _grad4Dot3(_pcg(h110 ^ wHash), f - float4(1, 1, 0, 0)), u.x);
    float3 nxy0 = lerp(nx00, nx10, u.y);

    float3 nx01 = lerp(_grad4Dot3(_pcg(h001 ^ wHash), f - float4(0, 0, 1, 0)),
                       _grad4Dot3(_pcg(h101 ^ wHash), f - float4(1, 0, 1, 0)), u.x);
    float3 nx11 = lerp(_grad4Dot3(_pcg(h011 ^ wHash), f - float4(0, 1, 1, 0)),
                       _grad4Dot3(_pcg(h111 ^ wHash), f - float4(1, 1, 1, 0)), u.x);
    float3 nxy1 = lerp(nx01, nx11, u.y);

    return lerp(nxy0, nxy1, u.z);
}

float3 perlin4D3Tileable(float4 p, uint period)
{
    int4 i = int4(floor(p));
    float4 f = p - floor(p);
    float4 u = _quintic(f);

    uint mask = period - 1u;
    uint x0 = uint(i.x) & mask;
    uint x1 = (x0 + 1u) & mask;
    uint y0 = uint(i.y) & mask;
    uint y1 = (y0 + 1u) & mask;
    uint z0 = uint(i.z) & mask;
    uint z1 = (z0 + 1u) & mask;
    uint w0 = asuint(i.w);
    uint w1 = asuint(i.w + 1);

    uint hx0 = _pcg(x0);
    uint hx1 = _pcg(x1);

    uint hxy00 = _pcg(hx0 ^ y0);
    uint hxy10 = _pcg(hx1 ^ y0);
    uint hxy01 = _pcg(hx0 ^ y1);
    uint hxy11 = _pcg(hx1 ^ y1);

    uint h000 = _pcg(hxy00 ^ z0);
    uint h100 = _pcg(hxy10 ^ z0);
    uint h010 = _pcg(hxy01 ^ z0);
    uint h110 = _pcg(hxy11 ^ z0);
    uint h001 = _pcg(hxy00 ^ z1);
    uint h101 = _pcg(hxy10 ^ z1);
    uint h011 = _pcg(hxy01 ^ z1);
    uint h111 = _pcg(hxy11 ^ z1);

    float3 nxyz_w0 = _perlin4DSlice3(h000, h100, h010, h110, h001, h101, h011, h111, w0, f, u.xyz);
    float3 nxyz_w1 = _perlin4DSlice3(h000, h100, h010, h110, h001, h101, h011, h111, w1, float4(f.xyz, f.w - 1.0f), u.xyz);

    return lerp(nxyz_w0, nxyz_w1, u.w) * 0.5f;
}

float3 fbm4D3Tileable(float4 p, uint basePeriod)
{
    float3 sum = 0.0f;
    float amp = 1.0f;
    float freq = 1.0f;
    uint period = basePeriod;
    for (int i = 0; i < 3; i++)
    {
        sum += amp * perlin4D3Tileable(p * freq, period);
        freq *= 2.0f;
        period <<= 1u;
        amp *= 0.5f;
    }
    return sum;
}

#endif
