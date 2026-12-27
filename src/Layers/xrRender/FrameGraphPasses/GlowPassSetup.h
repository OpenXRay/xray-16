#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include <nvrhi/nvrhi.h>

namespace xray::render::framegraph { class FrameGraph; }
namespace xray::render::fg { class RenderDevice; }

namespace xray::render::fg::passes {

struct GlowSprite {
    Fvector position;
    float radius = 1.0f;
    Fvector4 color = { 1, 1, 1, 1 };
};

struct GlowPassState {
    nvrhi::GraphicsPipelineHandle pipeline;
    nvrhi::BindingLayoutHandle layout;
    nvrhi::BufferHandle vb;
    size_t vbCapacity = 0;
    bool initialized = false;
};

framegraph::VirtualResourceHandle setupGlowPass(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle sceneColor,
    framegraph::VirtualResourceHandle depth,
    const xr_vector<GlowSprite>& sprites,
    u32 width,
    u32 height,
    GlowPassState& state);

}
