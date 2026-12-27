#include "stdafx.h"
#include "DLSSPassSetup.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/xrRender_console.h"
#include "xrEngine/device.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace xray::render::fg::passes
{
using namespace framegraph;

DLSSPassState::~DLSSPassState()
{
    ReleaseFgTargets();
}

bool DLSSSupported(fg::RenderDevice* device, DLSSFeature feature)
{
    if (!device || !device->GetNVRHIDevice() ||
        device->GetNVRHIDevice()->getGraphicsAPI() != nvrhi::GraphicsAPI::VULKAN)
        return false;
    return NgxDLSS_IsSupported(feature);
}

namespace
{
struct DLSSGuideCB
{
    Fmatrix invViewProj;
    Fvector4 cameraPos;
    u32 width, height, rtWidth, rtHeight;
    u32 hasRtGuides, hasWaterHitDist, pad1, pad2;
};

struct DLSSGuidePassData
{
    VirtualResourceHandle baseColor, normal, material, depth;
    VirtualResourceHandle rtAlbedoMetallic, rtNormalRoughness, rtPathData, waterHitDist;
    VirtualResourceHandle diffuseAlbedo, specularAlbedo, normalRoughness, roughness, diffuseHitDist, specularHitDist;
    DLSSPassState* state = nullptr;
    fg::RenderDevice* device = nullptr;
    DLSSGuideCB cb{};
};

struct DLSSUpscalePassData
{
    VirtualResourceHandle color, depth, motion, output;
    VirtualResourceHandle diffuseAlbedo, specularAlbedo, normalRoughness, roughness, diffuseHitDist, specularHitDist;
    DLSSPassState* state = nullptr;
    DLSSUpscaleEvalParams params{};
};

struct DLSSFrameGenPassData
{
    VirtualResourceHandle displayColor, hudlessColor, depth, motion, backbuffer;
    DLSSPassState* state = nullptr;
    fg::RenderDevice* device = nullptr;
    DLSSFrameGenEvalParams params{};
};

bool EnsureGuidePipeline(fg::RenderDevice* device, DLSSPassState& state)
{
    if (state.guidePipeline && state.guideLayout && state.guideCB)
        return true;
    auto* shaderLoader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
    nvrhi::IDevice* nvDevice = device ? device->GetNVRHIDevice() : nullptr;
    if (!shaderLoader || !nvDevice)
        return false;
    auto cs = shaderLoader->LoadComputeShader("dlss_rr_guides");
    if (!cs.handle || !cs.reflection)
        return false;
    auto& cache = GetPassResourceCache();
    state.guideLayout = cache.GetOrCreateBindingLayoutFromReflection(*cs.reflection, nvDevice);
    nvrhi::ComputePipelineDesc desc;
    desc.CS = cs.handle;
    desc.bindingLayouts = { state.guideLayout };
    state.guidePipeline = cache.GetOrCreateComputePipeline("DLSSRRGuides", desc, nvDevice);
    state.guideCB = cache.GetOrCreateVolatileCB("DLSS", "DLSSGuideCB", sizeof(DLSSGuideCB), device);
    return state.guidePipeline && state.guideLayout && state.guideCB;
}

VirtualResourceHandle CreateGuideTexture(FrameGraph& fg, const char* name, u32 w, u32 h, nvrhi::Format fmt)
{
    ResourceDesc desc;
    desc.type = ResourceDesc::Type::Texture2D;
    desc.width = w;
    desc.height = h;
    desc.format = fmt;
    desc.isUAV = true;
    desc.isTransient = true;
    desc.debugName = name;
    return fg.CreateTexture(name, desc);
}

void CopyMatrix16(float dst[16], const Fmatrix& m)
{
    std::memcpy(dst, &m._11, sizeof(float) * 16);
}
} // namespace

DLSSRRGuideOutputs setupDLSSRRGuidePass(FrameGraph& fg, fg::RenderDevice* device, DLSSPassState& state,
    const DLSSRRGuideInputs& inputs, const ViewFrame& view)
{
    DLSSRRGuideOutputs out{};
    if (!device || !inputs.baseColor.is_valid() || !inputs.normal.is_valid() || !inputs.depth.is_valid())
        return out;
    if (!EnsureGuidePipeline(device, state))
        return out;

    const u32 w = view.width;
    const u32 h = view.height;
    const bool hasRt = inputs.rtAlbedoMetallic.is_valid() && inputs.rtNormalRoughness.is_valid() && inputs.rtPathData.is_valid();
    u32 rtW = w, rtH = h;
    if (hasRt)
    {
        const auto& rtDesc = fg.GetResourceDesc(inputs.rtPathData);
        rtW = std::max(1u, rtDesc.width);
        rtH = std::max(1u, rtDesc.height);
    }

    auto& passData = fg.addCallbackPass<DLSSGuidePassData>(
        "DLSS.RRGuides",
        [&](FrameGraph& builder, PassHandle pass, DLSSGuidePassData& data)
        {
            RenderPassBuilder pb(builder, pass);
            data.state = &state;
            data.device = device;
            data.cb.invViewProj = view.invViewProj;
            data.cb.cameraPos.set(view.cameraPos.x, view.cameraPos.y, view.cameraPos.z, 1.0f);
            data.cb.width = w;
            data.cb.height = h;
            data.cb.rtWidth = rtW;
            data.cb.rtHeight = rtH;
            data.cb.hasRtGuides = hasRt ? 1u : 0u;
            data.cb.hasWaterHitDist = inputs.waterHitDist.is_valid() ? 1u : 0u;

            data.baseColor = pb.read(inputs.baseColor, ResourceState::ShaderResource);
            data.normal = pb.read(inputs.normal, ResourceState::ShaderResource);
            data.material = inputs.material.is_valid() ? pb.read(inputs.material, ResourceState::ShaderResource) : VirtualResourceHandle{};
            data.depth = pb.read(inputs.depth, ResourceState::ShaderResource);
            if (hasRt)
            {
                data.rtAlbedoMetallic = pb.read(inputs.rtAlbedoMetallic, ResourceState::ShaderResource);
                data.rtNormalRoughness = pb.read(inputs.rtNormalRoughness, ResourceState::ShaderResource);
                data.rtPathData = pb.read(inputs.rtPathData, ResourceState::ShaderResource);
            }
            if (inputs.waterHitDist.is_valid())
                data.waterHitDist = pb.read(inputs.waterHitDist, ResourceState::ShaderResource);

            data.diffuseAlbedo = pb.write(CreateGuideTexture(builder, "rt_DLSS_DiffAlbedo", w, h, nvrhi::Format::RGBA16_FLOAT), ResourceState::UnorderedAccess);
            data.specularAlbedo = pb.write(CreateGuideTexture(builder, "rt_DLSS_SpecAlbedo", w, h, nvrhi::Format::RGBA16_FLOAT), ResourceState::UnorderedAccess);
            data.normalRoughness = pb.write(CreateGuideTexture(builder, "rt_DLSS_NormalRoughness", w, h, nvrhi::Format::RGBA16_FLOAT), ResourceState::UnorderedAccess);
            data.roughness = pb.write(CreateGuideTexture(builder, "rt_DLSS_Roughness", w, h, nvrhi::Format::R16_FLOAT), ResourceState::UnorderedAccess);
            data.diffuseHitDist = pb.write(CreateGuideTexture(builder, "rt_DLSS_DiffHitDist", w, h, nvrhi::Format::R16_FLOAT), ResourceState::UnorderedAccess);
            data.specularHitDist = pb.write(CreateGuideTexture(builder, "rt_DLSS_SpecHitDist", w, h, nvrhi::Format::R16_FLOAT), ResourceState::UnorderedAccess);
        },
        [](const DLSSGuidePassData& data, const FrameGraph& graph, fg::RenderContext* ctx)
        {
            auto* shaderLoader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            const auto* reflection = shaderLoader ? shaderLoader->GetCachedReflection("dlss_rr_guides", ".cs") : nullptr;
            nvrhi::IDevice* nvDevice = data.device ? data.device->GetNVRHIDevice() : nullptr;
            if (!reflection || !nvDevice || !data.state->guidePipeline)
                return;

            auto* baseColor = graph.GetPhysicalTexture(data.baseColor);
            auto* normal = graph.GetPhysicalTexture(data.normal);
            auto* depth = graph.GetPhysicalTexture(data.depth);
            auto* rtAlb = data.rtAlbedoMetallic.is_valid() ? graph.GetPhysicalTexture(data.rtAlbedoMetallic) : baseColor;
            auto* rtNR = data.rtNormalRoughness.is_valid() ? graph.GetPhysicalTexture(data.rtNormalRoughness) : normal;
            auto* rtPath = data.rtPathData.is_valid() ? graph.GetPhysicalTexture(data.rtPathData) : baseColor;
            auto* waterHit = data.waterHitDist.is_valid() ? graph.GetPhysicalTexture(data.waterHitDist) : depth;

            auto* uDiffAlb = graph.GetPhysicalTexture(data.diffuseAlbedo);
            auto* uSpecAlb = graph.GetPhysicalTexture(data.specularAlbedo);
            auto* uNR = graph.GetPhysicalTexture(data.normalRoughness);
            auto* uRough = graph.GetPhysicalTexture(data.roughness);
            auto* uDiffHit = graph.GetPhysicalTexture(data.diffuseHitDist);
            auto* uSpecHit = graph.GetPhysicalTexture(data.specularHitDist);
            if (!baseColor || !normal || !depth || !uDiffAlb || !uSpecAlb || !uNR || !uRough || !uDiffHit || !uSpecHit)
                return;

            nvrhi::ICommandList* cmd = ctx->GetCommandList();
            cmd->writeBuffer(data.state->guideCB, &data.cb, sizeof(data.cb));

            BindingSetBuilder bsb(*reflection, nvDevice, "DLSS.RRGuides");
            bsb.ConstantBuffer("DLSSGuideParams", data.state->guideCB);
            bsb.Texture("t_BaseColor", baseColor);
            bsb.Texture("t_Normal", normal);
            bsb.Texture("t_Depth", depth);
            bsb.Texture("t_RtAlbedoMetallic", rtAlb);
            bsb.Texture("t_RtNormalRoughness", rtNR);
            bsb.Texture("t_RtPathData", rtPath);
            bsb.Texture("t_WaterHitDist", waterHit);
            bsb.TextureUAV("u_DiffuseAlbedo", uDiffAlb);
            bsb.TextureUAV("u_SpecularAlbedo", uSpecAlb);
            bsb.TextureUAV("u_NormalRoughness", uNR);
            bsb.TextureUAV("u_Roughness", uRough);
            bsb.TextureUAV("u_DiffuseHitDist", uDiffHit);
            bsb.TextureUAV("u_SpecularHitDist", uSpecHit);
            auto bindingSet = GetPassResourceCache().GetOrCreateBindingSet(bsb.Build(), data.state->guideLayout, nvDevice);
            if (!bindingSet)
                return;

            nvrhi::ComputeState cs;
            cs.pipeline = data.state->guidePipeline;
            cs.bindings = { bindingSet };
            cmd->setComputeState(cs);
            cmd->dispatch((data.cb.width + 7) / 8, (data.cb.height + 7) / 8, 1);
        });

    out.diffuseAlbedo = passData.diffuseAlbedo;
    out.specularAlbedo = passData.specularAlbedo;
    out.normalRoughness = passData.normalRoughness;
    out.roughness = passData.roughness;
    out.diffuseHitDist = passData.diffuseHitDist;
    out.specularHitDist = passData.specularHitDist;
    return out;
}

VirtualResourceHandle setupDLSSUpscalePass(FrameGraph& fg, fg::RenderDevice* device, DLSSPassState& state,
    VirtualResourceHandle color, VirtualResourceHandle depth, VirtualResourceHandle motion,
    const DLSSRRGuideOutputs* rrGuides, const ViewFrame& view, int quality, bool reset)
{
    if (!device || !color.is_valid() || !depth.is_valid() || !motion.is_valid())
        return color;

    ResourceDesc outDesc;
    outDesc.type = ResourceDesc::Type::Texture2D;
    outDesc.width = view.displayWidth;
    outDesc.height = view.displayHeight;
    outDesc.format = fg.GetResourceDesc(color).format;
    outDesc.isUAV = true;
    outDesc.isRenderTarget = true;
    outDesc.isTransient = true;
    outDesc.debugName = "rt_DLSSOutput";
    const auto outputHandle = fg.CreateTexture("rt_DLSSOutput", outDesc);

    const bool hasGuides = rrGuides &&
        rrGuides->diffuseAlbedo.is_valid() &&
        rrGuides->specularAlbedo.is_valid() &&
        rrGuides->normalRoughness.is_valid();

    auto& passData = fg.addCallbackPass<DLSSUpscalePassData>(
        hasGuides ? "DLSS.RayReconstruction" : "DLSS.SuperResolution",
        [&](FrameGraph& builder, PassHandle pass, DLSSUpscalePassData& data)
        {
            RenderPassBuilder pb(builder, pass);
            data.state = &state;
            data.color = pb.read(color, ResourceState::ShaderResource);
            data.depth = pb.read(depth, ResourceState::ShaderResource);
            data.motion = pb.read(motion, ResourceState::ShaderResource);
            data.output = pb.write(outputHandle, ResourceState::UnorderedAccess);

            if (hasGuides)
            {
                data.diffuseAlbedo = pb.read(rrGuides->diffuseAlbedo, ResourceState::ShaderResource);
                data.specularAlbedo = pb.read(rrGuides->specularAlbedo, ResourceState::ShaderResource);
                data.normalRoughness = pb.read(rrGuides->normalRoughness, ResourceState::ShaderResource);
                if (rrGuides->roughness.is_valid())
                    data.roughness = pb.read(rrGuides->roughness, ResourceState::ShaderResource);
                if (rrGuides->diffuseHitDist.is_valid())
                    data.diffuseHitDist = pb.read(rrGuides->diffuseHitDist, ResourceState::ShaderResource);
                if (rrGuides->specularHitDist.is_valid())
                    data.specularHitDist = pb.read(rrGuides->specularHitDist, ResourceState::ShaderResource);
            }

            data.params.renderWidth = view.width;
            data.params.renderHeight = view.height;
            data.params.displayWidth = view.displayWidth;
            data.params.displayHeight = view.displayHeight;
            data.params.quality = quality;
            // ApplyProjectionJitter shifts rendered image by (+jitterX, +jitterY) in render pixel space (y-down).
            // NVIDIA DLSS expects InJitterOffset in the same direction (+jitterX, +jitterY); r_dlss_flip allows runtime A/B.
            data.params.jitterX = (ps_r_dlss_flip & 1) ? -view.jitterX : view.jitterX;
            data.params.jitterY = (ps_r_dlss_flip & 2) ? -view.jitterY : view.jitterY;
            data.params.mvSign = (ps_r_dlss_flip & 4) ? -1.0f : 1.0f;
            data.params.sharpness = std::clamp(ps_r_dlss_sharpness, 0.0f, 1.0f);
            data.params.frameTimeMs = std::max(0.1f, Device.fTimeDelta * 1000.0f);
            data.params.reset = reset;
            data.params.enableRR = hasGuides && ps_r_dlss_rr != 0;
            data.params.autoExposure = ps_r_dlss_auto_exposure != 0;
            CopyMatrix16(data.params.worldToView, view.view);
            // DLSS-RR requires UNJITTERED viewToClip matrix!
            CopyMatrix16(data.params.viewToClip, view.unjitteredProject);
        },
        [](const DLSSUpscalePassData& data, const FrameGraph& graph, fg::RenderContext* ctx)
        {
            DLSSUpscaleEvalParams params = data.params;
            params.color = graph.GetPhysicalTexture(data.color);
            params.depth = graph.GetPhysicalTexture(data.depth);
            params.motionVectors = graph.GetPhysicalTexture(data.motion);
            params.output = graph.GetPhysicalTexture(data.output);
            if (data.diffuseAlbedo.is_valid())
                params.diffuseAlbedo = graph.GetPhysicalTexture(data.diffuseAlbedo);
            if (data.specularAlbedo.is_valid())
                params.specularAlbedo = graph.GetPhysicalTexture(data.specularAlbedo);
            if (data.normalRoughness.is_valid())
                params.normals = graph.GetPhysicalTexture(data.normalRoughness);
            if (data.roughness.is_valid())
                params.roughness = graph.GetPhysicalTexture(data.roughness);
            if (data.diffuseHitDist.is_valid())
                params.diffuseHitDistance = graph.GetPhysicalTexture(data.diffuseHitDist);
            if (data.specularHitDist.is_valid())
                params.specularHitDistance = graph.GetPhysicalTexture(data.specularHitDist);

            nvrhi::ICommandList* cmd = ctx->GetCommandList();
            bool usedRR = false;
            const bool ok = NgxDLSS_EvaluateUpscale(cmd, params, &usedRR);
            data.state->lastUsedRR = usedRR;
            if (!ok && params.output)
            {
                if (params.color &&
                    params.color->getDesc().width == params.output->getDesc().width &&
                    params.color->getDesc().height == params.output->getDesc().height)
                    cmd->copyTexture(params.output, nvrhi::TextureSlice(), params.color, nvrhi::TextureSlice());
                else
                    cmd->clearTextureFloat(params.output, nvrhi::AllSubresources, nvrhi::Color(0.0f));
            }
        });

    return passData.output;
}

bool setupDLSSFrameGenPass(FrameGraph& fg, fg::RenderDevice* device, DLSSPassState& state,
    VirtualResourceHandle displayColor, VirtualResourceHandle hudlessColor,
    VirtualResourceHandle depth, VirtualResourceHandle motion,
    VirtualResourceHandle backbuffer, const ViewFrame& view, bool reset)
{
    state.fgEvaluated = false;
    if (!device || !displayColor.is_valid() || !depth.is_valid() || !motion.is_valid() || !backbuffer.is_valid())
        return false;

    const auto& bbDesc = fg.GetResourceDesc(backbuffer);
    nvrhi::IDevice* nvDevice = device->GetNVRHIDevice();
    if (!nvDevice)
        return false;

    if (!state.fgInterp || !state.fgReal[0] || !state.fgReal[1] ||
        state.fgWidth != bbDesc.width || state.fgHeight != bbDesc.height || state.fgFormat != bbDesc.format)
    {
        nvrhi::TextureDesc td;
        td.width = bbDesc.width;
        td.height = bbDesc.height;
        td.format = bbDesc.format;
        td.isUAV = true;
        td.isShaderResource = true;
        td.isRenderTarget = true;
        td.initialState = nvrhi::ResourceStates::UnorderedAccess;
        td.keepInitialState = true;
        td.debugName = "rt_DLSSFG_Interp";
        state.fgInterp = nvDevice->createTexture(td);
        td.debugName = "rt_DLSSFG_Real0";
        state.fgReal[0] = nvDevice->createTexture(td);
        td.debugName = "rt_DLSSFG_Real1";
        state.fgReal[1] = nvDevice->createTexture(td);
        state.fgRealSlot = 0;
        state.fgWidth = bbDesc.width;
        state.fgHeight = bbDesc.height;
        state.fgFormat = bbDesc.format;
    }
    if (!state.fgInterp || !state.fgReal[0] || !state.fgReal[1])
        return false;

    state.fgRealSlot ^= 1u;
    const u32 activeRealSlot = state.fgRealSlot;

    fg.addCallbackPass<DLSSFrameGenPassData>(
        "DLSS.FrameGen",
        [&](FrameGraph& builder, PassHandle pass, DLSSFrameGenPassData& data)
        {
            RenderPassBuilder pb(builder, pass);
            data.state = &state;
            data.device = device;
            data.displayColor = pb.read(displayColor, ResourceState::ShaderResource);
            data.hudlessColor = hudlessColor.is_valid() ? pb.read(hudlessColor, ResourceState::ShaderResource) : VirtualResourceHandle{};
            data.depth = pb.read(depth, ResourceState::ShaderResource);
            data.motion = pb.read(motion, ResourceState::ShaderResource);
            data.backbuffer = pb.write(backbuffer, ResourceState::CopyDest);

            data.params.renderWidth = view.width;
            data.params.renderHeight = view.height;
            data.params.displayWidth = bbDesc.width;
            data.params.displayHeight = bbDesc.height;
            data.params.jitterX = (ps_r_dlss_flip & 1) ? -view.jitterX : view.jitterX;
            data.params.jitterY = (ps_r_dlss_flip & 2) ? -view.jitterY : view.jitterY;
            data.params.mvSign = (ps_r_dlss_flip & 4) ? -1.0f : 1.0f;
            data.params.reset = reset;

            // Per nvsdk_ngx_params_dlssg.h: ALL matrices MUST be UNJITTERED!
            Fmatrix invProj, clipToPrev, prevToClip, invPrevVP;
            invProj.invert_44(view.unjitteredProject);
            clipToPrev.mul(view.prevUnjitteredViewProj, view.unjitteredInvViewProj);
            invPrevVP.invert_44(view.prevUnjitteredViewProj);
            prevToClip.mul(view.unjitteredViewProj, invPrevVP);

            CopyMatrix16(data.params.viewToClip, view.unjitteredProject);
            CopyMatrix16(data.params.clipToView, invProj);
            CopyMatrix16(data.params.clipToPrevClip, clipToPrev);
            CopyMatrix16(data.params.prevClipToClip, prevToClip);

            data.params.cameraPos[0] = view.cameraPos.x;
            data.params.cameraPos[1] = view.cameraPos.y;
            data.params.cameraPos[2] = view.cameraPos.z;
            data.params.cameraRight[0] = Device.vCameraRight.x;
            data.params.cameraRight[1] = Device.vCameraRight.y;
            data.params.cameraRight[2] = Device.vCameraRight.z;
            data.params.cameraUp[0] = Device.vCameraTop.x;
            data.params.cameraUp[1] = Device.vCameraTop.y;
            data.params.cameraUp[2] = Device.vCameraTop.z;
            data.params.cameraFwd[0] = Device.vCameraDirection.x;
            data.params.cameraFwd[1] = Device.vCameraDirection.y;
            data.params.cameraFwd[2] = Device.vCameraDirection.z;
            data.params.cameraNear = std::max(0.01f, std::abs(view.unjitteredProject._43));
            data.params.cameraFar = 1000.0f;
            const float projY = std::abs(view.project._22);
            data.params.cameraFOV = projY > 1e-4f ? (2.0f * std::atan(1.0f / projY)) : deg2rad(67.5f);
            data.params.cameraAspect = bbDesc.height > 0 ? float(bbDesc.width) / float(bbDesc.height) : (16.0f / 9.0f);
        },
        [activeRealSlot](const DLSSFrameGenPassData& data, const FrameGraph& graph, fg::RenderContext* ctx)
        {
            DLSSFrameGenEvalParams params = data.params;
            params.colorWithUI = graph.GetPhysicalTexture(data.displayColor);
            params.hudlessColor = data.hudlessColor.is_valid() ? graph.GetPhysicalTexture(data.hudlessColor) : nullptr;
            params.depth = graph.GetPhysicalTexture(data.depth);
            params.motionVectors = graph.GetPhysicalTexture(data.motion);
            params.outputInterp = data.state->fgInterp.Get();
            params.outputReal = data.state->fgReal[activeRealSlot].Get();
            auto* bb = graph.GetPhysicalTexture(data.backbuffer);

            nvrhi::ICommandList* cmd = ctx->GetCommandList();
            const bool ok = NgxDLSS_EvaluateFrameGen(cmd, params);
            data.state->fgEvaluated = ok && !params.reset;
            if (bb)
            {
                nvrhi::ITexture* src = (ok && !params.reset) ? data.state->fgInterp.Get() : params.colorWithUI;
                if (src)
                {
                    cmd->setTextureState(src, nvrhi::AllSubresources, nvrhi::ResourceStates::CopySource);
                    cmd->setTextureState(bb, nvrhi::AllSubresources, nvrhi::ResourceStates::CopyDest);
                    cmd->commitBarriers();
                    cmd->copyTexture(bb, nvrhi::TextureSlice(), src, nvrhi::TextureSlice());
                }
            }
        });
    return true;
}
}
