#include "stdafx.h"
#include "AoPassSetup.h"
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

namespace xray::render::fg::passes
{
using namespace framegraph;

namespace
{
struct alignas(16) AoComputeConstants
{
    Fvector4 screen;
    Fvector4 projParams;
    u32 mode = 4;
    u32 quality = 3;
    u32 frameIndex = 0;
    u32 pad = 0;
};
static_assert(sizeof(AoComputeConstants) == 48, "AoParams layout");

struct alignas(16) AoDenoiseConstants
{
    Fvector4 screen;
    u32 hasHistory = 0;
    u32 useMultiBounce = 1;
    u32 pad0 = 0;
    u32 pad1 = 0;
};
static_assert(sizeof(AoDenoiseConstants) == 32, "AoDenoiseParams layout");

struct alignas(16) RTAoConstants
{
    Fvector4 screen;
    Fvector4 projParams;
    Fmatrix invViewProj;
    Fvector4 cameraPos;
    u32 sampleCount = 2;
    u32 frameIndex = 0;
    u32 rayMask = 0x01u;
    u32 pad = 0;
};

bool EnsureRTAoPipeline(nvrhi::IDevice* device, AoPassState& state)
{
    if (state.rtComputePipeline && state.rtComputeLayout)
        return true;
    if (state.rtAttempted)
        return false;
    state.rtAttempted = true;

    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!device || !loader)
        return false;
    auto rtCS = loader->LoadComputeShader("rt_ao");
    if (!rtCS.handle || !rtCS.reflection)
    {
        Msg("! [AO] Failed to load rt_ao compute shader");
        return false;
    }
    auto& cache = GetPassResourceCache();
    state.rtComputeLayout = cache.GetOrCreateBindingLayoutFromReflection(*rtCS.reflection, device);
    if (!state.rtComputeLayout)
        return false;
    nvrhi::ComputePipelineDesc desc;
    desc.CS = rtCS.handle;
    desc.bindingLayouts = { state.rtComputeLayout };
    state.rtComputePipeline = cache.GetOrCreateComputePipeline("RTAOCompute", desc, device);
    return state.rtComputePipeline != nullptr;
}

bool EnsureAoPipelines(nvrhi::IDevice* device, AoPassState& state)
{
    if (state.computePipeline && state.denoisePipeline)
        return true;
    if (state.initialized)
        return false;
    state.initialized = true;

    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!device || !loader)
        return false;

    auto computeCS = loader->LoadComputeShader("ao_compute");
    auto denoiseCS = loader->LoadComputeShader("ao_denoise");
    if (!computeCS.handle || !computeCS.reflection || !denoiseCS.handle || !denoiseCS.reflection)
    {
        Msg("! [AO] Failed to load ao_compute/ao_denoise shaders");
        return false;
    }

    auto& cache = GetPassResourceCache();
    state.computeLayout = cache.GetOrCreateBindingLayoutFromReflection(*computeCS.reflection, device);
    state.denoiseLayout = cache.GetOrCreateBindingLayoutFromReflection(*denoiseCS.reflection, device);
    if (!state.computeLayout || !state.denoiseLayout)
        return false;

    nvrhi::ComputePipelineDesc compDesc;
    compDesc.CS = computeCS.handle;
    compDesc.bindingLayouts = { state.computeLayout };
    state.computePipeline = cache.GetOrCreateComputePipeline("AOCompute", compDesc, device);

    nvrhi::ComputePipelineDesc denDesc;
    denDesc.CS = denoiseCS.handle;
    denDesc.bindingLayouts = { state.denoiseLayout };
    state.denoisePipeline = cache.GetOrCreateComputePipeline("AODenoise", denDesc, device);

    nvrhi::TextureDesc dmDesc;
    dmDesc.width = 1;
    dmDesc.height = 1;
    dmDesc.format = nvrhi::Format::RG16_FLOAT;
    dmDesc.debugName = "AO_DummyMotion";
    dmDesc.initialState = nvrhi::ResourceStates::ShaderResource;
    dmDesc.keepInitialState = true;
    state.dummyMotion = device->createTexture(dmDesc);

    return state.computePipeline && state.denoisePipeline && state.dummyMotion;
}

bool EnsureAoHistory(nvrhi::IDevice* device, AoPassState& state, u32 width, u32 height)
{
    if (state.history[0] && state.history[1] && state.width == width && state.height == height)
        return true;
    nvrhi::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = nvrhi::Format::R16_FLOAT;
    desc.isUAV = true;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "rt_AOHistory0";
    state.history[0] = device->createTexture(desc);
    desc.debugName = "rt_AOHistory1";
    state.history[1] = device->createTexture(desc);
    state.width = width;
    state.height = height;
    state.slot = 0;
    state.historyValid = false;
    return state.history[0] && state.history[1];
}

u32 ResolveAoMode()
{
    if (ps_r_ssao == 0 || ps_r_ssao_mode == ssao_mode_off)
        return 0u;
    switch (ps_r_ssao_mode)
    {
    case ssao_mode_default: return 1u;
    case ssao_mode_hdao:    return 2u;
    case ssao_mode_hbao:    return 3u;
    case ssao_mode_gtao:    return 4u;
    default:                return 4u;
    }
}
}

VirtualResourceHandle setupAoPass(
    FrameGraph& fg,
    fg::RenderDevice* device,
    VirtualResourceHandle sceneColor,
    VirtualResourceHandle depth,
    VirtualResourceHandle normal,
    VirtualResourceHandle baseColor,
    VirtualResourceHandle material,
    VirtualResourceHandle motionVectors,
    const ViewFrame& view,
    AoPassState& state,
    fg::RTAccelStructManager* accelMgr)
{
    const bool useRTAO = ps_r_rt_ao != 0 && accelMgr && accelMgr->IsReady();
    const u32 mode = useRTAO ? 4u : ResolveAoMode();
    if (mode == 0u)
    {
        state.historyValid = false;
        return sceneColor;
    }

    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!nvDevice || !sceneColor.is_valid() || !depth.is_valid() || !normal.is_valid()
        || !baseColor.is_valid() || !material.is_valid()
        || view.width == 0 || view.height == 0
        || !EnsureAoPipelines(nvDevice, state)
        || !EnsureAoHistory(nvDevice, state, view.width, view.height))
    {
        state.historyValid = false;
        return sceneColor;
    }
    const bool rtAoActive = useRTAO && EnsureRTAoPipeline(nvDevice, state);

    const u32 prevSlot = state.slot;
    const u32 curSlot = (state.slot + 1u) & 1u;
    state.slot = curSlot;
    const bool hasMotion = motionVectors.is_valid();
    const bool histValidNow = state.historyValid && view.hasPrevFrameData && hasMotion;

    const u32 halfW = std::max(1u, (view.width + 1u) / 2u);
    const u32 halfH = std::max(1u, (view.height + 1u) / 2u);

    ResourceDesc rawDesc;
    rawDesc.type = ResourceDesc::Type::Texture2D;
    rawDesc.width = halfW;
    rawDesc.height = halfH;
    rawDesc.format = nvrhi::Format::R16_FLOAT;
    rawDesc.isUAV = true;
    rawDesc.allowUAV = true;
    rawDesc.isTransient = true;
    rawDesc.debugName = "rt_AORaw";
    const VirtualResourceHandle aoRaw = fg.CreateTexture("rt_AORaw", rawDesc);

    auto importHist = [&](const char* name, nvrhi::ITexture* tex) {
        ResourceDesc d;
        d.type = ResourceDesc::Type::Texture2D;
        d.width = view.width;
        d.height = view.height;
        d.format = nvrhi::Format::R16_FLOAT;
        d.isUAV = true;
        d.allowUAV = true;
        d.isImported = true;
        d.isTransient = false;
        d.debugName = name;
        return fg.ImportTexture(name, tex, d);
    };
    const VirtualResourceHandle prevHist = importHist("rt_AOPrev", state.history[prevSlot]);
    const VirtualResourceHandle curHist = importHist("rt_AOHistory", state.history[curSlot]);

    VirtualResourceHandle aoRawOut;
    if (rtAoActive)
    {
        struct RTComputeData {
            VirtualResourceHandle depth;
            VirtualResourceHandle normal;
            VirtualResourceHandle material;
            VirtualResourceHandle aoRaw;
            RTFrameResources rtScene;
            RTAoConstants constants;
            u32 width = 0;
            u32 height = 0;
            AoPassState* state = nullptr;
        };

        auto& rtPass = fg.addCallbackPass<RTComputeData>(
            "AO.RayTraced",
            [&](FrameGraph& builder, PassHandle ph, RTComputeData& data) {
                RenderPassBuilder b(builder, ph);
                data.depth = b.read(depth, ResourceState::ShaderResource);
                data.normal = b.read(normal, ResourceState::ShaderResource);
                data.material = b.read(material, ResourceState::ShaderResource);
                data.aoRaw = b.write(aoRaw, ResourceState::UnorderedAccess);
                data.rtScene = accelMgr->UseScene(builder, b);
                data.constants.screen.set(float(halfW), float(halfH), 1.0f / float(halfW), 1.0f / float(halfH));
                data.constants.projParams.set(float(view.width), float(view.height),
                    std::clamp(ps_r_ao_radius, 0.2f, 5.0f),
                    std::clamp(ps_r_ao_intensity, 0.0f, 2.0f));
                data.constants.invViewProj = view.invViewProj;
                data.constants.cameraPos.set(view.cameraPos.x, view.cameraPos.y, view.cameraPos.z, 1.0f);
                data.constants.sampleCount = std::clamp<u32>(ps_r_ssao > 0 ? u32(ps_r_ssao) : 2u, 1u, 4u);
                data.constants.frameIndex = view.frameIndex;
                data.constants.rayMask = 0x01u;
                data.width = halfW;
                data.height = halfH;
                data.state = &state;
            },
            [](const RTComputeData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
                auto* cmd = ctx->GetCommandList();
                auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
                if (!cmd || !loader)
                    return;
                auto* refl = loader->GetCachedReflection("rt_ao", ".cs");
                if (!refl)
                    return;
                const auto scene = RTAccelStructManager::ResolveScene(fg, data.rtScene);
                if (!scene.tlas)
                    return;
                auto& cache = GetPassResourceCache();
                auto* cb = cache.GetOrCreateVolatileCB("AO", "RTAoParams", sizeof(data.constants), ctx->GetDevice());
                if (!cb)
                    return;
                cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

                BindingSetBuilder bsb(*refl, cmd->getDevice(), "RTAOCompute");
                bsb.ConstantBuffer("RTAoParams", cb)
                    .AccelStruct("g_SceneTLAS", scene.tlas)
                    .Texture("g_Depth", fg.GetPhysicalTexture(data.depth))
                    .Texture("g_Normal", fg.GetPhysicalTexture(data.normal))
                    .Texture("g_Material", fg.GetPhysicalTexture(data.material))
                    .TextureUAV("g_AoOut", fg.GetPhysicalTexture(data.aoRaw));
                auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->rtComputeLayout, cmd->getDevice());
                if (!binding)
                    return;
                nvrhi::ComputeState cs;
                cs.pipeline = data.state->rtComputePipeline;
                cs.bindings = { binding };
                cmd->setComputeState(cs);
                cmd->dispatch((data.width + 7u) / 8u, (data.height + 7u) / 8u, 1u);
            });
        aoRawOut = rtPass.aoRaw;
    }
    else
    {
    struct ComputeData {
        VirtualResourceHandle depth;
        VirtualResourceHandle normal;
        VirtualResourceHandle material;
        VirtualResourceHandle aoRaw;
        AoComputeConstants constants;
        u32 width = 0;
        u32 height = 0;
        AoPassState* state = nullptr;
    };

    auto& compPass = fg.addCallbackPass<ComputeData>(
        "AO.Compute",
        [&](FrameGraph& builder, PassHandle ph, ComputeData& data) {
            RenderPassBuilder b(builder, ph);
            data.depth = b.read(depth, ResourceState::ShaderResource);
            data.normal = b.read(normal, ResourceState::ShaderResource);
            data.material = b.read(material, ResourceState::ShaderResource);
            data.aoRaw = b.write(aoRaw, ResourceState::UnorderedAccess);
            data.constants.screen.set(float(halfW), float(halfH), 1.0f / float(halfW), 1.0f / float(halfH));
            const float projScaleX = 0.5f * float(view.width) * std::abs(view.project._11);
            const float projScaleY = 0.5f * float(view.height) * std::abs(view.project._22);
            data.constants.projParams.set(projScaleX, projScaleY,
                std::clamp(ps_r_ao_radius, 0.2f, 5.0f),
                std::clamp(ps_r_ao_intensity, 0.0f, 2.0f));
            data.constants.mode = mode;
            data.constants.quality = std::clamp<u32>(ps_r_ssao, 1u, 4u);
            data.constants.frameIndex = view.frameIndex;
            data.width = halfW;
            data.height = halfH;
            data.state = &state;
        },
        [](const ComputeData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            if (!cmd || !loader)
                return;
            auto* refl = loader->GetCachedReflection("ao_compute", ".cs");
            if (!refl)
                return;

            auto& cache = GetPassResourceCache();
            auto* globals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), ctx->GetDevice());
            auto* cb = cache.GetOrCreateVolatileCB("AO", "AoParams", sizeof(data.constants), ctx->GetDevice());
            if (!globals || !cb)
                return;
            cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

            BindingSetBuilder bsb(*refl, cmd->getDevice(), "AOCompute");
            bsb.ConstantBuffer("static_globals", globals)
                .ConstantBuffer("AoParams", cb)
                .Texture("g_Depth", fg.GetPhysicalTexture(data.depth))
                .Texture("g_Normal", fg.GetPhysicalTexture(data.normal))
                .Texture("g_Material", fg.GetPhysicalTexture(data.material))
                .TextureUAV("g_AoOut", fg.GetPhysicalTexture(data.aoRaw));

            auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->computeLayout, cmd->getDevice());
            if (!binding)
                return;

            nvrhi::ComputeState cs;
            cs.pipeline = data.state->computePipeline;
            cs.bindings = { binding };
            cmd->setComputeState(cs);
            cmd->dispatch((data.width + 7u) / 8u, (data.height + 7u) / 8u, 1u);
        });
        aoRawOut = compPass.aoRaw;
    }

    struct DenoiseData {
        VirtualResourceHandle aoRaw;
        VirtualResourceHandle depth;
        VirtualResourceHandle normal;
        VirtualResourceHandle baseColor;
        VirtualResourceHandle history;
        VirtualResourceHandle motion;
        VirtualResourceHandle histOut;
        VirtualResourceHandle sceneColor;
        AoDenoiseConstants constants;
        u32 width = 0;
        u32 height = 0;
        bool hasMotion = false;
        AoPassState* state = nullptr;
    };

    auto& denPass = fg.addCallbackPass<DenoiseData>(
        "AO.DenoiseApply",
        [&](FrameGraph& builder, PassHandle ph, DenoiseData& data) {
            RenderPassBuilder b(builder, ph);
            data.aoRaw = b.read(aoRawOut, ResourceState::ShaderResource);
            data.depth = b.read(depth, ResourceState::ShaderResource);
            data.normal = b.read(normal, ResourceState::ShaderResource);
            data.baseColor = b.read(baseColor, ResourceState::ShaderResource);
            data.history = b.read(prevHist, ResourceState::ShaderResource);
            data.hasMotion = hasMotion;
            if (hasMotion)
                data.motion = b.read(motionVectors, ResourceState::ShaderResource);
            data.histOut = b.write(curHist, ResourceState::UnorderedAccess);
            data.sceneColor = b.readWrite(sceneColor, ResourceState::UnorderedAccess);
            data.constants.screen.set(float(view.width), float(view.height), 1.0f / float(view.width), 1.0f / float(view.height));
            data.constants.hasHistory = histValidNow ? 1u : 0u;
            data.constants.useMultiBounce = (mode == 4u) ? 1u : 0u;
            data.width = view.width;
            data.height = view.height;
            data.state = &state;
        },
        [](const DenoiseData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            if (!cmd || !loader)
                return;
            auto* refl = loader->GetCachedReflection("ao_denoise", ".cs");
            if (!refl)
                return;

            auto& cache = GetPassResourceCache();
            auto* cb = cache.GetOrCreateVolatileCB("AO", "AoDenoiseParams", sizeof(data.constants), ctx->GetDevice());
            if (!cb)
                return;
            cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

            nvrhi::ITexture* motionTex = data.hasMotion ? fg.GetPhysicalTexture(data.motion) : data.state->dummyMotion.Get();
            BindingSetBuilder bsb(*refl, cmd->getDevice(), "AODenoise");
            bsb.ConstantBuffer("AoDenoiseParams", cb)
                .Texture("g_AoRaw", fg.GetPhysicalTexture(data.aoRaw))
                .Texture("g_Depth", fg.GetPhysicalTexture(data.depth))
                .Texture("g_Normal", fg.GetPhysicalTexture(data.normal))
                .Texture("g_BaseColor", fg.GetPhysicalTexture(data.baseColor))
                .Texture("g_History", fg.GetPhysicalTexture(data.history))
                .Texture("g_Motion", motionTex)
                .TextureUAV("g_AoHistOut", fg.GetPhysicalTexture(data.histOut))
                .TextureUAV("u_SceneColor", fg.GetPhysicalTexture(data.sceneColor));

            auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->denoiseLayout, cmd->getDevice());
            if (!binding)
                return;

            nvrhi::ComputeState cs;
            cs.pipeline = data.state->denoisePipeline;
            cs.bindings = { binding };
            cmd->setComputeState(cs);
            cmd->dispatch((data.width + 7u) / 8u, (data.height + 7u) / 8u, 1u);
        });

    state.historyValid = true;
    return denPass.sceneColor;
}

}
