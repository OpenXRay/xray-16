#include "stdafx.h"
#include "FxaaPassSetup.h"
#include "ShaderConstants.h"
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

namespace xray::render::fg::passes
{
using namespace framegraph;

namespace
{
struct FxaaConstants { Fvector2 invSize; Fvector2 pad; };

struct alignas(16) SunShaftRaymarchConstants
{
    float intensity = 0.0f;
    float maxRayDist = 140.0f;
    u32 sampleCount = 24;
    u32 flags = 0;
    u32 frameIndex = 0;
    u32 historyValid = 0;
    Fvector2 halfInvSize = { 0.0f, 0.0f };
    Fmatrix invViewProj;
    Fmatrix prevViewProj;
};
static_assert(sizeof(SunShaftRaymarchConstants) == 160, "SunShaftParams layout");

struct alignas(16) SunShaftCompositeConstants
{
    Fvector2 halfInvSize;
    float maxRayDist = 140.0f;
    float pad = 0.0f;
};
static_assert(sizeof(SunShaftCompositeConstants) == 16, "SunShaftCompositeParams layout");

bool CreateFullscreenPipeline(nvrhi::IDevice* device, const char* psName, const char* pipeName,
    nvrhi::GraphicsPipelineHandle& outPipeline, nvrhi::BindingLayoutHandle& outLayout)
{
    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!device || !loader)
        return false;
    auto vs = loader->LoadVertexShader("fullscreen");
    auto ps = loader->LoadPixelShader(psName);
    if (!vs.handle || !ps.handle || !vs.reflection || !ps.reflection)
        return false;
    outLayout = GetPassResourceCache().GetOrCreateBindingLayoutFromReflection(*vs.reflection, *ps.reflection, device);
    if (!outLayout)
        return false;
    nvrhi::GraphicsPipelineDesc pipe;
    pipe.setVertexShader(vs.handle);
    pipe.setPixelShader(ps.handle);
    pipe.addBindingLayout(outLayout);
    pipe.setPrimType(nvrhi::PrimitiveType::TriangleList);
    pipe.renderState.blendState.targets[0].setBlendEnable(false);
    pipe.renderState.depthStencilState.setDepthTestEnable(false);
    pipe.renderState.depthStencilState.setDepthWriteEnable(false);
    pipe.renderState.rasterState.setCullMode(nvrhi::RasterCullMode::None);
    nvrhi::FramebufferInfoEx fb;
    fb.addColorFormat(nvrhi::Format::RGBA16_FLOAT);
    outPipeline = GetPassResourceCache().GetOrCreatePipeline(pipeName, pipe, fb, device);
    return outPipeline && outLayout;
}

bool EnsureFxaaPipeline(nvrhi::IDevice* device, FxaaPassState& state)
{
    if (state.pipeline && state.bindingLayout)
        return true;
    if (state.initialized)
        return false;
    state.initialized = true;
    return CreateFullscreenPipeline(device, "fxaa", "FXAA", state.pipeline, state.bindingLayout);
}

bool EnsureSunShaftPipelines(nvrhi::IDevice* device, SunShaftPassState& state)
{
    if (state.raymarchPipeline && state.compositePipeline)
        return true;
    if (state.initialized)
        return false;
    state.initialized = true;
    if (!CreateFullscreenPipeline(device, "sunshafts", "SunShaftsRaymarch", state.raymarchPipeline, state.raymarchLayout))
    {
        Msg("! [SunShafts] Failed to create raymarch pipeline");
        return false;
    }
    if (!CreateFullscreenPipeline(device, "sunshafts_composite", "SunShaftsComposite", state.compositePipeline, state.compositeLayout))
    {
        Msg("! [SunShafts] Failed to create composite pipeline");
        return false;
    }
    Msg("* [SunShafts] Pipelines initialized");

    if (device && !state.dummyShadow2D)
    {
        nvrhi::TextureDesc texDesc;
        texDesc.width = 1;
        texDesc.height = 1;
        texDesc.format = nvrhi::Format::D32;
        texDesc.debugName = "SunShaftDummyShadow2D";
        texDesc.initialState = nvrhi::ResourceStates::ShaderResource;
        texDesc.keepInitialState = true;
        state.dummyShadow2D = device->createTexture(texDesc);

        nvrhi::BufferDesc u32Desc;
        u32Desc.byteSize = 16;
        u32Desc.structStride = sizeof(u32);
        u32Desc.debugName = "SunShaftDummyUint";
        u32Desc.initialState = nvrhi::ResourceStates::ShaderResource;
        u32Desc.keepInitialState = true;
        state.dummyUintBuffer = device->createBuffer(u32Desc);

        nvrhi::BufferDesc f4Desc;
        f4Desc.byteSize = sizeof(Fvector4);
        f4Desc.structStride = sizeof(Fvector4);
        f4Desc.debugName = "SunShaftDummyFloat4";
        f4Desc.initialState = nvrhi::ResourceStates::ShaderResource;
        f4Desc.keepInitialState = true;
        state.dummyFloat4Buffer = device->createBuffer(f4Desc);
    }
    return true;
}

struct alignas(16) RTSunShaftConstants
{
    float intensity;
    float maxRayDist;
    u32 sampleCount;
    u32 flags;
    u32 frameIndex;
    u32 historyValid;
    Fvector2 halfInvSize;
    Fmatrix invViewProj;
    Fmatrix prevViewProj;
    u32 halfW;
    u32 halfH;
    u32 identityStaticCount;
    u32 terrainBatchCount;
    u32 skinnedBatchStart;
    u32 grassBatchStart;
    u32 detailAtlasIndex;
    u32 pad0;
};

bool EnsureRtSunShaftPipeline(fg::RenderDevice* device, SunShaftPassState& state)
{
    if (state.rtRaymarchPipeline && state.rtRaymarchLayout)
        return true;
    if (state.rtAttempted)
        return false;
    state.rtAttempted = true;
    auto* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    auto* backend = device ? device->GetBackend() : nullptr;
    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!nvDevice || !backend || !backend->GetBindlessLayout() || !loader)
        return false;
    auto cs = loader->LoadComputeShader("rt_sunshafts");
    if (!cs.handle || !cs.reflection)
    {
        Msg("! [SunShafts] Failed to load rt_sunshafts.cs; falling back to VSM");
        return false;
    }
    auto& cache = GetPassResourceCache();
    state.rtRaymarchLayout = cache.GetOrCreateBindingLayoutFromReflection(*cs.reflection, nvDevice);
    if (!state.rtRaymarchLayout)
        return false;
    nvrhi::ComputePipelineDesc desc;
    desc.CS = cs.handle;
    desc.bindingLayouts = { state.rtRaymarchLayout, backend->GetBindlessLayout() };
    state.rtRaymarchPipeline = cache.GetOrCreateComputePipeline("RTSunShafts", desc, nvDevice);
    if (state.rtRaymarchPipeline)
        Msg("* [SunShafts] RT compute pipeline initialized");
    return state.rtRaymarchPipeline != nullptr;
}

VirtualResourceHandle MakeTarget(FrameGraph& fg, const char* name, u32 width, u32 height)
{
    ResourceDesc desc;
    desc.type = ResourceDesc::Type::Texture2D;
    desc.width = width;
    desc.height = height;
    desc.format = nvrhi::Format::RGBA16_FLOAT;
    desc.isRenderTarget = true;
    desc.isUAV = true;
    desc.isTransient = true;
    desc.debugName = name;
    return fg.CreateTexture(name, desc);
}
}

VirtualResourceHandle setupFxaaPass(FrameGraph& fg, fg::RenderDevice* device, VirtualResourceHandle sceneColor,
    u32 width, u32 height, FxaaPassState& state)
{
    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!sceneColor.is_valid() || !EnsureFxaaPipeline(nvDevice, state))
        return sceneColor;
    const VirtualResourceHandle output = MakeTarget(fg, "rt_FXAA", width, height);
    struct Data { VirtualResourceHandle scene, output; u32 w, h; FxaaPassState* state; };
    auto& pass = fg.addCallbackPass<Data>("FXAA",
        [sceneColor, output, width, height, &state](FrameGraph& builder, PassHandle ph, Data& data) {
            RenderPassBuilder b(builder, ph);
            data.scene = b.read(sceneColor, ResourceState::ShaderResource);
            data.output = b.write(output, ResourceState::RenderTarget);
            data.w = width; data.h = height; data.state = &state;
        },
        [](const Data& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* scene = fg.GetPhysicalTexture(data.scene);
            auto* out = fg.GetPhysicalTexture(data.output);
            auto* loader = GEnv.Render->GetShaderLoader();
            if (!cmd || !scene || !out || !loader) return;
            auto* vs = loader->GetCachedReflection("fullscreen", ".vs");
            auto* ps = loader->GetCachedReflection("fxaa", ".ps");
            if (!vs || !ps) return;
            FxaaConstants cbv;
            cbv.invSize.set(1.0f / float(data.w), 1.0f / float(data.h));
            cbv.pad.set(0, 0);
            auto* cb = GetPassResourceCache().GetOrCreateVolatileCB("FXAA", "FxaaParams", sizeof(cbv), ctx->GetDevice());
            cmd->writeBuffer(cb, &cbv, sizeof(cbv));
            BindingSetBuilder bsb(*vs, *ps, cmd->getDevice(), "FXAA");
            bsb.ConstantBuffer("FxaaParams", cb).Texture("t_Scene", scene);
            auto binding = GetPassResourceCache().GetOrCreateBindingSet(bsb.Build(), data.state->bindingLayout, cmd->getDevice());
            nvrhi::FramebufferDesc fb; fb.addColorAttachment(out);
            nvrhi::GraphicsState gs;
            gs.pipeline = data.state->pipeline;
            gs.framebuffer = GetPassResourceCache().GetOrCreateFramebuffer(fb, cmd->getDevice());
            gs.viewport.addViewportAndScissorRect(nvrhi::Viewport(float(data.w), float(data.h)));
            gs.addBindingSet(binding);
            cmd->setGraphicsState(gs);
            cmd->draw(nvrhi::DrawArguments().setVertexCount(3));
        });
    return pass.output;
}

VirtualResourceHandle setupSunShaftPass(FrameGraph& fg, fg::RenderDevice* device, VirtualResourceHandle sceneColor,
    VirtualResourceHandle depth, VirtualResourceHandle material, const VSMFrame& vsmFrame, const VSMState* vsmState,
    bool vsmActive, const ViewFrame& view, SunShaftPassState& state, fg::RTAccelStructManager* accelMgr)
{
    if (ps_r_sun_shafts == 0 || !g_pGamePersistent)
    {
        state.historyValid = false;
        return sceneColor;
    }
    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    const float envIntensity = env.m_fSunShaftsIntensity;
    if (envIntensity <= 0.0001f)
    {
        state.historyValid = false;
        return sceneColor;
    }

    const bool useRT = ps_r_rt_volumetrics != 0 && accelMgr && accelMgr->IsReady() && EnsureRtSunShaftPipeline(device, state);
    const bool canSampleVsm = !useRT && vsmActive && vsmState && vsmState->active
        && vsmFrame.atlas.is_valid() && vsmFrame.cache.pageTable.is_valid()
        && vsmFrame.cache.slotPivot.is_valid() && vsmFrame.cache.slotSun.is_valid();
    if (!useRT && !canSampleVsm)
    {
        state.historyValid = false;
        return sceneColor;
    }

    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!sceneColor.is_valid() || !depth.is_valid() || !material.is_valid() || !EnsureSunShaftPipelines(nvDevice, state))
    {
        state.historyValid = false;
        return sceneColor;
    }

    const u32 width = view.width;
    const u32 height = view.height;
    const bool canSampleVsmDyn = canSampleVsm && vsmState->dynActive && vsmFrame.dynAtlas.is_valid() && vsmFrame.dynTable.is_valid();
    const u32 halfW = std::max(1u, (width + 1u) / 2u);
    const u32 halfH = std::max(1u, (height + 1u) / 2u);
    const float maxRayDist = std::min(std::max(env.far_plane, 48.0f), 140.0f);
    const u32 sampleCount = useRT
        ? ((ps_r_sun_shafts >= 3u) ? 20u : ((ps_r_sun_shafts == 2u) ? 16u : 12u))
        : ((ps_r_sun_shafts >= 3u) ? 32u : ((ps_r_sun_shafts == 2u) ? 24u : 16u));

    if (!state.halfHistory[0] || !state.halfHistory[1] || state.historyW != halfW || state.historyH != halfH)
    {
        nvrhi::TextureDesc hd;
        hd.width = halfW;
        hd.height = halfH;
        hd.format = nvrhi::Format::RGBA16_FLOAT;
        hd.isRenderTarget = true;
        hd.isUAV = true;
        hd.initialState = nvrhi::ResourceStates::ShaderResource;
        hd.keepInitialState = true;
        hd.debugName = "rt_SunShaftsHalf0";
        state.halfHistory[0] = nvDevice->createTexture(hd);
        hd.debugName = "rt_SunShaftsHalf1";
        state.halfHistory[1] = nvDevice->createTexture(hd);
        state.historyW = halfW;
        state.historyH = halfH;
        state.historySlot = 0;
        state.historyValid = false;
    }
    if (!state.halfHistory[0] || !state.halfHistory[1])
        return sceneColor;

    const u32 prevSlot = state.historySlot;
    const u32 curSlot = (state.historySlot + 1u) & 1u;
    state.historySlot = curSlot;
    const bool histValidNow = state.historyValid && view.hasPrevFrameData;

    auto importHalf = [&](const char* name, nvrhi::ITexture* tex) {
        ResourceDesc d;
        d.type = ResourceDesc::Type::Texture2D;
        d.width = halfW;
        d.height = halfH;
        d.format = nvrhi::Format::RGBA16_FLOAT;
        d.isRenderTarget = true;
        d.isUAV = true;
        d.isImported = true;
        d.isTransient = false;
        d.debugName = name;
        return fg.ImportTexture(name, tex, d);
    };
    const VirtualResourceHandle halfPrev = importHalf("rt_SunShaftsHalfPrev", state.halfHistory[prevSlot]);
    const VirtualResourceHandle halfTarget = importHalf("rt_SunShaftsHalf", state.halfHistory[curSlot]);
    const VirtualResourceHandle output = MakeTarget(fg, "rt_SunShafts", width, height);

    VirtualResourceHandle shaftsHalfOut;
    if (useRT)
    {
        struct RTRaymarchData
        {
            VirtualResourceHandle depth;
            VirtualResourceHandle history;
            VirtualResourceHandle halfOut;
            RTFrameResources rtScene;
            RTSunShaftConstants constants;
            SunShaftPassState* state = nullptr;
        };

        auto& rtPass = fg.addCallbackPass<RTRaymarchData>("SunShafts.RTRaymarch",
            [&](FrameGraph& builder, PassHandle ph, RTRaymarchData& data) {
                RenderPassBuilder b(builder, ph);
                data.depth = b.read(depth, ResourceState::ShaderResource);
                data.history = b.read(halfPrev, ResourceState::ShaderResource);
                data.rtScene = accelMgr->UseScene(builder, b);
                data.halfOut = b.write(halfTarget, ResourceState::UnorderedAccess);
                data.constants = {};
                data.constants.intensity = envIntensity;
                data.constants.maxRayDist = maxRayDist;
                data.constants.sampleCount = sampleCount;
                data.constants.flags = 1u;
                data.constants.frameIndex = view.frameIndex;
                data.constants.historyValid = histValidNow ? 1u : 0u;
                data.constants.halfInvSize.set(1.0f / float(halfW), 1.0f / float(halfH));
                data.constants.invViewProj = view.unjitteredInvViewProj;
                data.constants.prevViewProj = view.prevUnjitteredViewProj;
                data.constants.halfW = halfW;
                data.constants.halfH = halfH;
                const auto scenePtr = accelMgr->GetScene();
                if (scenePtr)
                {
                    const auto& c = scenePtr->counts;
                    data.constants.identityStaticCount = c.identityStatic;
                    data.constants.terrainBatchCount = c.terrain;
                    data.constants.skinnedBatchStart = c.skinned > 0
                        ? c.identityStatic + c.terrain + c.transparent + c.instancedTotal : UINT32_MAX;
                    data.constants.grassBatchStart = c.grass > 0
                        ? c.identityStatic + c.terrain + c.transparent + c.instancedTotal + c.skinned : UINT32_MAX;
                    data.constants.detailAtlasIndex = scenePtr->detailAtlasIndex;
                }
                data.state = &state;
            },
            [](const RTRaymarchData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
                auto* cmd = ctx->GetCommandList();
                auto* depthTex = fg.GetPhysicalTexture(data.depth);
                auto* histTex = fg.GetPhysicalTexture(data.history);
                auto* halfOut = fg.GetPhysicalTexture(data.halfOut);
                auto* loader = GEnv.Render->GetShaderLoader();
                const auto rtBuf = RTAccelStructManager::ResolveScene(fg, data.rtScene);
                if (!cmd || !depthTex || !histTex || !halfOut || !loader ||
                    !rtBuf.tlas || !rtBuf.batchInfo || !rtBuf.vertices || !rtBuf.indices || !rtBuf.materials || !rtBuf.textures)
                    return;
                auto* csRefl = loader->GetCachedReflection("rt_sunshafts", ".cs");
                if (!csRefl)
                    return;

                auto& cache = GetPassResourceCache();
                auto* globals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), ctx->GetDevice());
                auto* cb = cache.GetOrCreateVolatileCB("SunShaftsRT", "RTSunShaftParams", sizeof(data.constants), ctx->GetDevice());
                if (!globals || !cb)
                    return;
                cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

                BindingSetBuilder bsb(*csRefl, cmd->getDevice(), "SunShaftsRTRaymarch");
                bsb.ConstantBuffer("static_globals", globals)
                    .ConstantBuffer("RTSunShaftParams", cb)
                    .Texture("g_Depth", depthTex)
                    .Texture("g_History", histTex)
                    .AccelStruct("g_SceneTLAS", rtBuf.tlas)
                    .BufferSRV("g_BatchInfo", rtBuf.batchInfo)
                    .BufferSRV("g_MegaVB", rtBuf.vertices)
                    .BufferSRV("g_MegaIB", rtBuf.indices)
                    .BufferSRV("g_Materials", rtBuf.materials)
                    .TextureUAV("u_ShaftsOut", halfOut);

                auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->rtRaymarchLayout, cmd->getDevice());
                if (!binding)
                    return;

                nvrhi::ComputeState cs;
                cs.pipeline = data.state->rtRaymarchPipeline;
                cs.bindings = { binding, rtBuf.textures };
                cmd->setComputeState(cs);
                cmd->dispatch((data.constants.halfW + 7u) / 8u, (data.constants.halfH + 7u) / 8u, 1u);
            });
        shaftsHalfOut = rtPass.halfOut;
    }
    else
    {
        struct RaymarchData
        {
            VirtualResourceHandle depth;
            VirtualResourceHandle history;
            VirtualResourceHandle vsmAtlas;
            VirtualResourceHandle vsmPageTable;
            VirtualResourceHandle vsmSlotPivot;
            VirtualResourceHandle vsmSlotSun;
            VirtualResourceHandle vsmDynAtlas;
            VirtualResourceHandle vsmDynTable;
            VirtualResourceHandle halfOut;
            VsmParams vsmParams = {};
            SunShaftRaymarchConstants constants;
            u32 halfW = 0;
            u32 halfH = 0;
            bool hasDyn = false;
            SunShaftPassState* state = nullptr;
        };

        auto& rayPass = fg.addCallbackPass<RaymarchData>("SunShafts.Raymarch",
            [&](FrameGraph& builder, PassHandle ph, RaymarchData& data) {
                RenderPassBuilder b(builder, ph);
                data.depth = b.read(depth, ResourceState::ShaderResource);
                data.history = b.read(halfPrev, ResourceState::ShaderResource);
                data.vsmAtlas = b.read(vsmFrame.atlas, ResourceState::ShaderResource);
                data.vsmPageTable = b.read(vsmFrame.cache.pageTable, ResourceState::ShaderResource);
                data.vsmSlotPivot = b.read(vsmFrame.cache.slotPivot, ResourceState::ShaderResource);
                data.vsmSlotSun = b.read(vsmFrame.cache.slotSun, ResourceState::ShaderResource);
                data.hasDyn = canSampleVsmDyn;
                if (canSampleVsmDyn)
                {
                    data.vsmDynAtlas = b.read(vsmFrame.dynAtlas, ResourceState::ShaderResource);
                    data.vsmDynTable = b.read(vsmFrame.dynTable, ResourceState::ShaderResource);
                }
                data.halfOut = b.write(halfTarget, ResourceState::RenderTarget);
                data.vsmParams = vsmState->params;
                data.constants.intensity = envIntensity;
                data.constants.maxRayDist = maxRayDist;
                data.constants.sampleCount = sampleCount;
                data.constants.flags = 1u | (canSampleVsmDyn ? 2u : 0u);
                data.constants.frameIndex = view.frameIndex;
                data.constants.historyValid = histValidNow ? 1u : 0u;
                data.constants.halfInvSize.set(1.0f / float(halfW), 1.0f / float(halfH));
                data.constants.invViewProj = view.unjitteredInvViewProj;
                data.constants.prevViewProj = view.prevUnjitteredViewProj;
                data.halfW = halfW;
                data.halfH = halfH;
                data.state = &state;
            },
            [](const RaymarchData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
                auto* cmd = ctx->GetCommandList();
                auto* depthTex = fg.GetPhysicalTexture(data.depth);
                auto* histTex = fg.GetPhysicalTexture(data.history);
                auto* halfOut = fg.GetPhysicalTexture(data.halfOut);
                auto* loader = GEnv.Render->GetShaderLoader();
                if (!cmd || !depthTex || !histTex || !halfOut || !loader)
                    return;
                auto* vs = loader->GetCachedReflection("fullscreen", ".vs");
                auto* ps = loader->GetCachedReflection("sunshafts", ".ps");
                if (!vs || !ps)
                    return;

                auto& cache = GetPassResourceCache();
                auto* globals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), ctx->GetDevice());
                auto* cb = cache.GetOrCreateVolatileCB("SunShafts", "SunShaftParams", sizeof(data.constants), ctx->GetDevice());
                auto* vsmCB = cache.GetOrCreateVolatileCB("SunShafts", "VsmParams", sizeof(VsmParams), ctx->GetDevice());
                if (!globals || !cb || !vsmCB)
                    return;
                cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));
                cmd->writeBuffer(vsmCB, &data.vsmParams, sizeof(data.vsmParams));

                nvrhi::ITexture* dynAtlas = data.hasDyn ? fg.GetPhysicalTexture(data.vsmDynAtlas) : data.state->dummyShadow2D.Get();
                nvrhi::IBuffer* dynTable = data.hasDyn ? fg.GetPhysicalBuffer(data.vsmDynTable) : data.state->dummyUintBuffer.Get();

                BindingSetBuilder bsb(*vs, *ps, cmd->getDevice(), "SunShaftsRaymarch");
                bsb.ConstantBuffer("static_globals", globals)
                    .ConstantBuffer("SunShaftParams", cb)
                    .ConstantBuffer("VsmParams", vsmCB)
                    .Texture("g_Depth", depthTex)
                    .Texture("g_History", histTex)
                    .Texture("g_VsmAtlas", fg.GetPhysicalTexture(data.vsmAtlas))
                    .BufferSRV("g_VsmPageTable", fg.GetPhysicalBuffer(data.vsmPageTable))
                    .BufferSRV("g_VsmSlotPivot", fg.GetPhysicalBuffer(data.vsmSlotPivot))
                    .BufferSRV("g_VsmSlotSun", fg.GetPhysicalBuffer(data.vsmSlotSun))
                    .Texture("g_VsmAtlasDyn", dynAtlas)
                    .BufferSRV("g_VsmDynPageTable", dynTable);

                auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->raymarchLayout, cmd->getDevice());
                if (!binding)
                    return;

                nvrhi::FramebufferDesc fb;
                fb.addColorAttachment(halfOut);
                nvrhi::GraphicsState gs;
                gs.pipeline = data.state->raymarchPipeline;
                gs.framebuffer = cache.GetOrCreateFramebuffer(fb, cmd->getDevice());
                gs.viewport.addViewportAndScissorRect(nvrhi::Viewport(float(data.halfW), float(data.halfH)));
                gs.addBindingSet(binding);
                cmd->setGraphicsState(gs);
                cmd->draw(nvrhi::DrawArguments().setVertexCount(3));
            });
        shaftsHalfOut = rayPass.halfOut;
    }

    state.historyValid = true;

    struct CompositeData
    {
        VirtualResourceHandle scene;
        VirtualResourceHandle depth;
        VirtualResourceHandle material;
        VirtualResourceHandle shaftsHalf;
        VirtualResourceHandle output;
        SunShaftCompositeConstants constants;
        u32 width = 0;
        u32 height = 0;
        SunShaftPassState* state = nullptr;
    };

    auto& compPass = fg.addCallbackPass<CompositeData>("SunShafts.Composite",
        [&](FrameGraph& builder, PassHandle ph, CompositeData& data) {
            RenderPassBuilder b(builder, ph);
            data.scene = b.read(sceneColor, ResourceState::ShaderResource);
            data.depth = b.read(depth, ResourceState::ShaderResource);
            data.material = b.read(material, ResourceState::ShaderResource);
            data.shaftsHalf = b.read(shaftsHalfOut, ResourceState::ShaderResource);
            data.output = b.write(output, ResourceState::RenderTarget);
            data.constants.halfInvSize.set(1.0f / float(halfW), 1.0f / float(halfH));
            data.constants.maxRayDist = maxRayDist;
            data.constants.pad = 0.0f;
            data.width = width;
            data.height = height;
            data.state = &state;
        },
        [](const CompositeData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* scene = fg.GetPhysicalTexture(data.scene);
            auto* depthTex = fg.GetPhysicalTexture(data.depth);
            auto* matTex = fg.GetPhysicalTexture(data.material);
            auto* halfTex = fg.GetPhysicalTexture(data.shaftsHalf);
            auto* outTex = fg.GetPhysicalTexture(data.output);
            auto* loader = GEnv.Render->GetShaderLoader();
            if (!cmd || !scene || !depthTex || !matTex || !halfTex || !outTex || !loader)
                return;
            auto* vs = loader->GetCachedReflection("fullscreen", ".vs");
            auto* ps = loader->GetCachedReflection("sunshafts_composite", ".ps");
            if (!vs || !ps)
                return;

            auto& cache = GetPassResourceCache();
            auto* globals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), ctx->GetDevice());
            auto* cb = cache.GetOrCreateVolatileCB("SunShaftsComp", "SunShaftCompositeParams", sizeof(data.constants), ctx->GetDevice());
            if (!globals || !cb)
                return;
            cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

            BindingSetBuilder bsb(*vs, *ps, cmd->getDevice(), "SunShaftsComposite");
            bsb.ConstantBuffer("static_globals", globals)
                .ConstantBuffer("SunShaftCompositeParams", cb)
                .Texture("g_Scene", scene)
                .Texture("g_Depth", depthTex)
                .Texture("g_Material", matTex)
                .Texture("g_ShaftsHalf", halfTex);

            auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->compositeLayout, cmd->getDevice());
            if (!binding)
                return;

            nvrhi::FramebufferDesc fb;
            fb.addColorAttachment(outTex);
            nvrhi::GraphicsState gs;
            gs.pipeline = data.state->compositePipeline;
            gs.framebuffer = cache.GetOrCreateFramebuffer(fb, cmd->getDevice());
            gs.viewport.addViewportAndScissorRect(nvrhi::Viewport(float(data.width), float(data.height)));
            gs.addBindingSet(binding);
            cmd->setGraphicsState(gs);
            cmd->draw(nvrhi::DrawArguments().setVertexCount(3));
        });

    return compPass.output;
}

namespace
{
struct alignas(16) PostDofMblurConstants
{
    Fvector4 screen;
    Fvector4 dofParams;
    Fvector4 extra;
    Fmatrix invViewProj;
    Fvector4 eyePos;
    Fvector4 camDir;
};
static_assert(sizeof(PostDofMblurConstants) == 144, "PostDofMblurParams layout");

bool EnsurePostDofMblurPipeline(nvrhi::IDevice* device, PostDofMblurState& state)
{
    if (state.pipeline && state.layout && state.dummyMotion)
        return true;
    if (state.initialized)
        return false;
    state.initialized = true;

    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!device || !loader)
        return false;

    auto cs = loader->LoadComputeShader("post_dof_mblur");
    if (!cs.handle || !cs.reflection)
    {
        Msg("! [PostDofMblur] Failed to load post_dof_mblur.cs");
        return false;
    }

    auto& cache = GetPassResourceCache();
    state.layout = cache.GetOrCreateBindingLayoutFromReflection(*cs.reflection, device);
    if (!state.layout)
        return false;

    nvrhi::ComputePipelineDesc desc;
    desc.CS = cs.handle;
    desc.bindingLayouts = { state.layout };
    state.pipeline = cache.GetOrCreateComputePipeline("PostDofMblur", desc, device);

    nvrhi::TextureDesc dm;
    dm.width = 1;
    dm.height = 1;
    dm.format = nvrhi::Format::RG16_FLOAT;
    dm.initialState = nvrhi::ResourceStates::ShaderResource;
    dm.keepInitialState = true;
    dm.debugName = "PostDofMblur_DummyMotion";
    state.dummyMotion = device->createTexture(dm);
    return state.pipeline && state.layout && state.dummyMotion;
}
}

VirtualResourceHandle setupPostDofMblurPass(
    FrameGraph& fg,
    fg::RenderDevice* device,
    VirtualResourceHandle sceneColor,
    VirtualResourceHandle depth,
    VirtualResourceHandle material,
    VirtualResourceHandle motionVectors,
    const ViewFrame& view,
    u32 outWidth,
    u32 outHeight,
    PostDofMblurState& state)
{
    if (!sceneColor.is_valid() || !depth.is_valid() || !material.is_valid() || outWidth == 0 || outHeight == 0)
        return sceneColor;

    Fvector3 dof = ps_r2_dof;
    if (g_pGamePersistent)
        g_pGamePersistent->GetCurrentDof(dof);

    const float kernelPx = std::clamp(ps_r2_dof_kernel_size, 0.0f, 10.0f) * (float(outHeight) / 1080.0f);
    // Only dispatch DoF when an active blur range is requested (reload/ADS/dialog/custom r2_dof)
    const bool dofRequested = ps_r2_ls_flags.test(R2FLAG_DOF) && kernelPx > 0.35f
        && (dof.x > 0.05f || dof.z < 450.0f);
    const bool mblurRequested = ps_r2_mblur > 0.001f && motionVectors.is_valid();
    if (!dofRequested && !mblurRequested)
        return sceneColor;

    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!nvDevice || !EnsurePostDofMblurPipeline(nvDevice, state))
        return sceneColor;

    const VirtualResourceHandle output = MakeTarget(fg, "rt_PostDofMblur", outWidth, outHeight);

    struct PassData {
        VirtualResourceHandle scene;
        VirtualResourceHandle depth;
        VirtualResourceHandle material;
        VirtualResourceHandle motion;
        VirtualResourceHandle output;
        PostDofMblurConstants constants;
        u32 width = 0;
        u32 height = 0;
        bool hasMotion = false;
        PostDofMblurState* state = nullptr;
    };

    auto& pass = fg.addCallbackPass<PassData>(
        "Post.DoFMBlur",
        [&](FrameGraph& builder, PassHandle ph, PassData& data) {
            RenderPassBuilder b(builder, ph);
            data.scene = b.read(sceneColor, ResourceState::ShaderResource);
            data.depth = b.read(depth, ResourceState::ShaderResource);
            data.material = b.read(material, ResourceState::ShaderResource);
            data.hasMotion = motionVectors.is_valid();
            if (data.hasMotion)
                data.motion = b.read(motionVectors, ResourceState::ShaderResource);
            data.output = b.write(output, ResourceState::UnorderedAccess);
            data.constants.screen.set(float(outWidth), float(outHeight), 1.0f / float(outWidth), 1.0f / float(outHeight));
            data.constants.dofParams.set(dof.x, dof.y, dof.z, kernelPx);
            data.constants.extra.set(ps_r2_dof_sky, std::clamp(ps_r2_mblur, 0.0f, 1.0f),
                data.hasMotion ? 1.0f : 0.0f, dofRequested ? 1.0f : 0.0f);
            data.constants.invViewProj = view.unjitteredInvViewProj;
            data.constants.eyePos.set(view.cameraPos.x, view.cameraPos.y, view.cameraPos.z, 0.0f);
            data.constants.camDir.set(Device.vCameraDirection.x, Device.vCameraDirection.y, Device.vCameraDirection.z, 0.0f);
            data.width = outWidth;
            data.height = outHeight;
            data.state = &state;
        },
        [](const PassData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            if (!cmd || !loader)
                return;
            auto* refl = loader->GetCachedReflection("post_dof_mblur", ".cs");
            if (!refl)
                return;

            auto& cache = GetPassResourceCache();
            auto* cb = cache.GetOrCreateVolatileCB("PostDofMblur", "PostDofMblurParams", sizeof(data.constants), ctx->GetDevice());
            if (!cb)
                return;
            cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

            nvrhi::ITexture* motionTex = data.hasMotion ? fg.GetPhysicalTexture(data.motion) : data.state->dummyMotion.Get();
            BindingSetBuilder bsb(*refl, cmd->getDevice(), "PostDofMblur");
            bsb.ConstantBuffer("PostDofMblurParams", cb)
                .Texture("g_Scene", fg.GetPhysicalTexture(data.scene))
                .Texture("g_Depth", fg.GetPhysicalTexture(data.depth))
                .Texture("g_Material", fg.GetPhysicalTexture(data.material))
                .Texture("g_Motion", motionTex)
                .TextureUAV("g_Output", fg.GetPhysicalTexture(data.output));

            auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->layout, cmd->getDevice());
            if (!binding)
                return;

            nvrhi::ComputeState cs;
            cs.pipeline = data.state->pipeline;
            cs.bindings = { binding };
            cmd->setComputeState(cs);
            cmd->dispatch((data.width + 7u) / 8u, (data.height + 7u) / 8u, 1u);
        });

    return pass.output;
}

}
