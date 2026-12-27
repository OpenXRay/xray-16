#ifndef SHARED_VSM_SAMPLE_H
#define SHARED_VSM_SAMPLE_H

#include "vsm_common.h"
#include "vsm_params.h"

Texture2D<float> g_VsmAtlas : register(t40);
StructuredBuffer<uint> g_VsmPageTable : register(t41);
StructuredBuffer<float4> g_VsmSlotPivot : register(t42);
StructuredBuffer<float4> g_VsmSlotSun : register(t43);
Texture2D<float> g_VsmAtlasDyn : register(t44);
StructuredBuffer<uint> g_VsmDynPageTable : register(t45);

static const float2 kVsmDimS = float2(float(VSM_ATLAS_W_S), float(VSM_ATLAS_H_S));
static const float2 kVsmDimD = float2(float(VSM_ATLAS_W), float(VSM_ATLAS_H));
static const float kVsmInset = 0.5 / float(VSM_PAGE_SIZE);

float SampleVSMWorld(float3 wp, bool vsmActive, bool dynActive)
{
    if (!vsmActive)
        return 1.0;

    float3 lp = mul(vsm_view, float4(wp, 1.0)).xyz;
    float2 luv = float2(0.0, 0.0);
    int2 page = int2(0, 0);
    int L = vsmSelect(lp.xy, vsm_level, luv, page);
    if (L < 0)
        return 1.0;

    uint slot = VSM_UNMAPPED;
    for (; L < VSM_LEVELS; ++L)
    {
        float2 t = (lp.xy - vsm_level[L].xy) / vsm_level[L].z;
        if (any(t < 0.0) || any(t >= 1.0))
            continue;
        page = clamp(int2(floor(t * float(VSM_PAGES_AXIS))), int2(0, 0), int2(VSM_PAGES_AXIS - 1, VSM_PAGES_AXIS - 1));
        slot = g_VsmPageTable[vsmPageIndex(L, page)];
        if (slot < uint(VSM_MAX_PHYS_S))
        {
            luv = t;
            break;
        }
    }
    if (L >= VSM_LEVELS)
        return 1.0;

    float4 pivotData = g_VsmSlotPivot[slot];
    float4 sunData = g_VsmSlotSun[slot];
    float3 fwd = sunData.xyz;
    float3 worldUp = (abs(fwd.y) > 0.99) ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
    float3 up = normalize(worldUp - fwd * dot(worldUp, fwd));
    float3 right = cross(up, fwd);
    float3 d = wp - pivotData.xyz;
    float3 lpG = float3(dot(right, d), dot(up, d), dot(fwd, d));

    float pwL = vsm_level[L].z / float(VSM_PAGES_AXIS);
    float2 plG = clamp((lpG.xy - float2(pivotData.w, sunData.w)) / pwL,
        float2(kVsmInset, kVsmInset), float2(1.0 - kVsmInset, 1.0 - kVsmInset));
    float2 baseS = float2(float(slot % uint(VSM_ATLAS_W_S)), float(slot / uint(VSM_ATLAS_W_S)));
    float occS = g_VsmAtlas.SampleLevel(smp_nofilter, (baseS + plG) / kVsmDimS, 0).r;
    float zHere = 1.0 - (lpG.z - vsm_zparams.x) * vsm_zparams.y;
    if (occS > zHere + max(vsm_zparams.z, 0.0005))
        return 0.0;

    if (dynActive)
    {
        uint slotD = g_VsmDynPageTable[vsmPageIndex(L, page)];
        if (slotD < uint(VSM_MAX_PHYS))
        {
            float2 pl = clamp(luv * float(VSM_PAGES_AXIS) - float2(page),
                float2(kVsmInset, kVsmInset), float2(1.0 - kVsmInset, 1.0 - kVsmInset));
            float2 baseD = float2(float(slotD % uint(VSM_ATLAS_W)), float(slotD / uint(VSM_ATLAS_W)));
            float occD = g_VsmAtlasDyn.SampleLevel(smp_nofilter, (baseD + pl) / kVsmDimD, 0).r;
            float zHereD = 1.0 - (lp.z - vsm_zparams.x) * vsm_zparams.y;
            if (occD > zHereD + max(vsm_zparams.w, 0.0005))
                return 0.0;
        }
    }

    return 1.0;
}

#endif
