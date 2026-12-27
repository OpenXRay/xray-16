#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include "ViewFrame.h"
#include <nvrhi/nvrhi.h>

namespace xray::render::framegraph { class FrameGraph; }
namespace xray::render::fg { class RenderDevice; }

namespace xray::render::fg::passes {

struct TaaPassState {
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingLayoutHandle layout;
    nvrhi::ComputePipelineHandle sharpenPipeline;
    nvrhi::BindingLayoutHandle sharpenLayout;
    nvrhi::TextureHandle history[2];
    nvrhi::TextureHandle dummyMaterial;
    u32 width = 0;
    u32 height = 0;
    u32 slot = 0;
    bool historyValid = false;
    bool initialized = false;
};

framegraph::VirtualResourceHandle setupTaaPass(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle sceneColor,
    framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle material,
    framegraph::VirtualResourceHandle motionVectors,
    const ViewFrame& view,
    TaaPassState& state);

}
