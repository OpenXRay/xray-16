cbuffer CloudsParams
{
    float4x4 g_WVP;
    float4   g_CloudColor;
    float4   g_CloudScroll;
};

struct VS_INPUT
{
    float3 position : POSITION;
};

struct VS_OUTPUT
{
    float4 hpos  : SV_POSITION;
    float4 color : COLOR0;
    float2 tc0   : TEXCOORD0;
    float2 tc1   : TEXCOORD1;
    float  blend : TEXCOORD2;
};

VS_OUTPUT main(VS_INPUT v)
{
    VS_OUTPUT o;
    float4 tpos = float4(v.position * 100.0, 1.0);
    o.hpos = mul(g_WVP, tpos);
    o.hpos.z = o.hpos.w * 0.0001;

    // Original CoP cloudconfig.h dual-layer scrolling UVs
    float2 d0 = float2(0.70710678, 0.70710678);
    float2 d1 = float2(0.92387953, 0.38268343);
    o.tc0 = v.position.xz * 0.7 + d0 * g_CloudScroll.x;
    o.tc1 = v.position.xz * 2.8 + d1 * g_CloudScroll.y;

    float horizonFade = pow(saturate(v.position.y), 25.0);
    o.color = float4(g_CloudColor.rgb, saturate(g_CloudColor.a * horizonFade));
    o.blend = g_CloudScroll.z;
    return o;
}
