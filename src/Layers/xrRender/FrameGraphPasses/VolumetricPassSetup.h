#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include "ClusterLightPassSetup.h"
#include "LocalShadowPassSetup.h"
#include "VSMPassSetup.h"
#include "ViewFrame.h"
#include <nvrhi/nvrhi.h>

namespace xray::render::framegraph {
    class FrameGraph;
}

namespace xray::render::fg {
    class RenderDevice;
    class RTAccelStructManager;
}

namespace xray::render::fg::passes {

struct VolumetricPassState {
    nvrhi::TextureHandle density;
    nvrhi::TextureHandle scatter;
    nvrhi::TextureHandle resolved;
    nvrhi::TextureHandle accum;
    nvrhi::TextureHandle history;
    nvrhi::ComputePipelineHandle injectPipeline;
    nvrhi::ComputePipelineHandle scatterPipeline;
    nvrhi::ComputePipelineHandle scatterRtPipeline;
    nvrhi::ComputePipelineHandle temporalPipeline;
    nvrhi::ComputePipelineHandle accumPipeline;
    nvrhi::GraphicsPipelineHandle compositePipeline;
    nvrhi::BindingLayoutHandle injectLayout;
    nvrhi::BindingLayoutHandle scatterLayout;
    nvrhi::BindingLayoutHandle scatterRtLayout;
    nvrhi::BindingLayoutHandle temporalLayout;
    nvrhi::BindingLayoutHandle accumLayout;
    nvrhi::BindingLayoutHandle compositeLayout;
    u32 gridX = 0;
    u32 gridY = 0;
    u32 gridZ = 64;
    nvrhi::TextureHandle dummyShadow2D;
    nvrhi::TextureHandle dummyShadowArray;
    nvrhi::BufferHandle dummyShadowTiles;
    nvrhi::BufferHandle dummyUintBuffer;
    nvrhi::BufferHandle dummyFloat4Buffer;
    nvrhi::BufferHandle dummySkyProbes;
    nvrhi::BufferHandle modifierBuffer;
    bool historyValid = false;
    bool pipelinesFailed = false;
    bool scatterRtAttempted = false;
};

framegraph::VirtualResourceHandle setupVolumetricPass(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle sceneColor,
    framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle material,
    framegraph::VirtualResourceHandle skyProbes,
    const VSMFrame& vsmFrame,
    const VSMState* vsmState,
    bool vsmActive,
    const ClusterLightOutput& clusterLights,
    const LocalShadowOutput& localShadows,
    const ViewFrame& view,
    bool hasSunShafts,
    VolumetricPassState& state,
    fg::RTAccelStructManager* accelMgr = nullptr
);

}
