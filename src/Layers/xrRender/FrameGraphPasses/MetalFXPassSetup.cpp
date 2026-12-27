#include "stdafx.h"
#include "MetalFXPassSetup.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/xrRender_console.h"
#include "xrEngine/device.h"
#include "xrEngine/IGame_Persistent.h"
#include <algorithm>
#include <cstring>

namespace xray::render::fg::passes
{
using namespace framegraph;

MetalFXPassState::~MetalFXPassState()
{
#ifdef XRAY_USE_METAL
    mfx::Destroy(temporal);
    mfx::Destroy(denoiser);
    mfx::Destroy(interpolator);
#endif
}

bool MetalFXSupported(fg::RenderDevice* device, MetalFXFeature feature)
{
#ifdef XRAY_USE_METAL
    if (!device || !device->GetNVRHIDevice() || device->GetNVRHIDevice()->getGraphicsAPI() != nvrhi::GraphicsAPI::METAL3)
        return false;
    static int cached[3] = { -1, -1, -1 };
    int& value = cached[int(feature)];
    if (value < 0)
    {
        const auto mfxFeature = feature == MetalFXFeature::Upscale ? mfx::Feature::TemporalScaler :
            feature == MetalFXFeature::Denoise ? mfx::Feature::DenoisedScaler : mfx::Feature::FrameInterpolator;
        value = mfx::IsSupported(device->GetNVRHIDevice(), mfxFeature) ? 1 : 0;
    }
    return value != 0;
#else
    (void)device;
    (void)feature;
    return false;
#endif
}

float MetalFXMaxScale(fg::RenderDevice* device)
{
#ifdef XRAY_USE_METAL
    return device && device->GetNVRHIDevice() ? mfx::MaxScale(device->GetNVRHIDevice()) : 1.f;
#else
    (void)device;
    return 1.f;
#endif
}

#ifdef XRAY_USE_METAL
namespace
{
void MetalFXJitter(const ViewFrame& view, float& x, float& y, float& motionSign)
{
    // MetalFX wants the sample position inside the pixel; the projection shifted the image content by +jitter.
    x = (ps_r_mfx_flip & 1) ? view.jitterX : -view.jitterX;
    y = (ps_r_mfx_flip & 2) ? view.jitterY : -view.jitterY;
    motionSign = (ps_r_mfx_flip & 4) ? -1.f : 1.f;
}

void CopyOrClear(nvrhi::ICommandList* cmdList, nvrhi::ITexture* output, nvrhi::ITexture* input)
{
    if (!cmdList || !output)
        return;
    if (input && input->getDesc().width == output->getDesc().width && input->getDesc().height == output->getDesc().height)
        cmdList->copyTexture(output, nvrhi::TextureSlice(), input, nvrhi::TextureSlice());
    else
        cmdList->clearTextureFloat(output, nvrhi::AllSubresources, nvrhi::Color(0.f));
}

struct MetalFXUpscaleData
{
    VirtualResourceHandle color, depth, motion, output;
    MetalFXPassState* state = nullptr;
    mfx::TemporalDesc desc;
    mfx::TemporalInputs inputs;
};

struct MetalFXDenoiseData
{
    VirtualResourceHandle color, depth, motion, diffuse, specular, normal, roughness, output;
    MetalFXPassState* state = nullptr;
    mfx::DenoisedDesc desc;
    mfx::DenoisedInputs inputs;
};

struct MetalFXGuideData
{
    VirtualResourceHandle baseColor, normal, albedoMetallic, normalRoughness, depth, motion;
    VirtualResourceHandle diffuseAlbedo, specularAlbedo, outNormal, roughness, outDepth, outMotion;
    MetalFXPassState* state = nullptr;
    fg::RenderDevice* device = nullptr;
    u32 width = 0, height = 0, rtWidth = 0, rtHeight = 0, fullWidth = 0, fullHeight = 0;
};

struct MetalFXFrameGenData
{
    VirtualResourceHandle color, prevColor, depth, motion, ui, output, backbuffer, present;
    MetalFXPassState* state = nullptr;
    mfx::InterpolatorDesc desc;
    mfx::InterpolatorInputs inputs;
    bool historyValid = false;
};

bool EnsureGuidePipeline(fg::RenderDevice* device, MetalFXPassState& state)
{
    if (state.guidePipeline && state.guideLayout && state.guideCB)
        return true;
    auto* shaderLoader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!shaderLoader || !nvDevice)
        return false;
    auto csResult = shaderLoader->LoadComputeShader("mfx_guides");
    if (!csResult.handle)
        return false;
    auto& cache = GetPassResourceCache();
    state.guideLayout = cache.GetOrCreateBindingLayoutFromReflection(*csResult.reflection, nvDevice);
    nvrhi::ComputePipelineDesc pipeDesc;
    pipeDesc.CS = csResult.handle;
    pipeDesc.bindingLayouts = { state.guideLayout };
    state.guidePipeline = cache.GetOrCreateComputePipeline("MetalFXGuides", pipeDesc, nvDevice);
    state.guideCB = cache.GetOrCreateVolatileCB("MetalFX", "MetalFXGuideCB", 32, device);
    return state.guidePipeline && state.guideLayout && state.guideCB;
}

VirtualResourceHandle CreateGuideTarget(FrameGraph& fg, const char* name, u32 width, u32 height, nvrhi::Format format)
{
    ResourceDesc desc;
    desc.type = ResourceDesc::Type::Texture2D;
    desc.width = width;
    desc.height = height;
    desc.format = format;
    desc.isUAV = true;
    desc.isTransient = true;
    desc.debugName = name;
    return fg.CreateTexture(name, desc);
}
}
#endif

VirtualResourceHandle setupMetalFXUpscalePass(FrameGraph& fg, fg::RenderDevice* device, MetalFXPassState& state,
    VirtualResourceHandle color, VirtualResourceHandle depth, VirtualResourceHandle motion, const ViewFrame& view,
    bool reset)
{
#ifdef XRAY_USE_METAL
    if (!device || !color.is_valid() || !depth.is_valid() || !motion.is_valid())
        return color;

    ResourceDesc outDesc;
    outDesc.type = ResourceDesc::Type::Texture2D;
    outDesc.width = view.displayWidth;
    outDesc.height = view.displayHeight;
    outDesc.format = nvrhi::Format::RGBA16_FLOAT;
    outDesc.isRenderTarget = true;
    outDesc.isUAV = true;
    outDesc.isTransient = true;
    outDesc.debugName = "rt_MetalFXUpscaled";
    const auto output = fg.CreateTexture("rt_MetalFXUpscaled", outDesc);

    mfx::TemporalDesc desc;
    desc.color = fg.GetResourceDesc(color).format;
    desc.depth = fg.GetResourceDesc(depth).format;
    desc.motion = fg.GetResourceDesc(motion).format;
    desc.output = outDesc.format;
    desc.inputWidth = view.width;
    desc.inputHeight = view.height;
    desc.outputWidth = view.displayWidth;
    desc.outputHeight = view.displayHeight;

    mfx::TemporalInputs inputs;
    MetalFXJitter(view, inputs.jitterX, inputs.jitterY, inputs.motionSign);
    inputs.reset = reset;

    auto& pass = fg.addCallbackPass<MetalFXUpscaleData>("MetalFX Upscale",
        [&](FrameGraph& builder, PassHandle passHandle, MetalFXUpscaleData& data)
        {
            RenderPassBuilder pb(builder, passHandle);
            data.color = pb.read(color, ResourceState::ShaderResource);
            data.depth = pb.read(depth, ResourceState::ShaderResource);
            data.motion = pb.read(motion, ResourceState::ShaderResource);
            data.output = pb.write(output, ResourceState::UnorderedAccess);
            data.state = &state;
            data.desc = desc;
            data.inputs = inputs;
        },
        [](const MetalFXUpscaleData& data, const FrameGraph& fg, fg::RenderContext* ctx)
        {
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto& state = *data.state;
            if (!(state.temporalDesc == data.desc))
            {
                if (state.temporal)
                    cmdList->getDevice()->waitForIdle();
                mfx::Destroy(state.temporal);
                state.temporal = mfx::CreateTemporalScaler(cmdList->getDevice(), data.desc);
                state.temporalDesc = data.desc;
            }
            mfx::TemporalInputs inputs = data.inputs;
            inputs.color = fg.GetPhysicalTexture(data.color);
            inputs.depth = fg.GetPhysicalTexture(data.depth);
            inputs.motion = fg.GetPhysicalTexture(data.motion);
            inputs.output = fg.GetPhysicalTexture(data.output);
            if (!mfx::Encode(state.temporal, cmdList, inputs))
                CopyOrClear(cmdList, inputs.output, inputs.color);
        });
    return pass.output;
#else
    (void)fg; (void)device; (void)state; (void)depth; (void)motion; (void)view; (void)reset;
    return color;
#endif
}

MetalFXGuideOutputs setupMetalFXGuidePass(FrameGraph& fg, fg::RenderDevice* device, MetalFXPassState& state,
    const MetalFXGuideInputs& in, u32 width, u32 height)
{
#ifdef XRAY_USE_METAL
    MetalFXGuideOutputs out;
    if (!device || !in.baseColor.is_valid() || !in.normal.is_valid() || !in.albedoMetallic.is_valid() ||
        !in.normalRoughness.is_valid() || !in.depth.is_valid() || !in.motion.is_valid() || !EnsureGuidePipeline(device, state))
        return out;

    const auto& rtDesc = fg.GetResourceDesc(in.albedoMetallic);
    const auto& fullDesc = fg.GetResourceDesc(in.baseColor);
    out.diffuseAlbedo = CreateGuideTarget(fg, "rt_MetalFXDiffuseAlbedo", width, height, nvrhi::Format::RGBA16_FLOAT);
    out.specularAlbedo = CreateGuideTarget(fg, "rt_MetalFXSpecularAlbedo", width, height, nvrhi::Format::RGBA16_FLOAT);
    out.normal = CreateGuideTarget(fg, "rt_MetalFXNormal", width, height, nvrhi::Format::RGBA16_FLOAT);
    out.roughness = CreateGuideTarget(fg, "rt_MetalFXRoughness", width, height, nvrhi::Format::R16_FLOAT);
    out.depth = CreateGuideTarget(fg, "rt_MetalFXDepth", width, height, nvrhi::Format::R32_FLOAT);
    out.motion = CreateGuideTarget(fg, "rt_MetalFXMotion", width, height, nvrhi::Format::RG16_FLOAT);

    fg.addCallbackPass<MetalFXGuideData>("MetalFX Guides",
        [&](FrameGraph& builder, PassHandle passHandle, MetalFXGuideData& data)
        {
            RenderPassBuilder pb(builder, passHandle);
            data.baseColor = pb.read(in.baseColor, ResourceState::ShaderResource);
            data.normal = pb.read(in.normal, ResourceState::ShaderResource);
            data.albedoMetallic = pb.read(in.albedoMetallic, ResourceState::ShaderResource);
            data.normalRoughness = pb.read(in.normalRoughness, ResourceState::ShaderResource);
            data.depth = pb.read(in.depth, ResourceState::ShaderResource);
            data.motion = pb.read(in.motion, ResourceState::ShaderResource);
            data.diffuseAlbedo = pb.write(out.diffuseAlbedo, ResourceState::UnorderedAccess);
            data.specularAlbedo = pb.write(out.specularAlbedo, ResourceState::UnorderedAccess);
            data.outNormal = pb.write(out.normal, ResourceState::UnorderedAccess);
            data.roughness = pb.write(out.roughness, ResourceState::UnorderedAccess);
            data.outDepth = pb.write(out.depth, ResourceState::UnorderedAccess);
            data.outMotion = pb.write(out.motion, ResourceState::UnorderedAccess);
            data.state = &state;
            data.device = device;
            data.width = width;
            data.height = height;
            data.rtWidth = rtDesc.width;
            data.rtHeight = rtDesc.height;
            data.fullWidth = fullDesc.width;
            data.fullHeight = fullDesc.height;
        },
        [](const MetalFXGuideData& data, const FrameGraph& fg, fg::RenderContext* ctx)
        {
            auto* baseColor = fg.GetPhysicalTexture(data.baseColor);
            auto* normal = fg.GetPhysicalTexture(data.normal);
            auto* albedoMetallic = fg.GetPhysicalTexture(data.albedoMetallic);
            auto* normalRoughness = fg.GetPhysicalTexture(data.normalRoughness);
            auto* depth = fg.GetPhysicalTexture(data.depth);
            auto* motion = fg.GetPhysicalTexture(data.motion);
            auto* diffuseAlbedo = fg.GetPhysicalTexture(data.diffuseAlbedo);
            auto* specularAlbedo = fg.GetPhysicalTexture(data.specularAlbedo);
            auto* outNormal = fg.GetPhysicalTexture(data.outNormal);
            auto* roughness = fg.GetPhysicalTexture(data.roughness);
            auto* outDepth = fg.GetPhysicalTexture(data.outDepth);
            auto* outMotion = fg.GetPhysicalTexture(data.outMotion);
            if (!baseColor || !normal || !albedoMetallic || !normalRoughness || !depth || !motion || !diffuseAlbedo ||
                !specularAlbedo || !outNormal || !roughness || !outDepth || !outMotion)
                return;

            auto* reflection = GEnv.Render->GetShaderLoader()->GetCachedReflection("mfx_guides", ".cs");
            if (!reflection)
                return;

            struct Constants { u32 width, height, rtWidth, rtHeight, fullWidth, fullHeight, pad0, pad1; } cb{
                data.width, data.height, data.rtWidth, data.rtHeight, data.fullWidth, data.fullHeight, 0, 0 };
            nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            cmdList->writeBuffer(data.state->guideCB, &cb, sizeof(cb));

            BindingSetBuilder bsb(*reflection, nvDevice, "MetalFX.Guides");
            bsb.ConstantBuffer("MetalFXGuideParams", data.state->guideCB);
            bsb.Texture("t_BaseColor", baseColor);
            bsb.Texture("t_Normal", normal);
            bsb.Texture("t_AlbedoMetallic", albedoMetallic);
            bsb.Texture("t_NormalRoughness", normalRoughness);
            bsb.Texture("t_Depth", depth);
            bsb.Texture("t_Motion", motion);
            bsb.TextureUAV("u_DiffuseAlbedo", diffuseAlbedo);
            bsb.TextureUAV("u_SpecularAlbedo", specularAlbedo);
            bsb.TextureUAV("u_Normal", outNormal);
            bsb.TextureUAV("u_Roughness", roughness);
            bsb.TextureUAV("u_Depth", outDepth);
            bsb.TextureUAV("u_Motion", outMotion);
            auto bindingSet = GetPassResourceCache().GetOrCreateBindingSet(bsb.Build(), data.state->guideLayout, nvDevice);
            if (!bindingSet)
                return;

            nvrhi::ComputeState cs;
            cs.pipeline = data.state->guidePipeline;
            cs.bindings = { bindingSet };
            cmdList->setComputeState(cs);
            cmdList->dispatch((data.width + 7) / 8, (data.height + 7) / 8, 1);
        });
    return out;
#else
    (void)fg; (void)device; (void)state; (void)in; (void)width; (void)height;
    return {};
#endif
}

VirtualResourceHandle setupMetalFXDenoisePass(FrameGraph& fg, fg::RenderDevice* device, MetalFXPassState& state,
    const MetalFXDenoiseInputs& in, const ViewFrame& view, bool reset)
{
#ifdef XRAY_USE_METAL
    if (!device || !in.color.is_valid() || !in.depth.is_valid() || !in.motion.is_valid() || !in.diffuseAlbedo.is_valid() ||
        !in.specularAlbedo.is_valid() || !in.normal.is_valid() || !in.roughness.is_valid())
        return in.color;
    const auto& colorDesc = fg.GetResourceDesc(in.color);

    ResourceDesc outDesc;
    outDesc.type = ResourceDesc::Type::Texture2D;
    outDesc.width = colorDesc.width;
    outDesc.height = colorDesc.height;
    outDesc.format = nvrhi::Format::RGBA16_FLOAT;
    outDesc.isRenderTarget = true;
    outDesc.isUAV = true;
    outDesc.isTransient = true;
    outDesc.debugName = "rt_MetalFXDenoised";
    const auto output = fg.CreateTexture("rt_MetalFXDenoised", outDesc);

    mfx::DenoisedDesc desc;
    desc.base.color = colorDesc.format;
    desc.base.depth = fg.GetResourceDesc(in.depth).format;
    desc.base.motion = fg.GetResourceDesc(in.motion).format;
    desc.base.output = outDesc.format;
    desc.base.inputWidth = desc.base.outputWidth = colorDesc.width;
    desc.base.inputHeight = desc.base.outputHeight = colorDesc.height;
    desc.diffuseAlbedo = fg.GetResourceDesc(in.diffuseAlbedo).format;
    desc.specularAlbedo = fg.GetResourceDesc(in.specularAlbedo).format;
    desc.normal = fg.GetResourceDesc(in.normal).format;
    desc.roughness = fg.GetResourceDesc(in.roughness).format;

    mfx::DenoisedInputs inputs;
    MetalFXJitter(view, inputs.base.jitterX, inputs.base.jitterY, inputs.base.motionSign);
    if (view.width)
        inputs.base.jitterX *= float(colorDesc.width) / float(view.width);
    if (view.height)
        inputs.base.jitterY *= float(colorDesc.height) / float(view.height);
    inputs.base.reset = reset;
    // Fmatrix is row-major for row vectors, which is the same memory as a column-major simd matrix.
    std::memcpy(inputs.worldToView, &view.view, sizeof(inputs.worldToView));
    std::memcpy(inputs.viewToClip, &view.project, sizeof(inputs.viewToClip));

    auto& pass = fg.addCallbackPass<MetalFXDenoiseData>("MetalFX Denoise",
        [&](FrameGraph& builder, PassHandle passHandle, MetalFXDenoiseData& data)
        {
            RenderPassBuilder pb(builder, passHandle);
            data.color = pb.read(in.color, ResourceState::ShaderResource);
            data.depth = pb.read(in.depth, ResourceState::ShaderResource);
            data.motion = pb.read(in.motion, ResourceState::ShaderResource);
            data.diffuse = pb.read(in.diffuseAlbedo, ResourceState::ShaderResource);
            data.specular = pb.read(in.specularAlbedo, ResourceState::ShaderResource);
            data.normal = pb.read(in.normal, ResourceState::ShaderResource);
            data.roughness = pb.read(in.roughness, ResourceState::ShaderResource);
            data.output = pb.write(output, ResourceState::UnorderedAccess);
            data.state = &state;
            data.desc = desc;
            data.inputs = inputs;
        },
        [](const MetalFXDenoiseData& data, const FrameGraph& fg, fg::RenderContext* ctx)
        {
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto& state = *data.state;
            if (!(state.denoisedDesc == data.desc))
            {
                if (state.denoiser)
                    cmdList->getDevice()->waitForIdle();
                mfx::Destroy(state.denoiser);
                state.denoiser = mfx::CreateDenoisedScaler(cmdList->getDevice(), data.desc);
                state.denoisedDesc = data.desc;
            }
            mfx::DenoisedInputs inputs = data.inputs;
            inputs.base.color = fg.GetPhysicalTexture(data.color);
            inputs.base.depth = fg.GetPhysicalTexture(data.depth);
            inputs.base.motion = fg.GetPhysicalTexture(data.motion);
            inputs.base.output = fg.GetPhysicalTexture(data.output);
            inputs.diffuseAlbedo = fg.GetPhysicalTexture(data.diffuse);
            inputs.specularAlbedo = fg.GetPhysicalTexture(data.specular);
            inputs.normal = fg.GetPhysicalTexture(data.normal);
            inputs.roughness = fg.GetPhysicalTexture(data.roughness);
            if (!mfx::Encode(state.denoiser, cmdList, inputs))
                CopyOrClear(cmdList, inputs.base.output, inputs.base.color);
        });
    return pass.output;
#else
    (void)fg; (void)device; (void)state; (void)view; (void)reset;
    return in.color;
#endif
}

VirtualResourceHandle setupMetalFXFrameGenPass(FrameGraph& fg, fg::RenderDevice* device, MetalFXPassState& state,
    VirtualResourceHandle displayColor, VirtualResourceHandle depth, VirtualResourceHandle motion,
    VirtualResourceHandle ui, VirtualResourceHandle backbuffer, const ViewFrame& view, bool reset)
{
#ifdef XRAY_USE_METAL
    if (!device || !displayColor.is_valid() || !depth.is_valid() || !motion.is_valid() || !backbuffer.is_valid())
        return displayColor;

    const auto& displayDesc = fg.GetResourceDesc(displayColor);
    const auto& depthDesc = fg.GetResourceDesc(depth);
    ResourceDesc historyDesc;
    historyDesc.type = ResourceDesc::Type::Texture2D;
    historyDesc.width = displayDesc.width;
    historyDesc.height = displayDesc.height;
    historyDesc.format = displayDesc.format;
    historyDesc.isRenderTarget = true;
    historyDesc.isUAV = true;
    const auto history = fg.ImportHistoryTexture("rt_MetalFXDisplay", historyDesc);

    nvrhi::IDevice* nvDevice = device->GetNVRHIDevice();
    if (!state.interpolated || state.interpolated->getDesc().width != displayDesc.width ||
        state.interpolated->getDesc().height != displayDesc.height || state.interpolated->getDesc().format != displayDesc.format)
    {
        nvrhi::TextureDesc tex;
        tex.width = displayDesc.width;
        tex.height = displayDesc.height;
        tex.format = displayDesc.format;
        tex.isUAV = true;
        tex.isShaderResource = true;
        tex.initialState = nvrhi::ResourceStates::UnorderedAccess;
        tex.keepInitialState = true;
        tex.debugName = "rt_MetalFXInterpolated";
        state.interpolated = nvDevice->createTexture(tex);
    }
    if (!state.interpolated)
        return displayColor;

    ResourceDesc interpolatedDesc = historyDesc;
    interpolatedDesc.isImported = true;
    interpolatedDesc.isTransient = false;
    interpolatedDesc.debugName = "rt_MetalFXInterpolated";
    const auto interpolated = fg.ImportTexture("rt_MetalFXInterpolated", state.interpolated.Get(), interpolatedDesc);

    mfx::InterpolatorDesc desc;
    desc.color = displayDesc.format;
    desc.output = displayDesc.format;
    desc.depth = depthDesc.format;
    desc.motion = fg.GetResourceDesc(motion).format;
    desc.ui = ui.is_valid() ? fg.GetResourceDesc(ui).format : nvrhi::Format::RGBA8_UNORM;
    desc.inputWidth = depthDesc.width;
    desc.inputHeight = depthDesc.height;
    desc.outputWidth = displayDesc.width;
    desc.outputHeight = displayDesc.height;

    mfx::InterpolatorInputs inputs;
    MetalFXJitter(view, inputs.jitterX, inputs.jitterY, inputs.motionSign);
    inputs.deltaTime = std::max(Device.fTimeDeltaReal, 1.0e-4f);
    inputs.nearPlane = VIEWPORT_NEAR;
    inputs.farPlane = g_pGamePersistent ? g_pGamePersistent->Environment().CurrentEnv.far_plane : 1000.f;
    inputs.fovDegrees = Device.fFOV;
    inputs.aspect = displayDesc.height ? float(displayDesc.width) / float(displayDesc.height) : 1.f;
    inputs.reset = reset || !history.previousValid;

    const bool historyValid = history.previousValid && !reset;
    const auto present = historyValid ? interpolated : history.current;

    struct CopyData
    {
        VirtualResourceHandle source, dest, display, history;
    };
    fg.addCallbackPass<CopyData>("MetalFX Display History",
        [&](FrameGraph& builder, PassHandle passHandle, CopyData& data)
        {
            RenderPassBuilder pb(builder, passHandle);
            data.display = pb.read(displayColor, ResourceState::CopySource);
            data.history = pb.write(history.current, ResourceState::CopyDest);
        },
        [](const CopyData& data, const FrameGraph& fg, fg::RenderContext* ctx)
        {
            auto* source = fg.GetPhysicalTexture(data.display);
            auto* dest = fg.GetPhysicalTexture(data.history);
            if (source && dest)
                ctx->GetCommandList()->copyTexture(dest, nvrhi::TextureSlice(), source, nvrhi::TextureSlice());
        });

    fg.addCallbackPass<MetalFXFrameGenData>("MetalFX Frame Interpolate",
        [&](FrameGraph& builder, PassHandle passHandle, MetalFXFrameGenData& data)
        {
            RenderPassBuilder pb(builder, passHandle);
            data.color = pb.read(history.current, ResourceState::ShaderResource);
            data.prevColor = pb.read(history.previous, ResourceState::ShaderResource);
            data.depth = pb.read(depth, ResourceState::ShaderResource);
            data.motion = pb.read(motion, ResourceState::ShaderResource);
            if (ui.is_valid())
                data.ui = pb.read(ui, ResourceState::ShaderResource);
            data.output = pb.write(interpolated, ResourceState::UnorderedAccess);
            data.state = &state;
            data.desc = desc;
            data.inputs = inputs;
            data.historyValid = historyValid;
        },
        [](const MetalFXFrameGenData& data, const FrameGraph& fg, fg::RenderContext* ctx)
        {
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto& state = *data.state;
            auto* output = fg.GetPhysicalTexture(data.output);
            auto* color = fg.GetPhysicalTexture(data.color);
            if (!data.historyValid)
            {
                CopyOrClear(cmdList, output, color);
                return;
            }
            if (!(state.interpolatorDesc == data.desc))
            {
                if (state.interpolator)
                    cmdList->getDevice()->waitForIdle();
                mfx::Destroy(state.interpolator);
                state.interpolator = mfx::CreateFrameInterpolator(cmdList->getDevice(), data.desc);
                state.interpolatorDesc = data.desc;
            }
            mfx::InterpolatorInputs inputs = data.inputs;
            inputs.color = color;
            inputs.prevColor = fg.GetPhysicalTexture(data.prevColor);
            inputs.depth = fg.GetPhysicalTexture(data.depth);
            inputs.motion = fg.GetPhysicalTexture(data.motion);
            inputs.ui = data.ui.is_valid() ? fg.GetPhysicalTexture(data.ui) : nullptr;
            inputs.output = output;
            if (!mfx::Encode(state.interpolator, cmdList, inputs))
                CopyOrClear(cmdList, output, color);
        });

    fg.addCallbackPass<CopyData>("MetalFX Present Copy",
        [&](FrameGraph& builder, PassHandle passHandle, CopyData& data)
        {
            RenderPassBuilder pb(builder, passHandle);
            data.source = pb.read(present, ResourceState::CopySource);
            data.dest = pb.write(backbuffer, ResourceState::CopyDest);
        },
        [](const CopyData& data, const FrameGraph& fg, fg::RenderContext* ctx)
        {
            auto* source = fg.GetPhysicalTexture(data.source);
            auto* dest = fg.GetPhysicalTexture(data.dest);
            if (source && dest)
                ctx->GetCommandList()->copyTexture(dest, nvrhi::TextureSlice(), source, nvrhi::TextureSlice());
        });
    return history.current;
#else
    (void)fg; (void)device; (void)state; (void)depth; (void)motion; (void)ui; (void)backbuffer; (void)view; (void)reset;
    return displayColor;
#endif
}
}
