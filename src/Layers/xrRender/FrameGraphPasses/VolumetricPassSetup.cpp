#include "stdafx.h"
#include "VolumetricPassSetup.h"
#include "ShaderConstants.h"
#include "Layers/xrRender/ClusteredLightManager.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/RayTracing/RTAccelStructManager.h"
#include "Layers/xrRender/xrRender_console.h"
#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/IRenderBackend.h"
#include "Common/LevelGameDef.h"

namespace xray::render::fg::passes
{
using namespace framegraph;

namespace
{
constexpr u32 kVolZ = 64;
constexpr u32 kVolConstantVersions = 8;

struct alignas(16) VolumetricConstants
{
    u32 gridX = 0;
    u32 gridY = 0;
    u32 gridZ = 0;
    u32 flags = 0;
    float nearZ = 0.25f;
    float farZ = 160.0f;
    float fogDensity = 0.02f;
    float fogHeight = 0.045f;
    u32 frameIndex = 0;
    float cameraMotion = 0.0f;
    float fogStart = 0.0f;
    float time = 0.0f;
    u32 lightCount = 0;
    u32 historyValid = 0;
    u32 modifierCount = 0;
    u32 hasSkyProbes = 0;
    Fmatrix prevViewProj;
    Fmatrix prevView;
    Fmatrix invViewProj;
};
static_assert(sizeof(VolumetricConstants) == 256, "VolumetricParams layout");

struct alignas(16) VolRTConstants
{
    u32 identityStaticCount = 0;
    u32 terrainBatchCount = 0;
    u32 skinnedBatchStart = UINT32_MAX;
    u32 grassBatchStart = UINT32_MAX;
    u32 detailAtlasIndex = 0;
    u32 pad0 = 0;
    u32 pad1 = 0;
    u32 pad2 = 0;
};
static_assert(sizeof(VolRTConstants) == 32, "VolRTParams layout");

nvrhi::TextureHandle CreateVol3D(nvrhi::IDevice* device, u32 x, u32 y, u32 z, const char* name)
{
    nvrhi::TextureDesc desc;
    desc.dimension = nvrhi::TextureDimension::Texture3D;
    desc.width = x;
    desc.height = y;
    desc.depth = z;
    desc.format = nvrhi::Format::RGBA16_FLOAT;
    desc.isUAV = true;
    desc.debugName = name;
    desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
    desc.keepInitialState = true;
    return device->createTexture(desc);
}

ResourceDesc VolImportDesc(nvrhi::ITexture* texture, const char* name)
{
    const nvrhi::TextureDesc& native = texture->getDesc();
    ResourceDesc desc;
    desc.type = ResourceDesc::Type::Texture3D;
    desc.width = native.width;
    desc.height = native.height;
    desc.depth = native.depth;
    desc.format = native.format;
    desc.isUAV = true;
    desc.isTransient = false;
    desc.debugName = name;
    return desc;
}

bool LoadCompute(const char* name, fg::RenderDevice* renderDevice, nvrhi::ComputePipelineHandle& pipeline,
    nvrhi::BindingLayoutHandle& layout, bool withBindless = false)
{
    nvrhi::IDevice* device = renderDevice ? renderDevice->GetNVRHIDevice() : nullptr;
    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!device || !loader)
        return false;
    auto cs = loader->LoadComputeShader(name);
    if (!cs.handle || !cs.reflection)
        return false;
    layout = GetPassResourceCache().GetOrCreateBindingLayoutFromReflection(*cs.reflection, device);
    if (!layout)
        return false;
    nvrhi::ComputePipelineDesc desc;
    desc.CS = cs.handle;
    auto* backend = renderDevice->GetBackend();
    nvrhi::IBindingLayout* bindlessLayout = (withBindless && backend) ? backend->GetBindlessLayout() : nullptr;
    if (bindlessLayout)
        desc.bindingLayouts = { layout, bindlessLayout };
    else
        desc.bindingLayouts = { layout };
    pipeline = GetPassResourceCache().GetOrCreateComputePipeline(name, desc, device);
    return pipeline != nullptr;
}

bool EnsureResources(fg::RenderDevice* device, VolumetricPassState& state, u32 width, u32 height)
{
    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!nvDevice)
        return false;
    const u32 gridX = std::clamp((width + 11u) / 12u, 1u, 128u);
    const u32 gridY = std::clamp((height + 11u) / 12u, 1u, 72u);
    if (state.density && state.gridX == gridX && state.gridY == gridY && state.gridZ == kVolZ)
        return true;
    state.density = CreateVol3D(nvDevice, gridX, gridY, kVolZ, "VolDensity");
    state.scatter = CreateVol3D(nvDevice, gridX, gridY, kVolZ, "VolScatter");
    state.resolved = CreateVol3D(nvDevice, gridX, gridY, kVolZ, "VolResolved");
    state.accum = CreateVol3D(nvDevice, gridX, gridY, kVolZ, "VolAccum");
    state.history = CreateVol3D(nvDevice, gridX, gridY, kVolZ, "VolHistory");
    state.gridX = gridX;
    state.gridY = gridY;
    state.gridZ = kVolZ;
    state.historyValid = false;
    return state.density && state.scatter && state.resolved && state.accum && state.history;
}

bool EnsurePipelines(fg::RenderDevice* device, VolumetricPassState& state)
{
    if (state.injectPipeline && state.compositePipeline)
        return true;
    if (state.pipelinesFailed)
        return false;
    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!nvDevice || !loader)
        return false;
    if (!LoadCompute("vol_inject", device, state.injectPipeline, state.injectLayout, false)
        || !LoadCompute("vol_scatter", device, state.scatterPipeline, state.scatterLayout, true)
        || !LoadCompute("vol_temporal", device, state.temporalPipeline, state.temporalLayout, false)
        || !LoadCompute("vol_accum", device, state.accumPipeline, state.accumLayout, false))
    {
        Msg("! [Volumetric] Failed to initialize compute pipelines");
        state.pipelinesFailed = true;
        return false;
    }
    auto vs = loader->LoadVertexShader("fullscreen");
    auto ps = loader->LoadPixelShader("vol_composite");
    if (!vs.handle || !ps.handle || !vs.reflection || !ps.reflection)
    {
        state.pipelinesFailed = true;
        return false;
    }
    state.compositeLayout = GetPassResourceCache().GetOrCreateBindingLayoutFromReflection(*vs.reflection, *ps.reflection, nvDevice);
    nvrhi::GraphicsPipelineDesc pipe;
    pipe.setVertexShader(vs.handle);
    pipe.setPixelShader(ps.handle);
    pipe.addBindingLayout(state.compositeLayout);
    pipe.setPrimType(nvrhi::PrimitiveType::TriangleList);
    pipe.renderState.blendState.targets[0].setBlendEnable(false);
    pipe.renderState.depthStencilState.setDepthTestEnable(false);
    pipe.renderState.depthStencilState.setDepthWriteEnable(false);
    pipe.renderState.rasterState.setCullMode(nvrhi::RasterCullMode::None);
    nvrhi::FramebufferInfoEx fb;
    fb.addColorFormat(nvrhi::Format::RGBA16_FLOAT);
    state.compositePipeline = GetPassResourceCache().GetOrCreatePipeline("VolComposite", pipe, fb, nvDevice);
    if (!state.compositePipeline)
    {
        Msg("! [Volumetric] Failed to create composite pipeline");
        state.pipelinesFailed = true;
        return false;
    }
    Msg("* [Volumetric] Pipelines initialized");
    return true;
}

bool EnsureRtScatterPipeline(fg::RenderDevice* device, VolumetricPassState& state)
{
    if (state.scatterRtPipeline && state.scatterRtLayout)
        return true;
    if (state.scatterRtAttempted)
        return false;
    state.scatterRtAttempted = true;
    if (!LoadCompute("vol_scatter_rt", device, state.scatterRtPipeline, state.scatterRtLayout, true))
    {
        Msg("! [Volumetric] Failed to load vol_scatter_rt.cs; falling back to VSM scatter");
        return false;
    }
    Msg("* [Volumetric] RT scatter pipeline initialized");
    return true;
}

void DispatchCompute(nvrhi::ICommandList* cmdList, nvrhi::IComputePipeline* pipeline, nvrhi::IBindingLayout* layout,
    BindingSetBuilder& bindings, u32 x, u32 y, u32 z, nvrhi::IBindingSet* bindlessTable = nullptr)
{
    auto bindingSet = GetPassResourceCache().GetOrCreateBindingSet(bindings.Build(), layout, cmdList->getDevice());
    if (!bindingSet)
        return;
    nvrhi::ComputeState cs;
    cs.pipeline = pipeline;
    cs.bindings = { bindingSet };
    if (bindlessTable)
        cs.addBindingSet(bindlessTable);
    cmdList->setComputeState(cs);
    cmdList->dispatch(x, y, z);
}

struct VolPassData
{
    VirtualResourceHandle scene;
    VirtualResourceHandle depth;
    VirtualResourceHandle material;
    VirtualResourceHandle skyProbes;
    VirtualResourceHandle vsmAtlas;
    VirtualResourceHandle vsmPageTable;
    VirtualResourceHandle vsmSlotPivot;
    VirtualResourceHandle vsmSlotSun;
    VirtualResourceHandle vsmDynAtlas;
    VirtualResourceHandle vsmDynTable;
    VirtualResourceHandle localTiles;
    VirtualResourceHandle localStatic;
    VirtualResourceHandle localDyn;
    VirtualResourceHandle localHud;
    VirtualResourceHandle density;
    VirtualResourceHandle scatter;
    VirtualResourceHandle resolved;
    VirtualResourceHandle accum;
    VirtualResourceHandle history;
    VirtualResourceHandle output;
    RTFrameResources rtScene;
    VolRTConstants rtCB = {};
    VolumetricPassState* state = nullptr;
    VolumetricConstants constants;
    VsmParams vsmParams = {};
    float fogScale = 0.0f;
    u32 width = 0;
    u32 height = 0;
    bool hasSkyProbes = false;
    bool hasVsm = false;
    bool hasVsmDyn = false;
    bool hasLights = false;
    bool hasLocalShadows = false;
    bool useRT = false;
};
}

VirtualResourceHandle setupVolumetricPass(
    FrameGraph& fg,
    fg::RenderDevice* device,
    VirtualResourceHandle sceneColor,
    VirtualResourceHandle depth,
    VirtualResourceHandle material,
    VirtualResourceHandle skyProbes,
    const VSMFrame& vsmFrame,
    const VSMState* vsmState,
    bool vsmActive,
    const ClusterLightOutput& clusterLights,
    const LocalShadowOutput& localShadows,
    const ViewFrame& view,
    bool hasSunShafts,
    VolumetricPassState& state,
    fg::RTAccelStructManager* accelMgr)
{
    const bool lightsOn = ps_r_volumetric_lights != 0 && ps_r2_ls_flags.test(R2FLAG_VOLUMETRIC_LIGHTS);
    const bool fogOn = ps_r_volumetric_fog != 0;
    const bool smokeOn = fogOn && ps_r2_ls_flags.test(R3FLAG_VOLUMETRIC_SMOKE);
    if (!lightsOn && !fogOn)
    {
        state.historyValid = false;
        return sceneColor;
    }
    if (!sceneColor.is_valid() || !depth.is_valid() || !material.is_valid())
        return sceneColor;
    if (!EnsureResources(device, state, view.width, view.height) || !EnsurePipelines(device, state))
        return sceneColor;

    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (nvDevice && !state.dummyShadow2D)
    {
        nvrhi::TextureDesc maskDesc;
        maskDesc.width = 1;
        maskDesc.height = 1;
        maskDesc.format = nvrhi::Format::D32;
        maskDesc.debugName = "VolDummyShadow2D";
        maskDesc.initialState = nvrhi::ResourceStates::ShaderResource;
        maskDesc.keepInitialState = true;
        state.dummyShadow2D = nvDevice->createTexture(maskDesc);
        maskDesc.dimension = nvrhi::TextureDimension::Texture2DArray;
        maskDesc.arraySize = 1;
        maskDesc.debugName = "VolDummyShadowArray";
        state.dummyShadowArray = nvDevice->createTexture(maskDesc);

        nvrhi::BufferDesc tileDesc;
        tileDesc.byteSize = 336;
        tileDesc.structStride = 336;
        tileDesc.debugName = "VolDummyShadowTiles";
        tileDesc.initialState = nvrhi::ResourceStates::ShaderResource;
        tileDesc.keepInitialState = true;
        state.dummyShadowTiles = nvDevice->createBuffer(tileDesc);

        nvrhi::BufferDesc u32Desc;
        u32Desc.byteSize = 16;
        u32Desc.structStride = sizeof(u32);
        u32Desc.debugName = "VolDummyUint";
        u32Desc.initialState = nvrhi::ResourceStates::ShaderResource;
        u32Desc.keepInitialState = true;
        state.dummyUintBuffer = nvDevice->createBuffer(u32Desc);

        nvrhi::BufferDesc f4Desc;
        f4Desc.byteSize = sizeof(Fvector4);
        f4Desc.structStride = sizeof(Fvector4);
        f4Desc.debugName = "VolDummyFloat4";
        f4Desc.initialState = nvrhi::ResourceStates::ShaderResource;
        f4Desc.keepInitialState = true;
        state.dummyFloat4Buffer = nvDevice->createBuffer(f4Desc);

        nvrhi::BufferDesc probeDesc;
        probeDesc.byteSize = 48;
        probeDesc.structStride = 48;
        probeDesc.debugName = "VolDummySkyProbes";
        probeDesc.initialState = nvrhi::ResourceStates::ShaderResource;
        probeDesc.keepInitialState = true;
        state.dummySkyProbes = nvDevice->createBuffer(probeDesc);

        nvrhi::BufferDesc modDesc;
        modDesc.byteSize = 32 * 32;
        modDesc.structStride = 32;
        modDesc.debugName = "VolModifiers";
        modDesc.initialState = nvrhi::ResourceStates::ShaderResource;
        modDesc.keepInitialState = true;
        state.modifierBuffer = nvDevice->createBuffer(modDesc);
    }

    const bool useRT = ps_r_rt_volumetrics != 0 && accelMgr && accelMgr->IsReady() && EnsureRtScatterPipeline(device, state);
    const bool canSampleVsm = !useRT && fogOn && vsmActive && vsmState && vsmState->active
        && vsmFrame.atlas.is_valid() && vsmFrame.cache.pageTable.is_valid()
        && vsmFrame.cache.slotPivot.is_valid() && vsmFrame.cache.slotSun.is_valid();
    const bool canSampleVsmDyn = canSampleVsm && vsmState->dynActive
        && vsmFrame.dynAtlas.is_valid() && vsmFrame.dynTable.is_valid();

    VolumetricConstants constants;
    constants.gridX = state.gridX;
    constants.gridY = state.gridY;
    constants.gridZ = state.gridZ;
    constants.flags = (fogOn ? 1u : 0u) | (lightsOn ? 2u : 0u) | (smokeOn ? 4u : 0u)
        | (canSampleVsm ? 8u : 0u) | (canSampleVsmDyn ? 16u : 0u) | (hasSunShafts ? 32u : 0u);
    constants.nearZ = 0.25f;
    float weatherFog = 0.9f;
    float weatherNear = 0.0f;
    float weatherFar = 250.0f;
    float farPlane = 160.0f;
    if (g_pGamePersistent)
    {
        auto& env = g_pGamePersistent->Environment();
        weatherFog = env.CurrentEnv.fog_density;
        weatherNear = env.CurrentEnv.fog_near;
        weatherFar = env.CurrentEnv.fog_far;
        farPlane = std::max(env.CurrentEnv.far_plane, 48.0f);

        CEnvModifier cameraMod;
        cameraMod.fog_density = 0.0f;
        cameraMod.use_flags.zero();
        float modifierPower = 0.0f;
        Fvector camPos = Device.vCameraPosition;
        for (auto& modifier : env.Modifiers)
            modifierPower += cameraMod.sum(modifier, camPos);
        if (cameraMod.use_flags.test(eFogDensity))
        {
            const float modifPower = 1.0f / (modifierPower + 1.0f);
            weatherFog = weatherFog / std::max(modifPower, 1e-4f) - cameraMod.fog_density;
        }
    }
    constants.farZ = std::min(farPlane, 160.0f);
    constants.fogStart = std::max(weatherNear, 0.0f);
    const float fogSpan = std::max(weatherFar - weatherNear, 24.0f);
    const float fogScale = std::max(ps_r_fog_density, 0.0f) * 2.2f / fogSpan;
    constants.fogDensity = std::max(weatherFog, 0.0f) * fogScale;
    constants.fogHeight = 0.045f;
    constants.frameIndex = view.frameIndex;
    float camMotion = 0.0f;
    if (view.hasPrevFrameData)
    {
        Fmatrix invPrev;
        invPrev.invert_44(view.prevView);
        const Fvector prevPos = invPrev.c;
        const Fvector prevDir = { view.prevView._13, view.prevView._23, view.prevView._33 };
        const Fvector curDir = { view.view._13, view.view._23, view.view._33 };
        const float posMove = prevPos.distance_to(view.cameraPos);
        const float rotDot = std::clamp(prevDir.dotproduct(curDir), -1.0f, 1.0f);
        const float rotAngle = acosf(rotDot);
        camMotion = std::clamp(posMove * 2.5f + rotAngle * 12.0f, 0.0f, 1.0f);
    }
    constants.cameraMotion = camMotion;
    constants.time = Device.fTimeGlobal;
    constants.lightCount = (lightsOn && ClusteredLightManager::Instance().GetLightDataBuffer())
        ? ClusteredLightManager::Instance().GetLightCount() : 0u;
    constants.historyValid = (state.historyValid && view.hasPrevFrameData) ? 1u : 0u;
    constants.modifierCount = (fogOn && g_pGamePersistent)
        ? std::min<u32>(u32(g_pGamePersistent->Environment().Modifiers.size()), 32u) : 0u;
    constants.hasSkyProbes = (fogOn && skyProbes.is_valid()) ? 1u : 0u;
    // Use ViewFrame's canonical unjittered matrices (identical in native mode; jitter-free under any temporal upscaler)
    constants.prevViewProj = view.prevUnjitteredViewProj;
    constants.prevView = view.prevView;
    constants.invViewProj = view.unjitteredInvViewProj;

    auto importVol = [&](const char* name, nvrhi::ITexture* texture) {
        return fg.ImportTexture(name, texture, VolImportDesc(texture, name));
    };

    ResourceDesc outDesc;
    outDesc.type = ResourceDesc::Type::Texture2D;
    outDesc.width = view.width;
    outDesc.height = view.height;
    outDesc.format = nvrhi::Format::RGBA16_FLOAT;
    outDesc.isRenderTarget = true;
    outDesc.isUAV = true;
    outDesc.isTransient = true;
    outDesc.debugName = "rt_Volumetric";
    const VirtualResourceHandle output = fg.CreateTexture("rt_Volumetric", outDesc);

    auto& passData = fg.addCallbackPass<VolPassData>(
        "Volumetric",
        [&](FrameGraph& builder, PassHandle passHandle, VolPassData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);
            data.scene = passBuilder.read(sceneColor, ResourceState::ShaderResource);
            data.depth = passBuilder.read(depth, ResourceState::ShaderResource);
            data.material = passBuilder.read(material, ResourceState::ShaderResource);
            data.hasSkyProbes = fogOn && skyProbes.is_valid();
            if (data.hasSkyProbes)
                data.skyProbes = passBuilder.read(skyProbes, ResourceState::ShaderResource);
            data.hasVsm = canSampleVsm;
            data.hasVsmDyn = canSampleVsmDyn;
            if (canSampleVsm)
            {
                data.vsmAtlas = passBuilder.read(vsmFrame.atlas, ResourceState::ShaderResource);
                data.vsmPageTable = passBuilder.read(vsmFrame.cache.pageTable, ResourceState::ShaderResource);
                data.vsmSlotPivot = passBuilder.read(vsmFrame.cache.slotPivot, ResourceState::ShaderResource);
                data.vsmSlotSun = passBuilder.read(vsmFrame.cache.slotSun, ResourceState::ShaderResource);
                data.vsmParams = vsmState->params;
                if (canSampleVsmDyn)
                {
                    data.vsmDynAtlas = passBuilder.read(vsmFrame.dynAtlas, ResourceState::ShaderResource);
                    data.vsmDynTable = passBuilder.read(vsmFrame.dynTable, ResourceState::ShaderResource);
                }
            }
            data.hasLights = lightsOn
                && ClusteredLightManager::Instance().GetLightDataBuffer()
                && ClusteredLightManager::Instance().GetClusterGridBuffer()
                && ClusteredLightManager::Instance().GetLightIndexListBuffer();
            if (lightsOn && clusterLights.active)
            {
                passBuilder.read(clusterLights.lightData, ResourceState::ShaderResource);
                passBuilder.read(clusterLights.clusterGrid, ResourceState::ShaderResource);
                passBuilder.read(clusterLights.lightIndexList, ResourceState::ShaderResource);
            }
            data.hasLocalShadows = !useRT && lightsOn && localShadows.active && localShadows.tiles.is_valid() && localShadows.staticAtlas.is_valid()
                && localShadows.dynAtlas.is_valid();
            if (data.hasLocalShadows)
            {
                data.localTiles = passBuilder.read(localShadows.tiles, ResourceState::ShaderResource);
                data.localStatic = passBuilder.read(localShadows.staticAtlas, ResourceState::ShaderResource);
                data.localDyn = passBuilder.read(localShadows.dynAtlas, ResourceState::ShaderResource);
            }
            data.useRT = useRT;
            if (useRT)
            {
                data.rtScene = accelMgr->UseScene(builder, passBuilder);
                const auto scenePtr = accelMgr->GetScene();
                if (scenePtr)
                {
                    const auto& c = scenePtr->counts;
                    data.rtCB.identityStaticCount = c.identityStatic;
                    data.rtCB.terrainBatchCount = c.terrain;
                    data.rtCB.skinnedBatchStart = c.skinned > 0
                        ? c.identityStatic + c.terrain + c.transparent + c.instancedTotal : UINT32_MAX;
                    data.rtCB.grassBatchStart = c.grass > 0
                        ? c.identityStatic + c.terrain + c.transparent + c.instancedTotal + c.skinned : UINT32_MAX;
                    data.rtCB.detailAtlasIndex = scenePtr->detailAtlasIndex;
                }
            }
            data.density = passBuilder.write(importVol("VolDensity", state.density), ResourceState::UnorderedAccess);
            data.scatter = passBuilder.write(importVol("VolScatter", state.scatter), ResourceState::UnorderedAccess);
            data.resolved = passBuilder.write(importVol("VolResolved", state.resolved), ResourceState::UnorderedAccess);
            data.accum = passBuilder.write(importVol("VolAccum", state.accum), ResourceState::UnorderedAccess);
            data.history = passBuilder.read(importVol("VolHistory", state.history), ResourceState::ShaderResource);
            data.output = passBuilder.write(output, ResourceState::RenderTarget);
            data.state = &state;
            data.constants = constants;
            data.fogScale = fogScale;
            data.width = view.width;
            data.height = view.height;
        },
        [](const VolPassData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto* loader = GEnv.Render->GetShaderLoader();
            if (!cmdList || !loader || !data.state)
                return;
            auto* density = fg.GetPhysicalTexture(data.density);
            auto* scatter = fg.GetPhysicalTexture(data.scatter);
            auto* resolved = fg.GetPhysicalTexture(data.resolved);
            auto* accum = fg.GetPhysicalTexture(data.accum);
            auto* history = fg.GetPhysicalTexture(data.history);
            auto* scene = fg.GetPhysicalTexture(data.scene);
            auto* depth = fg.GetPhysicalTexture(data.depth);
            auto* material = fg.GetPhysicalTexture(data.material);
            auto* output = fg.GetPhysicalTexture(data.output);
            if (!density || !scatter || !resolved || !accum || !history || !scene || !depth || !material || !output)
                return;

            auto& cache = GetPassResourceCache();
            auto* cb = cache.GetOrCreateVolatileCB("Volumetric", "VolumetricParams", sizeof(VolumetricConstants), ctx->GetDevice(), kVolConstantVersions);
            auto* globals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), ctx->GetDevice());
            auto* vsmCB = cache.GetOrCreateVolatileCB("Volumetric", "VsmParams", sizeof(VsmParams), ctx->GetDevice(), kVolConstantVersions);
            if (!cb || !globals || !vsmCB)
                return;
            cmdList->writeBuffer(cb, &data.constants, sizeof(data.constants));
            cmdList->writeBuffer(vsmCB, &data.vsmParams, sizeof(data.vsmParams));

            if (data.state->modifierBuffer && data.constants.modifierCount > 0u)
            {
                struct VolModifierGPU { Fvector4 posRadius; float fogDensity; float power; u32 flags; u32 pad; };
                VolModifierGPU mods[32] = {};
                if (g_pGamePersistent)
                {
                    const auto& src = g_pGamePersistent->Environment().Modifiers;
                    const u32 count = std::min<u32>(u32(src.size()), 32u);
                    for (u32 i = 0; i < count; ++i)
                    {
                        mods[i].posRadius.set(src[i].position.x, src[i].position.y, src[i].position.z, src[i].radius);
                        mods[i].fogDensity = src[i].fog_density * data.fogScale;
                        mods[i].power = src[i].power;
                        mods[i].flags = src[i].use_flags.get();
                    }
                }
                cmdList->writeBuffer(data.state->modifierBuffer, mods, sizeof(mods));
            }

            auto& clm = ClusteredLightManager::Instance();
            auto* backend = ctx->GetDevice() ? ctx->GetDevice()->GetBackend() : nullptr;
            nvrhi::IBindingSet* bindlessTable = backend ? backend->GetBindlessDescriptorTable() : nullptr;
            const u32 gx = (data.constants.gridX + 3u) / 4u;
            const u32 gy = (data.constants.gridY + 3u) / 4u;
            const u32 gz = (data.constants.gridZ + 3u) / 4u;

            if (auto* refl = loader->GetCachedReflection("vol_inject", ".cs"))
            {
                nvrhi::IBuffer* probes = data.hasSkyProbes ? fg.GetPhysicalBuffer(data.skyProbes) : data.state->dummySkyProbes.Get();
                BindingSetBuilder bsb(*refl, cmdList->getDevice(), "VolInject");
                bsb.ConstantBuffer("static_globals", globals).ConstantBuffer("VolumetricParams", cb)
                    .TextureUAV("g_Density", density)
                    .BufferSRV("g_SkyProbes", probes)
                    .BufferSRV("g_VolModifiers", data.state->modifierBuffer.Get())
                    .Texture("g_Depth", depth);
                DispatchCompute(cmdList, data.state->injectPipeline, data.state->injectLayout, bsb, gx, gy, gz);
            }
            if (data.useRT && data.state->scatterRtPipeline && data.state->scatterRtLayout)
            {
                const auto rtBuf = RTAccelStructManager::ResolveScene(fg, data.rtScene);
                auto* rtCB = cache.GetOrCreateVolatileCB("Volumetric", "VolRTParams", sizeof(VolRTConstants), ctx->GetDevice(), kVolConstantVersions);
                if (auto* refl = loader->GetCachedReflection("vol_scatter_rt", ".cs");
                    refl && rtCB && rtBuf.tlas && rtBuf.batchInfo && rtBuf.vertices && rtBuf.indices && rtBuf.materials && rtBuf.textures)
                {
                    cmdList->writeBuffer(rtCB, &data.rtCB, sizeof(data.rtCB));
                    BindingSetBuilder bsb(*refl, cmdList->getDevice(), "VolScatterRT");
                    bsb.ConstantBuffer("static_globals", globals)
                        .ConstantBuffer("VolumetricParams", cb)
                        .ConstantBuffer("VolRTParams", rtCB)
                        .Texture("g_Density", density)
                        .Texture("g_Depth", depth)
                        .AccelStruct("g_SceneTLAS", rtBuf.tlas)
                        .BufferSRV("g_BatchInfo", rtBuf.batchInfo)
                        .BufferSRV("g_MegaVB", rtBuf.vertices)
                        .BufferSRV("g_MegaIB", rtBuf.indices)
                        .BufferSRV("g_Materials", rtBuf.materials)
                        .TextureUAV("g_Scatter", scatter);
                    bsb.BufferSRV("g_LightData", data.hasLights ? clm.GetLightDataBuffer() : nullptr);
                    bsb.BufferSRV("g_ClusterGrid", data.hasLights ? clm.GetClusterGridBuffer() : nullptr);
                    bsb.BufferSRV("g_LightIndexList", data.hasLights ? clm.GetLightIndexListBuffer() : nullptr);
                    DispatchCompute(cmdList, data.state->scatterRtPipeline, data.state->scatterRtLayout, bsb, gx, gy, gz, rtBuf.textures);
                }
            }
            else if (auto* refl = loader->GetCachedReflection("vol_scatter", ".cs"))
            {
                BindingSetBuilder bsb(*refl, cmdList->getDevice(), "VolScatter");
                bsb.ConstantBuffer("static_globals", globals)
                    .ConstantBuffer("VolumetricParams", cb)
                    .ConstantBuffer("VsmParams", vsmCB)
                    .Texture("g_Density", density)
                    .Texture("g_Depth", depth)
                    .TextureUAV("g_Scatter", scatter);
                bsb.BufferSRV("g_LightData", data.hasLights ? clm.GetLightDataBuffer() : nullptr);
                bsb.BufferSRV("g_ClusterGrid", data.hasLights ? clm.GetClusterGridBuffer() : nullptr);
                bsb.BufferSRV("g_LightIndexList", data.hasLights ? clm.GetLightIndexListBuffer() : nullptr);
                nvrhi::IBuffer* tiles = data.hasLocalShadows ? fg.GetPhysicalBuffer(data.localTiles) : data.state->dummyShadowTiles.Get();
                nvrhi::ITexture* staticAtlas = data.hasLocalShadows ? fg.GetPhysicalTexture(data.localStatic) : data.state->dummyShadowArray.Get();
                nvrhi::ITexture* dynAtlas = data.hasLocalShadows ? fg.GetPhysicalTexture(data.localDyn) : data.state->dummyShadowArray.Get();
                bsb.BufferSRV("g_LocalShadowTiles", tiles);
                bsb.Texture("g_LocalShadowStatic", staticAtlas);
                bsb.Texture("g_LocalShadowDyn", dynAtlas);

                nvrhi::ITexture* vsmAtlas = data.hasVsm ? fg.GetPhysicalTexture(data.vsmAtlas) : data.state->dummyShadow2D.Get();
                nvrhi::IBuffer* vsmPageTable = data.hasVsm ? fg.GetPhysicalBuffer(data.vsmPageTable) : data.state->dummyUintBuffer.Get();
                nvrhi::IBuffer* vsmSlotPivot = data.hasVsm ? fg.GetPhysicalBuffer(data.vsmSlotPivot) : data.state->dummyFloat4Buffer.Get();
                nvrhi::IBuffer* vsmSlotSun = data.hasVsm ? fg.GetPhysicalBuffer(data.vsmSlotSun) : data.state->dummyFloat4Buffer.Get();
                nvrhi::ITexture* vsmDynAtlas = data.hasVsmDyn ? fg.GetPhysicalTexture(data.vsmDynAtlas) : data.state->dummyShadow2D.Get();
                nvrhi::IBuffer* vsmDynTable = data.hasVsmDyn ? fg.GetPhysicalBuffer(data.vsmDynTable) : data.state->dummyUintBuffer.Get();
                bsb.Texture("g_VsmAtlas", vsmAtlas);
                bsb.BufferSRV("g_VsmPageTable", vsmPageTable);
                bsb.BufferSRV("g_VsmSlotPivot", vsmSlotPivot);
                bsb.BufferSRV("g_VsmSlotSun", vsmSlotSun);
                bsb.Texture("g_VsmAtlasDyn", vsmDynAtlas);
                bsb.BufferSRV("g_VsmDynPageTable", vsmDynTable);

                DispatchCompute(cmdList, data.state->scatterPipeline, data.state->scatterLayout, bsb, gx, gy, gz, bindlessTable);
            }
            if (auto* refl = loader->GetCachedReflection("vol_temporal", ".cs"))
            {
                BindingSetBuilder bsb(*refl, cmdList->getDevice(), "VolTemporal");
                bsb.ConstantBuffer("static_globals", globals).ConstantBuffer("VolumetricParams", cb)
                    .Texture("g_Scatter", scatter).Texture("g_History", history).TextureUAV("g_Resolved", resolved);
                DispatchCompute(cmdList, data.state->temporalPipeline, data.state->temporalLayout, bsb, gx, gy, gz);
            }
            if (auto* refl = loader->GetCachedReflection("vol_accum", ".cs"))
            {
                BindingSetBuilder bsb(*refl, cmdList->getDevice(), "VolAccum");
                bsb.ConstantBuffer("VolumetricParams", cb)
                    .Texture("g_Resolved", resolved).TextureUAV("g_Accum", accum);
                DispatchCompute(cmdList, data.state->accumPipeline, data.state->accumLayout, bsb,
                    (data.constants.gridX + 7u) / 8u, (data.constants.gridY + 7u) / 8u, 1);
            }

            auto* vsRefl = loader->GetCachedReflection("fullscreen", ".vs");
            auto* psRefl = loader->GetCachedReflection("vol_composite", ".ps");
            if (vsRefl && psRefl && data.state->compositePipeline)
            {
                BindingSetBuilder bsb(*vsRefl, *psRefl, cmdList->getDevice(), "VolComposite");
                bsb.ConstantBuffer("static_globals", globals).ConstantBuffer("VolumetricParams", cb)
                    .Texture("g_Scene", scene).Texture("g_Depth", depth).Texture("g_Material", material).Texture("g_Accum", accum);
                auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), data.state->compositeLayout, cmdList->getDevice());
                nvrhi::FramebufferDesc fbDesc;
                fbDesc.addColorAttachment(output);
                auto framebuffer = cache.GetOrCreateFramebuffer(fbDesc, cmdList->getDevice());
                nvrhi::GraphicsState gs;
                gs.pipeline = data.state->compositePipeline;
                gs.framebuffer = framebuffer;
                gs.viewport.addViewportAndScissorRect(nvrhi::Viewport(float(data.width), float(data.height)));
                gs.addBindingSet(bindingSet);
                cmdList->setGraphicsState(gs);
                cmdList->draw(nvrhi::DrawArguments().setVertexCount(3));
            }

            std::swap(data.state->history, data.state->resolved);
            data.state->historyValid = true;
        });

    return passData.output;
}

}
