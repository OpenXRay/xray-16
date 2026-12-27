#include "stdafx.h"
#include "RTWaterPassSetup.h"
#include "RTEnvironmentSamplingPassSetup.h"
#include "ReSTIRGIPassSetup.h"
#include "ShaderConstants.h"
#include "Layers/xrRender/ClusteredLightManager.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/xrRender_console.h"
#include "xrEngine/IGame_Persistent.h"

extern ENGINE_API int ps_r_rt_max_null_events;
extern ENGINE_API int ps_r_rt_light_rays;
extern ENGINE_API float ps_r_rt_sun_radius;
extern ENGINE_API float ps_r_rt_gi_ray_distance;

namespace xray::render::fg::passes
{
using namespace framegraph;

namespace
{
struct alignas(16) RTWaterCB
{
    Fmatrix invViewProj;
    Fvector4 cameraPos;
    Fvector4 sunDir_intensity;
    Fvector4 sunColor;
    u32 width, height, frameIndex, rtFlags;
    u32 identityStaticCount, terrainBatchCount, skinnedBatchStart, grassBatchStart;
    u32 detailAtlasIndex, diffuseMode, rtLightCount, emissiveCount;
    u32 maxNullEvents, detailMeshBatchStart, staticDetailBatchStart, detailPbrIndex;
    u32 detailBumpIndex, clusterLights, lightRays, pad0;
    float rayDistance, sunAngularRadius, waterRoughness, pad1;
};

struct RTWaterPassData
{
    RenderDevice* device = nullptr;
    RTWaterPassState* state = nullptr;
    RTFrameResources scene;
    VirtualResourceHandle sceneColor;
    VirtualResourceHandle normal;
    VirtualResourceHandle baseColor;
    VirtualResourceHandle waterHitDist;
    VirtualResourceHandle sky;
    VirtualResourceHandle environmentDistribution;
    VirtualResourceHandle lightData;
    VirtualResourceHandle clusterGrid;
    VirtualResourceHandle clusterLightIndexList;
    RTWaterCB cb{};
};

bool EnsureWaterPipeline(RenderDevice* device, RTWaterPassState& state)
{
    if (state.pipeline && state.layout && state.cb)
        return true;
    if (state.attempted)
        return false;
    state.attempted = true;

    auto* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    auto* backend = device ? device->GetBackend() : nullptr;
    if (!nvDevice || !loader || !backend || !backend->GetBindlessLayout())
        return false;

    auto cs = loader->LoadComputeShader("rt_water_reflections");
    if (!cs.handle || !cs.reflection)
    {
        Msg("! [RTWater] Failed to load rt_water_reflections.cs");
        return false;
    }
    auto& cache = GetPassResourceCache();
    state.layout = cache.GetOrCreateBindingLayoutFromReflection(*cs.reflection, nvDevice);
    if (!state.layout)
        return false;
    nvrhi::ComputePipelineDesc desc;
    desc.CS = cs.handle;
    desc.bindingLayouts = { state.layout, backend->GetBindlessLayout() };
    state.pipeline = cache.GetOrCreateComputePipeline("RTWaterReflections", desc, nvDevice);
    state.cb = cache.GetOrCreateVolatileCB("RTWater", "RTWaterParams", sizeof(RTWaterCB), device);
    return state.pipeline && state.layout && state.cb;
}
} // namespace

RTWaterOutput setupRTWaterReflectionPass(
    FrameGraph& fg,
    RenderDevice* device,
    RTAccelStructManager* accelMgr,
    const DefaultOutputLayout& inputs,
    const ClusterLightOutput& clusterLights,
    const SkyEnvironmentFrame& sky,
    const ViewFrame& view,
    RTWaterPassState& state)
{
    RTWaterOutput out{ inputs.albedo, inputs.normal, {} };
    if (!device || !accelMgr || !accelMgr->IsReady() || !inputs.albedo.is_valid() ||
        !inputs.normal.is_valid() || !inputs.baseColor.is_valid() || !sky.cube.is_valid())
        return out;
    if (!EnsureWaterPipeline(device, state))
        return out;

    const auto scene = accelMgr->GetScene();
    if (!scene)
        return out;

    const auto envSampling = setupRTEnvironmentSamplingPass(fg, device, sky.cube);
    if (!envSampling.distribution.is_valid())
        return out;

    auto& lightManager = ClusteredLightManager::Instance();
    const bool clusterListsActive = clusterLights.active &&
        clusterLights.lightData.is_valid() &&
        clusterLights.clusterGrid.is_valid() &&
        clusterLights.lightIndexList.is_valid();

    VirtualResourceHandle lightData = clusterListsActive ? clusterLights.lightData : VirtualResourceHandle{};
    VirtualResourceHandle clusterGrid = clusterListsActive ? clusterLights.clusterGrid : VirtualResourceHandle{};
    VirtualResourceHandle lightIndexList = clusterListsActive ? clusterLights.lightIndexList : VirtualResourceHandle{};
    if (!lightData.is_valid())
    {
        auto* buf = lightManager.GetLightDataBuffer();
        if (!buf)
            return out;
        ResourceDesc d;
        d.type = ResourceDesc::Type::Buffer;
        d.bufferSize = buf->getDesc().byteSize;
        d.structStride = buf->getDesc().structStride;
        d.isTransient = false;
        d.debugName = "RTWater_Lights";
        lightData = fg.ImportBuffer("RTWater_Lights", buf, d);
    }
    if (!clusterGrid.is_valid())
        clusterGrid = lightData;
    if (!lightIndexList.is_valid())
        lightIndexList = lightData;

    ResourceDesc hitDesc;
    hitDesc.type = ResourceDesc::Type::Texture2D;
    hitDesc.width = view.width;
    hitDesc.height = view.height;
    hitDesc.format = nvrhi::Format::R16_FLOAT;
    hitDesc.isUAV = true;
    hitDesc.isTransient = true;
    hitDesc.debugName = "rt_WaterHitDist";
    const auto hitDistHandle = fg.CreateTexture("rt_WaterHitDist", hitDesc);

    const auto& counts = scene->counts;
    SunLightData sun = {};
    GetSunLightData(sun);
    const Fvector sunDir = sun.direction;
    const Fvector sc = sun.color;
    const float sunIntensity = std::max({ sc.x, sc.y, sc.z });
    Fvector sunColor;
    if (sunIntensity > 0.001f)
        sunColor.set(sc.x / sunIntensity, sc.y / sunIntensity, sc.z / sunIntensity);
    else
        sunColor.set(0.0f, 0.0f, 0.0f);

    auto& passData = fg.addCallbackPass<RTWaterPassData>(
        "RT Water Reflections",
        [&](FrameGraph& builder, PassHandle pass, RTWaterPassData& data)
        {
            RenderPassBuilder pb(builder, pass);
            data.device = device;
            data.state = &state;
            data.scene = accelMgr->UseScene(builder, pb);
            data.sceneColor = pb.readWrite(inputs.albedo, ResourceState::UnorderedAccess);
            data.normal = pb.readWrite(inputs.normal, ResourceState::UnorderedAccess);
            data.baseColor = pb.read(inputs.baseColor, ResourceState::ShaderResource);
            data.waterHitDist = pb.write(hitDistHandle, ResourceState::UnorderedAccess);
            data.sky = pb.read(sky.cube, ResourceState::ShaderResource);
            data.environmentDistribution = pb.read(envSampling.distribution, ResourceState::ShaderResource);
            data.lightData = pb.read(lightData, ResourceState::ShaderResource);
            data.clusterGrid = pb.read(clusterGrid, ResourceState::ShaderResource);
            data.clusterLightIndexList = pb.read(lightIndexList, ResourceState::ShaderResource);

            data.cb.invViewProj = view.invViewProj;
            data.cb.cameraPos.set(view.cameraPos.x, view.cameraPos.y, view.cameraPos.z, 1.0f);
            data.cb.sunDir_intensity.set(sunDir.x, sunDir.y, sunDir.z, sunIntensity);
            data.cb.sunColor.set(sunColor.x, sunColor.y, sunColor.z, 1.0f);
            data.cb.width = view.width;
            data.cb.height = view.height;
            data.cb.frameIndex = view.frameIndex;
            data.cb.rtFlags = (ps_r_rt_foliage_opacity >= 1 ? 16u : 0u);
            data.cb.identityStaticCount = counts.identityStatic;
            data.cb.terrainBatchCount = counts.terrain;
            data.cb.skinnedBatchStart = counts.skinned > 0
                ? counts.identityStatic + counts.terrain + counts.transparent + counts.instancedTotal
                : UINT32_MAX;
            data.cb.grassBatchStart = counts.grass > 0
                ? counts.identityStatic + counts.terrain + counts.transparent + counts.instancedTotal + counts.skinned
                : UINT32_MAX;
            data.cb.detailAtlasIndex = scene->detailAtlasIndex;
            data.cb.diffuseMode = static_cast<u32>(ps_fg_pbr_diffuse_mode);
            data.cb.rtLightCount = lightManager.GetLightCount();
            data.cb.emissiveCount = scene->emissiveCount;
            data.cb.maxNullEvents = static_cast<u32>(ps_r_rt_max_null_events);
            data.cb.detailMeshBatchStart = scene->detailMeshBatchStart;
            data.cb.staticDetailBatchStart = scene->staticDetailBatchStart;
            data.cb.detailPbrIndex = scene->detailPbrIndex;
            data.cb.detailBumpIndex = scene->detailBumpIndex;
            data.cb.clusterLights = clusterListsActive ? 1u : 0u;
            data.cb.lightRays = static_cast<u32>(std::clamp(ps_r_rt_light_rays, 0, 2));
            data.cb.rayDistance = std::max(ps_r_rt_gi_ray_distance, 256.0f);
            data.cb.sunAngularRadius = deg2rad(ps_r_rt_sun_radius);
            data.cb.waterRoughness = 0.035f;
        },
        [](const RTWaterPassData& data, const FrameGraph& graph, RenderContext* ctx)
        {
            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            const auto* refl = loader ? loader->GetCachedReflection("rt_water_reflections", ".cs") : nullptr;
            nvrhi::IDevice* nvDevice = data.device ? data.device->GetNVRHIDevice() : nullptr;
            if (!refl || !nvDevice || !data.state->pipeline)
                return;

            const auto scene = RTAccelStructManager::ResolveScene(graph, data.scene);
            auto* skyTex = graph.GetPhysicalTexture(data.sky);
            auto* envDist = graph.GetPhysicalBuffer(data.environmentDistribution);
            auto* lightDataBuf = graph.GetPhysicalBuffer(data.lightData);
            auto* clusterGridBuf = graph.GetPhysicalBuffer(data.clusterGrid);
            auto* clusterIdxBuf = graph.GetPhysicalBuffer(data.clusterLightIndexList);
            auto* staticGlobals = GetPassResourceCache().GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), data.device);
            auto* colorRT = graph.GetPhysicalTexture(data.sceneColor);
            auto* normalRT = graph.GetPhysicalTexture(data.normal);
            auto* baseColorRT = graph.GetPhysicalTexture(data.baseColor);
            auto* hitDistRT = graph.GetPhysicalTexture(data.waterHitDist);
            if (!scene.tlas || !scene.batchInfo || !scene.vertices || !scene.indices || !scene.materials ||
                !scene.terrainMaterials || !scene.variants || !scene.grassMaterials || !scene.emissiveTriangles ||
                !scene.batchTransforms || !scene.emissiveBatchOffsets || !scene.textures ||
                !skyTex || !envDist || !lightDataBuf || !staticGlobals || !colorRT || !normalRT || !baseColorRT || !hitDistRT)
                return;

            nvrhi::ICommandList* cmd = ctx->GetCommandList();
            cmd->writeBuffer(data.state->cb, &data.cb, sizeof(data.cb));

            nvrhi::IBuffer* skinnedVB = scene.skinnedVertices ? scene.skinnedVertices : scene.vertices;
            nvrhi::IBuffer* skinnedIB = scene.skinnedIndices ? scene.skinnedIndices : scene.indices;
            nvrhi::IBuffer* grassVB = scene.grassVertices ? scene.grassVertices : scene.vertices;
            nvrhi::IBuffer* grassIB = scene.grassIndices ? scene.grassIndices : scene.indices;

            BindingSetBuilder bsb(*refl, nvDevice, "RTWater.Reflections");
            bsb.ConstantBuffer("static_globals", staticGlobals);
            bsb.ConstantBuffer("RTWaterParams", data.state->cb);
            bsb.AccelStruct("g_SceneTLAS", scene.tlas);
            bsb.BufferSRV("g_BatchInfo", scene.batchInfo);
            bsb.BufferSRV("g_MegaVB", scene.vertices);
            bsb.BufferSRV("g_MegaIB", scene.indices);
            bsb.BufferSRV("g_SkinnedVB", skinnedVB);
            bsb.BufferSRV("g_SkinnedIB", skinnedIB);
            bsb.BufferSRV("g_GrassVB", grassVB);
            bsb.BufferSRV("g_GrassIB", grassIB);
            bsb.BufferSRV("g_Materials", scene.materials);
            bsb.BufferSRV("g_TerrainMaterials", scene.terrainMaterials);
            bsb.BufferSRV("g_Variants", scene.variants);
            bsb.BufferSRV("g_GrassMaterials", scene.grassMaterials);
            bsb.BufferSRV("g_EmissiveTriangles", scene.emissiveTriangles);
            bsb.BufferSRV("g_RTBatchTransforms", scene.batchTransforms);
            bsb.BufferSRV("g_LightData", lightDataBuf);
            bsb.BufferSRV("g_ClusterGrid", clusterGridBuf ? clusterGridBuf : lightDataBuf);
            bsb.BufferSRV("g_LightIndexList", clusterIdxBuf ? clusterIdxBuf : lightDataBuf);
            bsb.BufferSRV("g_EnvironmentCDF", envDist);
            bsb.Texture("g_Sky", skyTex);
            bsb.Texture("t_BaseColor", baseColorRT);
            bsb.TextureUAV("u_SceneColor", colorRT);
            bsb.TextureUAV("u_Normal", normalRT);
            bsb.TextureUAV("u_WaterHitDist", hitDistRT);

            auto bindingSet = GetPassResourceCache().GetOrCreateBindingSet(bsb.Build(), data.state->layout, nvDevice);
            if (!bindingSet)
                return;

            nvrhi::ComputeState cs;
            cs.pipeline = data.state->pipeline;
            cs.bindings = { bindingSet };
            cs.addBindingSet(scene.textures);
            cmd->setComputeState(cs);
            cmd->dispatch((data.cb.width + 7) / 8, (data.cb.height + 7) / 8, 1);
        });

    out.sceneColor = passData.sceneColor;
    out.normal = passData.normal;
    out.hitDist = passData.waterHitDist;
    return out;
}
}
