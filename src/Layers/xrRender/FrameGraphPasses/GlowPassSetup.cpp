#include "stdafx.h"
#include "GlowPassSetup.h"
#include "ShaderConstants.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"

namespace xray::render::fg::passes
{
using namespace framegraph;

struct GlowVertex {
    Fvector position;
    Fvector2 uv;
    Fvector4 color;
};

static bool EnsureGlowPipeline(nvrhi::IDevice* nv, GlowPassState& state)
{
    if (state.pipeline && state.layout)
        return true;
    if (state.initialized)
        return false;
    state.initialized = true;

    auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    if (!nv || !loader)
        return false;

    auto vs = loader->LoadVertexShader("glow_billboard");
    auto ps = loader->LoadPixelShader("glow_billboard");
    if (!vs.handle || !ps.handle || !vs.reflection || !ps.reflection)
        return false;

    auto& cache = GetPassResourceCache();
    state.layout = cache.GetOrCreateBindingLayoutFromReflection(*vs.reflection, *ps.reflection, nv);
    if (!state.layout)
        return false;

    nvrhi::GraphicsPipelineDesc pipe;
    pipe.setVertexShader(vs.handle);
    pipe.setPixelShader(ps.handle);
    pipe.addBindingLayout(state.layout);
    pipe.setPrimType(nvrhi::PrimitiveType::TriangleList);
    auto& blend = pipe.renderState.blendState.targets[0];
    blend.setBlendEnable(true);
    blend.setSrcBlend(nvrhi::BlendFactor::One);
    blend.setDestBlend(nvrhi::BlendFactor::One);
    pipe.renderState.depthStencilState.setDepthTestEnable(false);
    pipe.renderState.depthStencilState.setDepthWriteEnable(false);
    pipe.renderState.rasterState.setCullMode(nvrhi::RasterCullMode::None);

    nvrhi::VertexAttributeDesc attrs[3] = {};
    const u32 stride = sizeof(GlowVertex);
    attrs[0].name = "POSITION"; attrs[0].format = nvrhi::Format::RGB32_FLOAT; attrs[0].offset = 0; attrs[0].elementStride = stride;
    attrs[1].name = "TEXCOORD0"; attrs[1].format = nvrhi::Format::RG32_FLOAT; attrs[1].offset = 12; attrs[1].elementStride = stride;
    attrs[2].name = "COLOR0"; attrs[2].format = nvrhi::Format::RGBA32_FLOAT; attrs[2].offset = 20; attrs[2].elementStride = stride;
    auto inputLayout = cache.GetOrCreateInputLayout(attrs, 3, vs.handle, nv);
    if (!inputLayout)
        return false;
    pipe.inputLayout = inputLayout;

    nvrhi::FramebufferInfoEx fbInfo;
    fbInfo.addColorFormat(nvrhi::Format::RGBA16_FLOAT);
    state.pipeline = cache.GetOrCreatePipeline("GlowBillboard", pipe, fbInfo, nv);
    return state.pipeline != nullptr;
}

VirtualResourceHandle setupGlowPass(FrameGraph& fg, fg::RenderDevice* device, VirtualResourceHandle sceneColor,
    VirtualResourceHandle depth, const xr_vector<GlowSprite>& sprites, u32 width, u32 height, GlowPassState& state)
{
    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!sceneColor.is_valid() || !depth.is_valid() || sprites.empty() || !nvDevice
        || !EnsureGlowPipeline(nvDevice, state))
        return sceneColor;

    struct Data {
        VirtualResourceHandle scene, depth;
        xr_vector<GlowVertex> verts;
        u32 width, height;
        fg::RenderDevice* device;
        GlowPassState* state;
    };

    auto& pass = fg.addCallbackPass<Data>("Glow",
        [sceneColor, depth, sprites, width, height, device, &state](FrameGraph& builder, PassHandle ph, Data& data) {
            RenderPassBuilder b(builder, ph);
            data.scene = b.readWrite(sceneColor, ResourceState::RenderTarget);
            data.depth = b.read(depth, ResourceState::ShaderResource);
            data.width = width;
            data.height = height;
            data.device = device;
            data.state = &state;
            Fvector right, up;
            right.set(Device.vCameraRight);
            up.set(Device.vCameraTop);
            for (const GlowSprite& sprite : sprites)
            {
                const float r = std::max(sprite.radius, 0.05f);
                Fvector dx, dy;
                dx.mul(right, r);
                dy.mul(up, r);
                GlowVertex q[4];
                q[0].position.sub(sprite.position, dx).sub(dy);
                q[1].position.add(sprite.position, dx).sub(dy);
                q[2].position.add(sprite.position, dx).add(dy);
                q[3].position.sub(sprite.position, dx).add(dy);
                q[0].uv.set(0, 1); q[1].uv.set(1, 1); q[2].uv.set(1, 0); q[3].uv.set(0, 0);
                for (auto& v : q) v.color = sprite.color;
                data.verts.push_back(q[0]); data.verts.push_back(q[1]); data.verts.push_back(q[2]);
                data.verts.push_back(q[0]); data.verts.push_back(q[2]); data.verts.push_back(q[3]);
            }
        },
        [](const Data& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            auto* cmd = ctx->GetCommandList();
            auto* scene = fg.GetPhysicalTexture(data.scene);
            auto* depth = fg.GetPhysicalTexture(data.depth);
            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            nvrhi::IDevice* nv = cmd ? cmd->getDevice() : nullptr;
            if (!cmd || !scene || !depth || !loader || !nv || data.verts.empty() || !data.state)
                return;

            auto* vsRefl = loader->GetCachedReflection("glow_billboard", ".vs");
            auto* psRefl = loader->GetCachedReflection("glow_billboard", ".ps");
            if (!vsRefl || !psRefl || !data.state->pipeline || !data.state->layout)
                return;

            const size_t neededBytes = data.verts.size() * sizeof(GlowVertex);
            if (!data.state->vb || data.state->vbCapacity < neededBytes)
            {
                nvrhi::BufferDesc vbDesc;
                vbDesc.byteSize = std::max<size_t>(neededBytes, 4096u);
                vbDesc.isVertexBuffer = true;
                vbDesc.initialState = nvrhi::ResourceStates::VertexBuffer;
                vbDesc.keepInitialState = true;
                vbDesc.debugName = "GlowVB";
                data.state->vb = nv->createBuffer(vbDesc);
                data.state->vbCapacity = data.state->vb ? vbDesc.byteSize : 0;
            }
            if (!data.state->vb)
                return;
            cmd->writeBuffer(data.state->vb, data.verts.data(), neededBytes);

            auto& cache = GetPassResourceCache();
            auto* globals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), data.device);
            BindingSetBuilder bsb(*vsRefl, *psRefl, nv, "Glow");
            bsb.ConstantBuffer("static_globals", globals).Texture("g_Depth", depth);
            auto binding = cache.GetOrCreateBindingSet(bsb.Build(), data.state->layout, nv);
            if (!binding)
                return;

            nvrhi::FramebufferDesc fb;
            fb.addColorAttachment(scene);
            nvrhi::GraphicsState gs;
            gs.pipeline = data.state->pipeline;
            gs.framebuffer = cache.GetOrCreateFramebuffer(fb, nv);
            gs.viewport.addViewportAndScissorRect(nvrhi::Viewport(float(data.width), float(data.height)));
            gs.addBindingSet(binding);
            gs.addVertexBuffer(nvrhi::VertexBufferBinding(data.state->vb));
            cmd->setGraphicsState(gs);
            cmd->draw(nvrhi::DrawArguments().setVertexCount(u32(data.verts.size())));
        });
    return pass.scene;
}

}
