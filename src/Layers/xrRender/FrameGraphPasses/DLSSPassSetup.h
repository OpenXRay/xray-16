#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include "Layers/xrRender/Upscaling/UpscalerCommon.h"
#include "Layers/xrRender/Upscaling/NgxDLSS.h"
#include "ViewFrame.h"

namespace xray::render::framegraph { class FrameGraph; }
namespace xray::render::fg { class RenderDevice; }

namespace xray::render::fg::passes
{
class DLSSPassState
{
public:
    DLSSPassState() = default;
    DLSSPassState(const DLSSPassState&) = delete;
    DLSSPassState& operator=(const DLSSPassState&) = delete;
    ~DLSSPassState();

    nvrhi::ComputePipelineHandle guidePipeline;
    nvrhi::BindingLayoutHandle guideLayout;
    nvrhi::IBuffer* guideCB = nullptr;

    nvrhi::TextureHandle fgInterp;
    nvrhi::TextureHandle fgReal[2];
    u32 fgRealSlot = 0;
    u32 fgWidth = 0;
    u32 fgHeight = 0;
    nvrhi::Format fgFormat = nvrhi::Format::UNKNOWN;
    bool fgEvaluated = false;
    bool lastUsedRR = false;

    nvrhi::ITexture* CurrentFgReal() const { return fgReal[fgRealSlot].Get(); }
    void ReleaseFgTargets()
    {
        fgInterp = nullptr;
        fgReal[0] = nullptr;
        fgReal[1] = nullptr;
        fgWidth = fgHeight = 0;
        fgFormat = nvrhi::Format::UNKNOWN;
        fgEvaluated = false;
    }
};

bool DLSSSupported(fg::RenderDevice* device, DLSSFeature feature);

struct DLSSRRGuideInputs
{
    framegraph::VirtualResourceHandle baseColor;
    framegraph::VirtualResourceHandle normal;
    framegraph::VirtualResourceHandle material;
    framegraph::VirtualResourceHandle depth;
    // Optional RTGI buffers (may be at reduced RT resolution)
    framegraph::VirtualResourceHandle rtAlbedoMetallic;
    framegraph::VirtualResourceHandle rtNormalRoughness;
    framegraph::VirtualResourceHandle rtPathData;
    // Optional full-res RT water reflection hit distance
    framegraph::VirtualResourceHandle waterHitDist;
};

struct DLSSRRGuideOutputs
{
    framegraph::VirtualResourceHandle diffuseAlbedo;
    framegraph::VirtualResourceHandle specularAlbedo;
    framegraph::VirtualResourceHandle normalRoughness;
    framegraph::VirtualResourceHandle roughness;
    framegraph::VirtualResourceHandle diffuseHitDist;
    framegraph::VirtualResourceHandle specularHitDist;
};

DLSSRRGuideOutputs setupDLSSRRGuidePass(framegraph::FrameGraph& fg, fg::RenderDevice* device, DLSSPassState& state,
    const DLSSRRGuideInputs& inputs, const ViewFrame& view);

// Upscale (or native DLAA / Ray Reconstruction) from render-res HDR sceneColor to display-res HDR sceneColor.
framegraph::VirtualResourceHandle setupDLSSUpscalePass(framegraph::FrameGraph& fg, fg::RenderDevice* device,
    DLSSPassState& state, framegraph::VirtualResourceHandle color, framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle motion, const DLSSRRGuideOutputs* rrGuides, const ViewFrame& view,
    int quality, bool reset);

// Evaluates DLSS Frame Generation on displayColor (+ optional hudlessColor), writes the interpolated frame
// into backbufferHandle, and stores the real frame in state.fgReal for VulkanBackend::SetPresentFollowup().
bool setupDLSSFrameGenPass(framegraph::FrameGraph& fg, fg::RenderDevice* device, DLSSPassState& state,
    framegraph::VirtualResourceHandle displayColor, framegraph::VirtualResourceHandle hudlessColor,
    framegraph::VirtualResourceHandle depth, framegraph::VirtualResourceHandle motion,
    framegraph::VirtualResourceHandle backbuffer, const ViewFrame& view, bool reset);
}
