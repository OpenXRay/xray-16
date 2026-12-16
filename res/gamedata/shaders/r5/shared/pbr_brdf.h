#ifndef PBR_BRDF_H
#define PBR_BRDF_H

#include "shared/shading_class.h"

static const float PI = 3.14159265359f;
static const float LOG2_E = 1.44269504089f;
static const float MIN_ROUGHNESS = 0.04f;
static const float DIELECTRIC_F0 = 0.04f;

float D_GGX(float NdotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH2 = NdotH * NdotH;

    float denom = max(1.0f - NdotH2, 0.0f) + NdotH2 * a2;
    denom = PI * denom * denom;

    return a2 / max(denom, 1e-12f);
}

float G_SchlickGGX(float NdotV, float roughness)
{
    float r = roughness + 1.0f;
    float k = (r * r) / 8.0f;

    return NdotV / (NdotV * (1.0f - k) + k);
}

float G_Smith(float NdotV, float NdotL, float roughness)
{
    float ggx1 = G_SchlickGGX(NdotV, roughness);
    float ggx2 = G_SchlickGGX(NdotL, roughness);
    return ggx1 * ggx2;
}

float G1_SmithGGX(float NdotX, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;

    return 2.0f * NdotX / max(NdotX + sqrt(a2 + (1.0f - a2) * NdotX * NdotX), 1e-6f);
}

float3 F_Schlick(float cosTheta, float3 F0)
{
    return F0 + (1.0f - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

float3 F_SchlickRoughness(float cosTheta, float3 F0, float roughness)
{
    float3 oneMinusRoughness = 1.0f - roughness;
    return F0 + (max(oneMinusRoughness, F0) - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

float3 CookTorranceSpecular(
    float NdotH,
    float NdotV,
    float NdotL,
    float HdotV,
    float roughness,
    float3 F0)
{
    float D = D_GGX(NdotH, roughness);
    float G = G_Smith(NdotV, NdotL, roughness);
    float3 F = F_Schlick(HdotV, F0);

    float3 numerator = D * G * F;
    float denominator = 4.0f * max(NdotV, 0.001f) * max(NdotL, 0.001f);

    return numerator / denominator;
}

float3 CalculateF0(float3 albedo, float metallic)
{
    return lerp(DIELECTRIC_F0, albedo, metallic);
}

float3 EnvBRDFApprox(float3 F0, float roughness, float NdotV)
{
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28f * NdotV)) * r.x + r.y;
    float2 AB = float2(-1.04f, 1.04f) * a004 + r.zw;
    return F0 * AB.x + AB.y;
}

float LambertianDiffuse()
{
    return 1.0f / PI;
}

float DisneyDiffuse(float NdotV, float NdotL, float LdotH, float roughness)
{
    float fd90 = 0.5f + 2.0f * LdotH * LdotH * roughness;
    float lightScatter = 1.0f + (fd90 - 1.0f) * pow(saturate(1.0f - NdotL), 5.0f);
    float viewScatter = 1.0f + (fd90 - 1.0f) * pow(saturate(1.0f - NdotV), 5.0f);
    return lightScatter * viewScatter / PI;
}

float DirectionalAlbedo(float NdotV, float roughness)
{
    float mu = saturate(NdotV), r = saturate(roughness), om = 1.0f - mu;
    float loss = r * r * (1.0953f - 0.9411f * mu + r * (-0.4450f + 1.0261f * mu) - 0.3005f * om * om);
    return clamp(1.0f - loss, 0.05f, 1.0f);
}

float3 MultiscatterCompensation(float3 F0, float NdotV, float NdotL, float roughness)
{
    float Eo = DirectionalAlbedo(NdotV, roughness), Ei = DirectionalAlbedo(NdotL, roughness);
    float r = saturate(roughness);
    // Exact cosine-weighted hemisphere integral 2 * int_0^1 mu * DirectionalAlbedo(mu, r) dmu.
    float Eavg = clamp(1.0f - r * r * (0.4178f + 0.2391f * r), 0.05f, 1.0f);
    float oneMinusEavg = 1.0f - Eavg;
    if (oneMinusEavg <= 1e-5f)
        return 0.0f;
    float fms = (1.0f - Eo) * (1.0f - Ei) / (PI * oneMinusEavg);
    float3 Favg = F0 + (1.0f - F0) * (1.0f / 21.0f);
    return fms * (Favg * Favg * Eavg) / max(1.0f - Favg * oneMinusEavg, 1e-4f);
}

struct PBRDirectTerms
{
    float3 diffuse;
    float3 specular;
};

PBRDirectTerms PBRDirectLightingTerms(
    float3 albedo,
    float3 N,
    float3 V,
    float3 L,
    float3 lightColor,
    float metallic,
    float roughness,
    uint diffuseMode)
{
    roughness = max(roughness, MIN_ROUGHNESS);

    float3 H = normalize(V + L);

    float NdotL = max(dot(N, L), 0.0f);
    float NdotV = max(dot(N, V), 0.0f);
    float NdotH = max(dot(N, H), 0.0f);
    float HdotV = max(dot(H, V), 0.0f);
    float LdotH = max(dot(L, H), 0.0f);

    float3 F0 = CalculateF0(albedo, metallic);

    float3 specular = CookTorranceSpecular(NdotH, NdotV, NdotL, HdotV, roughness, F0);
    specular += MultiscatterCompensation(F0, NdotV, NdotL, roughness);

    float fd = (diffuseMode == 1)
        ? LambertianDiffuse()
        : DisneyDiffuse(NdotV, NdotL, LdotH, roughness);

    float3 F = F_Schlick(HdotV, F0);
    float3 kD = (1.0f - F) * (1.0f - metallic);
    float3 diffuse = kD * albedo * fd;

    PBRDirectTerms terms;
    terms.diffuse = diffuse * lightColor * NdotL;
    terms.specular = specular * lightColor * NdotL;
    return terms;
}

float3 PBRDirectLighting(
    float3 albedo,
    float3 N,
    float3 V,
    float3 L,
    float3 lightColor,
    float metallic,
    float roughness,
    uint diffuseMode)
{
    PBRDirectTerms terms = PBRDirectLightingTerms(albedo, N, V, L, lightColor, metallic, roughness, diffuseMode);
    return terms.diffuse + terms.specular;
}

float RoughnessWithVariance(float roughness, float variance)
{
    float a2 = roughness * roughness * roughness * roughness + variance;
    return sqrt(sqrt(saturate(a2)));
}

float FoliageTransmission(float3 N, float3 V, float3 L, float forward)
{
    const float wrap = 0.5f;
    float wrapNoL = saturate((-dot(N, L) + wrap) / ((1.0f + wrap) * (1.0f + wrap)));
    float VoL = saturate(-dot(V, L));
    const float a2 = 0.36f;
    float d = (VoL * a2 - VoL) * VoL + 1.0f;
    return wrapNoL * lerp(1.0f / PI, a2 / (PI * d * d), forward);
}

float FoliageTransmittance(float thickness, float sigma)
{
    float e = exp2(-thickness * sigma * (LOG2_E / 3.0f));
    return 0.25f * e * (e * e + 3.0f);
}

float3 PBRAmbient(
    float3 albedo,
    float3 N,
    float3 V,
    float metallic,
    float roughness,
    float ao,
    float3 ambientColor)
{
    float3 F0 = CalculateF0(albedo, metallic);
    float NdotV = max(dot(N, V), 0.0f);
    float3 F = F_SchlickRoughness(NdotV, F0, roughness);

    float3 kD = (1.0f - F) * (1.0f - metallic);
    float3 diffuseAmbient = kD * albedo * ambientColor;

    float3 specularAmbient = F * ambientColor * 0.3f;

    return (diffuseAmbient + specularAmbient) * ao;
}

#endif
