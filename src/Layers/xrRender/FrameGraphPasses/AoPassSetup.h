#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include "ViewFrame.h"
#include <nvrhi/nvrhi.h>

namespace xray::render::framegraph { class FrameGraph; }
namespace xray::render::fg { class RenderDevice; }

namespace xray::render::fg::passes {

struct AoPassState {
    nvrhi::ComputePipelineHandle computePipeline;
    nvrhi::BindingLayoutHandle computeLayout;
    nvrhi::ComputePipelineHandle denoisePipeline;
    nvrhi::BindingLayoutHandle denoiseLayout;
    nvrhi::TextureHandle history[2];
    nvrhi::TextureHandle dummyMotion;
    u32 width = 0;
    u32 height = 0;
    u32 slot = 0;
    bool historyValid = false;
    bool initialized = false;
};

// Evaluates SSAO / HDAO / HBAO / GTAO and folds denoised occlusion into opaque sceneColor.a
// (which DeferredLightPass reads as material AO into shade_pbr).
framegraph::VirtualResourceHandle setupAoPass(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle sceneColor,
    framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle normal,
    framegraph::VirtualResourceHandle baseColor,
    framegraph::VirtualResourceHandle material,
    framegraph::VirtualResourceHandle motionVectors,
    const ViewFrame& view,
    AoPassState& state);

}
