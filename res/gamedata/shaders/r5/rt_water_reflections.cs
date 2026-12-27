#define SM_6_0
#define RTGI_FAST_TRACE 1
#define BINDLESS_NO_IMPLICIT_GRAD
#include "bindless_common.h"
#include "rt_shading.h"

cbuffer RTWaterParams
{
    float4x4 g_InvViewProj;
    float4 g_CameraPos;
    float4 g_SunDir_Intensity;
    float4 g_SunColor;
    uint g_Width, g_Height, g_FrameIndex, g_RtFlags;
    uint g_IdentityStaticCount, g_TerrainBatchCount, g_SkinnedBatchStart, g_GrassBatchStart;
    uint g_DetailAtlasIndex, g_DiffuseMode, g_RTLightCount, g_EmissiveCount;
    uint g_MaxNullEvents, g_DetailMeshBatchStart, g_StaticDetailBatchStart, g_DetailPbrIndex;
    uint g_DetailBumpIndex, g_ClusterLights, g_LightRays, g_Pad0;
    float g_RayDistance, g_SunAngularRadius, g_WaterRoughness, g_Pad1;
};

RWTexture2D<float4> u_SceneColor;
RWTexture2D<float4> u_Normal;
Texture2D<float4> t_BaseColor;
RWTexture2D<float> u_WaterHitDist;

float3 ReconstructViewRayDir(uint2 pixel)
{
    float2 uv = (float2(pixel) + 0.5) / float2(max(g_Width, 1u), max(g_Height, 1u));
    float4 clipNear = float4(uv * 2.0 - 1.0, 1.0, 1.0);
    float4 clipFar  = float4(uv * 2.0 - 1.0, 0.1, 1.0);
    clipNear.y = -clipNear.y;
    clipFar.y  = -clipFar.y;
    float4 wNear = mul(g_InvViewProj, clipNear);
    float4 wFar  = mul(g_InvViewProj, clipFar);
    float3 pNear = wNear.xyz / wNear.w;
    float3 pFar  = wFar.xyz / wFar.w;
    return normalize(pFar - pNear);
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint2 pixel = dtid.xy;
    if (pixel.x >= g_Width || pixel.y >= g_Height)
        return;

    float4 normalData = u_Normal[pixel];
    // Non-water pixels have non-negative normal.w (roughness >= 0). Instant early-out.
    if (!isfinite(normalData.w) || normalData.w >= -0.001)
    {
        u_WaterHitDist[pixel] = 0.0;
        return;
    }

    float waterDist = -normalData.w;
    float3 Nw = dot(normalData.xyz, normalData.xyz) >= 0.01 ? normalize(normalData.xyz) : float3(0.0, 1.0, 0.0);
    float reflWeight = saturate(t_BaseColor.Load(int3(pixel, 0)).a);
    float roughness = clamp(g_WaterRoughness, 0.015, 0.25);

    // Restore clean positive roughness in G-buffer normal for downstream passes (DLSS-RR, post)
    u_Normal[pixel] = float4(Nw, roughness);

    if (reflWeight <= 0.001)
    {
        u_WaterHitDist[pixel] = 0.0;
        return;
    }

    float3 viewDir = ReconstructViewRayDir(pixel);
    float3 waterPos = g_CameraPos.xyz + viewDir * waterDist;

    // Dampen high-frequency wave normal tilt at far distance so grazing reflections don't dip into riverbed
    float distFlatten = smoothstep(35.0, 200.0, waterDist) * 0.65;
    float3 NwRefl = normalize(lerp(Nw, float3(0.0, 1.0, 0.0), distFlatten));

    uint rng = pcg_hash(pixel.x + pixel.y * 1973u + g_FrameIndex * 26699u + 7919u);

    // Subtle GGX perturbation for natural water surface gloss (attenuated at distance to prevent shimmer)
    float3 reflDir = reflect(viewDir, NwRefl);
    float effectiveRoughness = lerp(roughness, 0.015, smoothstep(30.0, 160.0, waterDist));
    if (effectiveRoughness > 0.02)
    {
        float3 up = abs(NwRefl.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        float3 T = normalize(cross(up, NwRefl));
        float3 B = cross(NwRefl, T);
        float alpha = effectiveRoughness * effectiveRoughness;
        float u1 = rand_float(rng);
        float u2 = rand_float(rng);
        float phi = 6.2831853 * u1;
        float cosTheta = sqrt(saturate((1.0 - u2) / max(1.0 + (alpha * alpha - 1.0) * u2, 1e-5)));
        float sinTheta = sqrt(saturate(1.0 - cosTheta * cosTheta));
        float3 H = normalize(T * (cos(phi) * sinTheta) + B * (sin(phi) * sinTheta) + NwRefl * cosTheta);
        float3 ggxDir = reflect(viewDir, H);
        if (dot(ggxDir, float3(0.0, 1.0, 0.0)) > 0.01)
            reflDir = normalize(ggxDir);
    }
    if (reflDir.y < 0.01)
        reflDir = normalize(float3(reflDir.x, max(reflDir.y, 0.01), reflDir.z));

    RTSceneParams scene = RTBuildSceneParams(g_IdentityStaticCount, g_TerrainBatchCount,
        g_SkinnedBatchStart, g_GrassBatchStart, g_DetailAtlasIndex, g_RTLightCount,
        g_DiffuseMode, g_SunDir_Intensity, g_SunColor, g_EmissiveCount,
        g_MaxNullEvents, g_SunAngularRadius);
    scene.detailMeshBatchStart = g_DetailMeshBatchStart;
    scene.staticDetailBatchStart = g_StaticDetailBatchStart;
    scene.detailPbrIndex = g_DetailPbrIndex;
    scene.detailBumpIndex = g_DetailBumpIndex;
    scene.rayDistance = max(g_RayDistance, 256.0);
    scene.rayMask = RT_RAY_MASK_WORLD;
    scene.clusterLights = g_ClusterLights;
    scene.clusterPixel = pixel;
    scene.lightRays = g_LightRays;
    scene.stochasticFoliage = (g_RtFlags & 16u) != 0u;
    scene.ignoreWater = true;

    // Distance-scaled vertical offset compensates for fp16 quantization of waterDist at far distances
    // so distant reflection rays never start below the water plane or self-intersect the riverbed.
    float originBias = max(0.06, waterDist * 0.003);
    float3 origin = waterPos + float3(0.0, originBias, 0.0);
    float coneWidth = waterDist * 0.002;
    float coneSpread = max(effectiveRoughness * effectiveRoughness, 0.002);

    RTSceneTrace trace = RTTraceRay(scene, origin, reflDir, scene.rayDistance, false, rng,
        coneWidth, coneSpread, origin, 1.0, true, RT_RAY_MASK_WORLD);

    float3 skyDir = float3(reflDir.x, max(reflDir.y, 0.02), reflDir.z);
    float3 sky = SampleRTSky(skyDir);
    if (!all(isfinite(sky)))
        sky = 0.0;
    sky = max(sky, 0.0);

    float3 reflRadiance = trace.emissive;
    float hitDist = scene.rayDistance;

    if (trace.hit)
    {
        hitDist = max(trace.t, 0.05);
        float3 hitPos = origin + reflDir * trace.t;
        RTHitGeometry geo = RTFetchHitGeometry(scene, trace, reflDir);
        RTHitSurface hit = RTResolveHitSurfaceFast(scene, trace, geo);
        if (all(isfinite(hit.surface.albedo)))
        {
            RTDirectTerms direct = RTDirectLightingTerms(scene, hit.surface, hitPos, geo.geoNormal, -reflDir,
                coneWidth + coneSpread * trace.t, coneSpread, true, rng, false, false);
            float3 ambientBounce = hit.surface.albedo * (1.0 - hit.surface.metallic)
                * SampleRTSky(geo.normal) * 0.35;
            float3 hitRadiance = max(hit.surface.emissive + direct.diffuse + direct.specular + ambientBounce, 0.0);
            // Apply atmospheric fog and smooth distance fade to sky so distant reflections never pop or flicker
            if (fog_params.w >= 0.5)
            {
                float fogRange = max(fog_params.y - fog_params.x, 1e-3);
                float fogFactor = saturate((waterDist + trace.t - fog_params.x) / fogRange) * max(fog_params.z, 0.0);
                hitRadiance = lerp(hitRadiance, fog_color.rgb, saturate(fogFactor));
            }
            float farFade = smoothstep(scene.rayDistance * 0.78, scene.rayDistance, trace.t);
            hitRadiance = lerp(hitRadiance, sky, farFade);
            if (all(isfinite(hitRadiance)))
                reflRadiance += trace.transmittance * hitRadiance;
        }
    }
    else
    {
        reflRadiance += trace.transmittance * sky;
    }

    reflRadiance = clamp(reflRadiance, 0.0, 65500.0);
    float4 cur = u_SceneColor[pixel];
    if (!all(isfinite(cur.rgb)))
        cur.rgb = 0.0;
    u_SceneColor[pixel] = float4(cur.rgb + reflRadiance * reflWeight, cur.a);
    u_WaterHitDist[pixel] = hitDist;
}
