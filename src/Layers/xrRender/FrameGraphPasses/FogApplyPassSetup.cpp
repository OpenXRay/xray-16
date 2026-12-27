#include "stdafx.h"
#include "FogApplyPassSetup.h"
#include "ShaderConstants.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/xrRender_console.h"

namespace xray::render::fg::passes {

using namespace framegraph;

struct FogApplyData {
    VirtualResourceHandle sceneInput;
    VirtualResourceHandle depthInput;
    VirtualResourceHandle materialInput;
    VirtualResourceHandle output;
    FogApplyPassState* passState = nullptr;
    u32 width = 0;
    u32 height = 0;
};

void InitializeFogApplyPass(nvrhi::IDevice* device, FogApplyPassState& state) {
    if (state.initialized || !device)
        return;
    if (!GEnv.Render->GetShaderLoader())
        return;

    auto vsResult = GEnv.Render->GetShaderLoader()->LoadVertexShader("fullscreen");
    auto psResult = GEnv.Render->GetShaderLoader()->LoadPixelShader("fog_apply");
    if (!vsResult.handle || !psResult.handle) {
        state.initialized = true;
        return;
    }

    auto& cache = GetPassResourceCache();
    state.bindingLayout = cache.GetOrCreateBindingLayoutFromReflection(*vsResult.reflection, *psResult.reflection, device);
    if (state.bindingLayout) {
        nvrhi::GraphicsPipelineDesc pipeDesc;
        pipeDesc.setVertexShader(vsResult.handle);
        pipeDesc.setPixelShader(psResult.handle);
        pipeDesc.addBindingLayout(state.bindingLayout);
        pipeDesc.setPrimType(nvrhi::PrimitiveType::TriangleList);
        pipeDesc.renderState.blendState.targets[0].setBlendEnable(false);
        pipeDesc.renderState.depthStencilState.setDepthTestEnable(false);
        pipeDesc.renderState.depthStencilState.setDepthWriteEnable(false);
        pipeDesc.renderState.rasterState.setCullMode(nvrhi::RasterCullMode::None);

        nvrhi::FramebufferInfoEx fbInfo;
        fbInfo.addColorFormat(nvrhi::Format::RGBA16_FLOAT);
        state.pipeline = cache.GetOrCreatePipeline("FogApply", pipeDesc, fbInfo, device);
    }
    state.initialized = true;
}

VirtualResourceHandle setupFogApplyPass(
    FrameGraph& fg,
    fg::RenderDevice* device,
    VirtualResourceHandle sceneColor,
    VirtualResourceHandle depth,
    VirtualResourceHandle material,
    u32 width,
    u32 height,
    FogApplyPassState& passState)
{
    if (!sceneColor.is_valid() || !depth.is_valid() || !material.is_valid())
        return sceneColor;
    if (device && device->GetNVRHIDevice())
        InitializeFogApplyPass(device->GetNVRHIDevice(), passState);
    if (!passState.pipeline || !passState.bindingLayout)
        return sceneColor;

    ResourceDesc outputDesc;
    outputDesc.type = ResourceDesc::Type::Texture2D;
    outputDesc.width = width;
    outputDesc.height = height;
    outputDesc.format = nvrhi::Format::RGBA16_FLOAT;
    outputDesc.isRenderTarget = true;
    outputDesc.isUAV = true;
    outputDesc.isTransient = true;
    outputDesc.debugName = "rt_FogApplied";
    VirtualResourceHandle outputHandle = fg.CreateTexture("rt_FogApplied", outputDesc);

    auto& passData = fg.addCallbackPass<FogApplyData>(
        "FogApply",
        [sceneColor, depth, material, outputHandle, width, height, &passState](FrameGraph& builder, PassHandle passHandle, FogApplyData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);
            data.width = width;
            data.height = height;
            data.passState = &passState;
            data.sceneInput = passBuilder.read(sceneColor, ResourceState::ShaderResource);
            data.depthInput = passBuilder.read(depth, ResourceState::ShaderResource);
            data.materialInput = passBuilder.read(material, ResourceState::ShaderResource);
            data.output = passBuilder.write(outputHandle, ResourceState::RenderTarget);
        },
        [](const FogApplyData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto* sceneTex = fg.GetPhysicalTexture(data.sceneInput);
            auto* depthTex = fg.GetPhysicalTexture(data.depthInput);
            auto* materialTex = fg.GetPhysicalTexture(data.materialInput);
            auto* outputTex = fg.GetPhysicalTexture(data.output);
            if (!cmdList || !sceneTex || !depthTex || !materialTex || !outputTex)
                return;

            auto* ps = data.passState;
            nvrhi::IDevice* nvDevice = cmdList->getDevice();
            auto& cache = GetPassResourceCache();
            auto staticGlobalsCB = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), ctx->GetDevice());
            auto* vsRefl = GEnv.Render->GetShaderLoader()->GetCachedReflection("fullscreen", ".vs");
            auto* psRefl = GEnv.Render->GetShaderLoader()->GetCachedReflection("fog_apply", ".ps");
            if (!vsRefl || !psRefl)
                return;

            BindingSetBuilder bsb(*vsRefl, *psRefl, nvDevice, "FogApply");
            bsb.ConstantBuffer("static_globals", staticGlobalsCB)
               .Texture("g_Scene", sceneTex)
               .Texture("g_Depth", depthTex)
               .Texture("g_Material", materialTex);
            auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), ps->bindingLayout, nvDevice);

            nvrhi::FramebufferDesc fbDesc;
            fbDesc.addColorAttachment(outputTex);
            auto framebuffer = cache.GetOrCreateFramebuffer(fbDesc, nvDevice);

            nvrhi::GraphicsState state;
            state.pipeline = ps->pipeline;
            state.framebuffer = framebuffer;
            state.viewport.addViewportAndScissorRect(nvrhi::Viewport(float(data.width), float(data.height)));
            state.addBindingSet(bindingSet);
            cmdList->setGraphicsState(state);
            cmdList->draw(nvrhi::DrawArguments().setVertexCount(3));
        }
    );

    return passData.output;
}

}
