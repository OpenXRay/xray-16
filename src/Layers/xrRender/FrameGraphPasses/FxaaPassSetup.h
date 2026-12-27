#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include "VSMPassSetup.h"
#include "ViewFrame.h"
#include <nvrhi/nvrhi.h>

namespace xray::render::framegraph { class FrameGraph; }
namespace xray::render::fg {
    class RenderDevice;
    class RTAccelStructManager;
}

namespace xray::render::fg::passes {

struct FxaaPassState {
    nvrhi::GraphicsPipelineHandle pipeline;
    nvrhi::BindingLayoutHandle bindingLayout;
    bool initialized = false;
};

framegraph::VirtualResourceHandle setupFxaaPass(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle sceneColor,
    u32 width,
    u32 height,
    FxaaPassState& state);

struct SunShaftPassState {
    nvrhi::GraphicsPipelineHandle raymarchPipeline;
    nvrhi::BindingLayoutHandle raymarchLayout;
    nvrhi::ComputePipelineHandle rtRaymarchPipeline;
    nvrhi::BindingLayoutHandle rtRaymarchLayout;
    nvrhi::GraphicsPipelineHandle compositePipeline;
    nvrhi::BindingLayoutHandle compositeLayout;
    nvrhi::TextureHandle halfHistory[2];
    u32 historyW = 0;
    u32 historyH = 0;
    u32 historySlot = 0;
    bool historyValid = false;
    nvrhi::TextureHandle dummyShadow2D;
    nvrhi::BufferHandle dummyUintBuffer;
    nvrhi::BufferHandle dummyFloat4Buffer;
    bool initialized = false;
    bool rtAttempted = false;
};

framegraph::VirtualResourceHandle setupSunShaftPass(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle sceneColor,
    framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle material,
    const VSMFrame& vsmFrame,
    const VSMState* vsmState,
    bool vsmActive,
    const ViewFrame& view,
    SunShaftPassState& state,
    fg::RTAccelStructManager* accelMgr = nullptr);

struct PostDofMblurState {
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingLayoutHandle layout;
    nvrhi::TextureHandle dummyMotion;
    bool initialized = false;
};

framegraph::VirtualResourceHandle setupPostDofMblurPass(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle sceneColor,
    framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle material,
    framegraph::VirtualResourceHandle motionVectors,
    const ViewFrame& view,
    u32 outWidth,
    u32 outHeight,
    PostDofMblurState& state);

}
