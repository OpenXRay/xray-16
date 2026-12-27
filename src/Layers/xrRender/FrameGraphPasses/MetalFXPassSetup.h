#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include "ViewFrame.h"
#include "Layers/xrRender/Backend/MetalFXBridge.h"

namespace xray::render::framegraph { class FrameGraph; }
namespace xray::render::fg { class RenderDevice; }
namespace xray::render::fg::passes
{
class MetalFXPassState
{
public:
    MetalFXPassState() = default;
    MetalFXPassState(const MetalFXPassState&) = delete;
    MetalFXPassState& operator=(const MetalFXPassState&) = delete;
    ~MetalFXPassState();

    mfx::TemporalScaler* temporal = nullptr;
    mfx::TemporalDesc temporalDesc;
    mfx::DenoisedScaler* denoiser = nullptr;
    mfx::DenoisedDesc denoisedDesc;
    mfx::FrameInterpolator* interpolator = nullptr;
    mfx::InterpolatorDesc interpolatorDesc;
    nvrhi::TextureHandle interpolated;
    nvrhi::ComputePipelineHandle guidePipeline;
    nvrhi::BindingLayoutHandle guideLayout;
    nvrhi::IBuffer* guideCB = nullptr;
};

enum class MetalFXFeature
{
    Upscale,
    Denoise,
    FrameGen,
};

bool MetalFXSupported(fg::RenderDevice* device, MetalFXFeature feature);
float MetalFXMaxScale(fg::RenderDevice* device);

// Temporal upscale of render-resolution HDR scene color to display resolution.
framegraph::VirtualResourceHandle setupMetalFXUpscalePass(framegraph::FrameGraph& fg, fg::RenderDevice* device,
    MetalFXPassState& state, framegraph::VirtualResourceHandle color, framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle motion, const ViewFrame& view, bool reset);

struct MetalFXDenoiseInputs
{
    framegraph::VirtualResourceHandle color;
    framegraph::VirtualResourceHandle depth;
    framegraph::VirtualResourceHandle motion;
    framegraph::VirtualResourceHandle diffuseAlbedo;
    framegraph::VirtualResourceHandle specularAlbedo;
    framegraph::VirtualResourceHandle normal;
    framegraph::VirtualResourceHandle roughness;
};

struct MetalFXGuideInputs
{
    framegraph::VirtualResourceHandle baseColor;
    framegraph::VirtualResourceHandle normal;
    framegraph::VirtualResourceHandle albedoMetallic;
    framegraph::VirtualResourceHandle normalRoughness;
    framegraph::VirtualResourceHandle depth;
    framegraph::VirtualResourceHandle motion;
};

struct MetalFXGuideOutputs
{
    framegraph::VirtualResourceHandle diffuseAlbedo;
    framegraph::VirtualResourceHandle specularAlbedo;
    framegraph::VirtualResourceHandle normal;
    framegraph::VirtualResourceHandle roughness;
    framegraph::VirtualResourceHandle depth;
    framegraph::VirtualResourceHandle motion;
};

MetalFXGuideOutputs setupMetalFXGuidePass(framegraph::FrameGraph& fg, fg::RenderDevice* device, MetalFXPassState& state,
    const MetalFXGuideInputs& inputs, u32 width, u32 height);

// Denoises ray-traced radiance at the input color resolution (MetalFX denoised scaler at 1x).
framegraph::VirtualResourceHandle setupMetalFXDenoisePass(framegraph::FrameGraph& fg, fg::RenderDevice* device,
    MetalFXPassState& state, const MetalFXDenoiseInputs& inputs, const ViewFrame& view, bool reset);

// Writes the current display frame into history, interpolates from the previous one, and blits the
// frame that should appear first into the backbuffer. Returns the real current frame for the follow-up present.
framegraph::VirtualResourceHandle setupMetalFXFrameGenPass(framegraph::FrameGraph& fg, fg::RenderDevice* device,
    MetalFXPassState& state, framegraph::VirtualResourceHandle displayColor, framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle motion, framegraph::VirtualResourceHandle ui, framegraph::VirtualResourceHandle backbuffer,
    const ViewFrame& view, bool reset);
}
