#include "stdafx.h"
#include "TaaPassSetup.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/xrRender_console.h"

namespace xray::render::fg::passes
{
using namespace framegraph;

namespace
{
struct alignas(16) TaaConstants
{
    Fvector4 screen;
    float jitterX = 0.0f;
    float jitterY = 0.0f;
    u32 historyValid = 0;
    u32 hasMaterial = 0;
};
static_assert(sizeof(TaaConstants) == 32, "TaaParams layout");

struct alignas(16) TaaSharpenConstants
{
    Fvector4 screen;
    float sharpness = 0.25f;
    u32 pad[3] = { 0, 0, 0 };
};
static_assert(sizeof(TaaSharpenConstants) == 32, "TaaSharpenParams layout");

bool EnsureTaaPipeline(nvrhi::IDevice* device, TaaPassState& state)
{
    if (state.pipeline && state.layout)
        return true;
    if (state.initialized)
        return false;
    state.initialized = true;

    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!device || !loader)
        return false;

    auto cs = loader->LoadComputeShader("taa");
    if (!cs.handle || !cs.reflection)
    {
        Msg("! [TAA] Failed to load taa.cs");
        return false;
    }

    auto& cache = GetPassResourceCache();
    state.layout = cache.GetOrCreateBindingLayoutFromReflection(*cs.reflection, device);
    if (!state.layout)
        return false;

    nvrhi::ComputePipelineDesc desc;
    desc.CS = cs.handle;
    desc.bindingLayouts = { state.layout };
    state.pipeline = cache.GetOrCreateComputePipeline("NativeTAA", desc, device);
    if (!state.pipeline)
    {
        Msg("! [TAA] Failed to create compute pipeline");
        return false;
    }

    auto scs = loader->LoadComputeShader("taa_sharpen");
    if (scs.handle && scs.reflection)
    {
        state.sharpenLayout = cache.GetOrCreateBindingLayoutFromReflection(*scs.reflection, device);
        if (state.sharpenLayout)
        {
            nvrhi::ComputePipelineDesc sdesc;
            sdesc.CS = scs.handle;
            sdesc.bindingLayouts = { state.sharpenLayout };
            state.sharpenPipeline = cache.GetOrCreateComputePipeline("NativeTAASharpen", sdesc, device);
        }
    }

    if (!state.dummyMaterial)
    {
        nvrhi::TextureDesc dm;
        dm.width = 1;
        dm.height = 1;
        dm.format = nvrhi::Format::RGBA8_UNORM;
        dm.initialState = nvrhi::ResourceStates::ShaderResource;
        dm.keepInitialState = true;
        dm.debugName = "TAA_DummyMaterial";
        state.dummyMaterial = device->createTexture(dm);
    }

    return true;
}

bool EnsureTaaHistory(nvrhi::IDevice* device, TaaPassState& state, u32 width, u32 height)
{
    if (state.history[0] && state.history[1] && state.width == width && state.height == height)
        return true;
    nvrhi::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = nvrhi::Format::RGBA16_FLOAT;
    desc.isUAV = true;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "rt_TAAHistory0";
    state.history[0] = device->createTexture(desc);
    desc.debugName = "rt_TAAHistory1";
    state.history[1] = device->createTexture(desc);
    state.width = width;
    state.height = height;
    state.slot = 0;
    state.historyValid = false;
    return state.history[0] && state.history[1];
}
}

VirtualResourceHandle setupTaaPass(
    FrameGraph& fg,
    fg::RenderDevice* device,
    VirtualResourceHandle sceneColor,
    VirtualResourceHandle depth,
    VirtualResourceHandle material,
    VirtualResourceHandle motionVectors,
    const ViewFrame& view,
    TaaPassState& state)
{
    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!nvDevice || !sceneColor.is_valid() || !depth.is_valid() || !motionVectors.is_valid()
        || view.width == 0 || view.height == 0
        || !EnsureTaaPipeline(nvDevice, state)
        || !EnsureTaaHistory(nvDevice, state, view.width, view.height))
    {
        state.historyValid = false;
        return sceneColor;
    }

    const u32 prevSlot = state.slot;
    const u32 curSlot = (state.slot + 1u) & 1u;
    state.slot = curSlot;
    const bool histValidNow = state.historyValid && view.hasPrevFrameData;
    const bool hasMaterial = material.is_valid();

    auto importHist = [&](const char* name, nvrhi::ITexture* tex) {
        ResourceDesc d;
        d.type = ResourceDesc::Type::Texture2D;
        d.width = view.width;
        d.height = view.height;
        d.format = nvrhi::Format::RGBA16_FLOAT;
        d.isUAV = true;
        d.allowUAV = true;
        d.isImported = true;
        d.isTransient = false;
        d.debugName = name;
        return fg.ImportTexture(name, tex, d);
    };

    const VirtualResourceHandle prevHandle = importHist("rt_TAAPrev", state.history[prevSlot]);
    const VirtualResourceHandle outHandle = importHist("rt_TAA", state.history[curSlot]);

    struct PassData {
        VirtualResourceHandle color;
        VirtualResourceHandle history;
        VirtualResourceHandle motion;
        VirtualResourceHandle depth;
        VirtualResourceHandle material;
        VirtualResourceHandle output;
        TaaConstants constants;
        u32 width = 0;
        u32 height = 0;
        bool hasMaterial = false;
        TaaPassState* state = nullptr;
    };

    auto& pass = fg.addCallbackPass<PassData>(
        "Native TAA",
        [&](FrameGraph& builder, PassHandle ph, PassData& data) {
            RenderPassBuilder b(builder, ph);
            data.color = b.read(sceneColor, ResourceState::ShaderResource);
            data.history = b.read(prevHandle, ResourceState::ShaderResource);
            data.motion = b.read(motionVectors, ResourceState::ShaderResource);
            data.depth = b.read(depth, ResourceState::ShaderResource);
            data.hasMaterial = hasMaterial;
            if (hasMaterial)
                data.material = b.read(material, ResourceState::ShaderResource);
            data.output = b.write(outHandle, ResourceState::UnorderedAccess);
            data.constants.screen.set(float(view.width), float(view.height), 1.0f / float(view.width), 1.0f / float(view.height));
            data.constants.jitterX = view.jitterX;
            data.constants.jitterY = view.jitterY;
            data.constants.historyValid = histValidNow ? 1u : 0u;
            data.constants.hasMaterial = hasMaterial ? 1u : 0u;
            data.width = view.width;
            data.height = view.height;
            data.state = &state;
        },
        [](const PassData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            if (!cmd || !loader)
                return;
            auto* refl = loader->GetCachedReflection("taa", ".cs");
            if (!refl)
                return;

            auto& cache = GetPassResourceCache();
            auto* cb = cache.GetOrCreateVolatileCB("TAA", "TaaParams", sizeof(data.constants), ctx->GetDevice());
            if (!cb)
                return;
            cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

            nvrhi::ITexture* matTex = data.hasMaterial ? fg.GetPhysicalTexture(data.material) : data.state->dummyMaterial.Get();
            BindingSetBuilder bsb(*refl, cmd->getDevice(), "NativeTAA");
            bsb.ConstantBuffer("TaaParams", cb)
                .Texture("g_Color", fg.GetPhysicalTexture(data.color))
                .Texture("g_History", fg.GetPhysicalTexture(data.history))
                .Texture("g_Motion", fg.GetPhysicalTexture(data.motion))
                .Texture("g_Depth", fg.GetPhysicalTexture(data.depth))
                .Texture("g_Material", matTex)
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

    state.historyValid = true;

    const float sharpness = std::clamp(ps_r_taa_sharpness, 0.0f, 1.0f);
    if (sharpness <= 0.001f || !state.sharpenPipeline || !state.sharpenLayout)
        return pass.output;

    ResourceDesc sharpDesc;
    sharpDesc.type = ResourceDesc::Type::Texture2D;
    sharpDesc.width = view.width;
    sharpDesc.height = view.height;
    sharpDesc.format = nvrhi::Format::RGBA16_FLOAT;
    sharpDesc.isUAV = true;
    sharpDesc.allowUAV = true;
    sharpDesc.isTransient = true;
    sharpDesc.debugName = "rt_TAASharpened";
    const VirtualResourceHandle sharpOut = fg.CreateTexture("rt_TAASharpened", sharpDesc);

    struct SharpenData {
        VirtualResourceHandle input;
        VirtualResourceHandle output;
        TaaSharpenConstants constants;
        u32 width = 0;
        u32 height = 0;
        TaaPassState* state = nullptr;
    };

    auto& sharpPass = fg.addCallbackPass<SharpenData>(
        "Native TAA Sharpen",
        [&](FrameGraph& builder, PassHandle ph, SharpenData& data) {
            RenderPassBuilder b(builder, ph);
            data.input = b.read(pass.output, ResourceState::ShaderResource);
            data.output = b.write(sharpOut, ResourceState::UnorderedAccess);
            data.constants.screen.set(float(view.width), float(view.height), 1.0f / float(view.width), 1.0f / float(view.height));
            data.constants.sharpness = sharpness;
            data.width = view.width;
            data.height = view.height;
            data.state = &state;
        },
        [](const SharpenData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            if (!cmd || !loader)
                return;
            auto* refl = loader->GetCachedReflection("taa_sharpen", ".cs");
            if (!refl)
                return;

            auto& cache = GetPassResourceCache();
            auto* cb = cache.GetOrCreateVolatileCB("TAA", "TaaSharpenParams", sizeof(data.constants), ctx->GetDevice());
            if (!cb)
                return;
            cmd->writeBuffer(cb, &data.constants, sizeof(data.constants));

            BindingSetBuilder bsb(*refl, cmd->getDevice(), "NativeTAASharpen");
            bsb.ConstantBuffer("TaaSharpenParams", cb)
                .Texture("g_Input", fg.GetPhysicalTexture(data.input))
                .TextureUAV("g_Output", fg.GetPhysicalTexture(data.output));

            auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->sharpenLayout, cmd->getDevice());
            if (!binding)
                return;

            nvrhi::ComputeState cs;
            cs.pipeline = data.state->sharpenPipeline;
            cs.bindings = { binding };
            cmd->setComputeState(cs);
            cmd->dispatch((data.width + 7u) / 8u, (data.height + 7u) / 8u, 1u);
        });

    return sharpPass.output;
}

}
