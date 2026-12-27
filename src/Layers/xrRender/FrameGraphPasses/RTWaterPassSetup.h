#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/FrameGraph/FGResource.h"
#include "Layers/xrRender/FrameGraph/OutputLayout.h"
#include "Layers/xrRender/RayTracing/RTAccelStructManager.h"
#include "Layers/xrRender/SkyEnvironment.h"
#include "ClusterLightPassSetup.h"
#include "ViewFrame.h"
#include <nvrhi/nvrhi.h>

namespace xray::render::framegraph { class FrameGraph; }
namespace xray::render::fg { class RenderDevice; }

namespace xray::render::fg::passes
{
struct RTWaterPassState
{
    nvrhi::ComputePipelineHandle pipeline;
    nvrhi::BindingLayoutHandle layout;
    nvrhi::IBuffer* cb = nullptr;
    bool attempted = false;
};

struct RTWaterOutput
{
    framegraph::VirtualResourceHandle sceneColor;
    framegraph::VirtualResourceHandle normal;
    framegraph::VirtualResourceHandle hitDist;
};

RTWaterOutput setupRTWaterReflectionPass(
    framegraph::FrameGraph& fg,
    RenderDevice* device,
    RTAccelStructManager* accelMgr,
    const framegraph::DefaultOutputLayout& inputs,
    const ClusterLightOutput& clusterLights,
    const SkyEnvironmentFrame& sky,
    const ViewFrame& view,
    RTWaterPassState& state);
}
