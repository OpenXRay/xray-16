#pragma once

#include "Layers/xrRender/FrameGraph/FGTypes.h"
#include "Layers/xrRender/LightingMode.h"
#include "Layers/xrRender/RayTracing/RTAccelStructManager.h"
#include "Layers/xrRender/RayTracing/WorldRadianceCache.h"
#include "Layers/xrRender/FrameGraph/OutputLayout.h"
#include "Layers/xrRender/SkyEnvironment.h"
#include "ClusterLightPassSetup.h"
#include "ViewFrame.h"

namespace xray::render::framegraph
{
class FrameGraph;
}

namespace xray::render::fg::passes
{
class MetalFXPassState;
class RTGIReconstructionState
{
public:
    nvrhi::ComputePipelineHandle temporalPipeline;
    nvrhi::BindingLayoutHandle temporalLayout;
    nvrhi::ComputePipelineHandle variancePipeline;
    nvrhi::BindingLayoutHandle varianceLayout;
    nvrhi::ComputePipelineHandle atrousPipeline;
    nvrhi::BindingLayoutHandle atrousLayout;
    nvrhi::IBuffer* cb = nullptr;
    nvrhi::IBuffer* filterCB = nullptr;
    u32 width = 0;
    u32 height = 0;
    u32 filterIterationsRecorded = 0;
    LightingFallback readiness = LightingFallback::ResourcesUnavailable;
    LightingFallback status = LightingFallback::ResourcesUnavailable;
    LightingFallback filterReadiness = LightingFallback::ResourcesUnavailable;
    bool initialized = false;
    bool filterInitialized = false;
    bool recorded = false;
    bool varianceRecorded = false;
    bool filterRecorded = false;
};

class ReSTIRGIPassState
{
public:
    nvrhi::ComputePipelineHandle tracePipeline;
    nvrhi::BindingLayoutHandle traceLayout;
    nvrhi::ComputePipelineHandle compositePipeline;
    nvrhi::BindingLayoutHandle compositeLayout;
    nvrhi::IBuffer* cb = nullptr;
    nvrhi::TextureHandle rawDiffuse;
    nvrhi::TextureHandle rawSpecular;
    nvrhi::TextureHandle emission;
    nvrhi::TextureHandle normalRoughness;
    nvrhi::TextureHandle albedoMetallic;
    nvrhi::TextureHandle pathData;
    nvrhi::TextureHandle surfaceData;
    nvrhi::TextureHandle motion;
    RTGIReconstructionState reconstruction;
    u32 texWidth = 0;
    u32 texHeight = 0;
    LightingFallback readiness = LightingFallback::ResourcesUnavailable;
    u64 worldCacheSignature = 0;
    bool initialized = false;
    bool historyValid = false;
    bool initialRecorded = false;
};

class ReSTIRGIOutput
{
public:
    framegraph::VirtualResourceHandle sceneColor;
    framegraph::VirtualResourceHandle rawDiffuse;
    framegraph::VirtualResourceHandle rawSpecular;
    framegraph::VirtualResourceHandle emission;
    framegraph::VirtualResourceHandle normalRoughness;
    framegraph::VirtualResourceHandle albedoMetallic;
    framegraph::VirtualResourceHandle pathData;
    framegraph::VirtualResourceHandle surfaceData;
    framegraph::VirtualResourceHandle motionVectors;
    framegraph::VirtualResourceHandle historyDiffuse;
    framegraph::VirtualResourceHandle historySpecular;
    framegraph::VirtualResourceHandle moments;
    framegraph::VirtualResourceHandle reconstruction;
    framegraph::VirtualResourceHandle variance;
    framegraph::VirtualResourceHandle filteredDiffuse;
    framegraph::VirtualResourceHandle filteredSpecular;
};

class RTGIRawCB
{
public:
    Fmatrix invViewProj;
    Fvector4 cameraPos;
    Fvector4 sunDir_intensity;
    Fvector4 sunColor;
    float screenWidth;
    float screenHeight;
    float giIntensity;
    u32 frameIndex;
    u32 identityStaticCount;
    u32 terrainBatchCount;
    u32 skinnedBatchStart;
    u32 grassBatchStart;
    u32 detailAtlasIndex;
    u32 diffuseMode;
    u32 lightCount;
    u32 emissiveCount;
    u32 maxNullEvents;
    u32 maxBounces;
    u32 samplesPerPixel;
    float rayDistance;
    u32 pad3;
    float sunAngularRadius;
    float cameraConeSpread;
    u32 clusterLights;
    u32 detailMeshBatchStart;
    u32 staticDetailBatchStart;
    u32 detailPbrIndex;
    u32 detailBumpIndex;
    u32 lightRays;
    u32 fullWidth;
    u32 fullHeight;
    u32 scale;
    Fmatrix hudUnwarp;
};

static_assert(sizeof(RTGIRawCB) == 288);

class RTGICompositeParams
{
public:
    u32 width;
    u32 height;
    u32 remodulate;
    u32 scale;
    u32 radiance;
    u32 pad0;
    u32 pad1;
    u32 pad2;
};

static_assert(sizeof(RTGICompositeParams) == 32);

class RTGITemporalCB
{
public:
    Fmatrix invViewProj;
    Fmatrix prevInvViewProj;
    Fmatrix view;
    Fmatrix prevView;
    Fmatrix invProj;
    Fmatrix prevInvProj;
    Fvector4 cameraPos;
    float screenWidth;
    float screenHeight;
    float invScreenWidth;
    float invScreenHeight;
    u32 historyValid;
    u32 maxHistory;
    float planeTolerance;
    float normalTolerance;
    u32 frameIndex;
    float hudFov;
    u32 scale;
    u32 pad2;
};

static_assert(sizeof(RTGITemporalCB) == 448);

class RTGIFilterCB
{
public:
    u32 width;
    u32 height;
    u32 stepSize;
    u32 iteration;
    float phiColor;
    float phiNormal;
    float pad0;
    float pad1;
};

static_assert(sizeof(RTGIFilterCB) == 32);

class RTGITracePassData
{
public:
    RenderDevice* device = nullptr;
    RTFrameResources scene;
    ReSTIRGIPassState* state = nullptr;
    LightingFrameState* lighting = nullptr;
    framegraph::VirtualResourceHandle depth;
    framegraph::VirtualResourceHandle normal;
    framegraph::VirtualResourceHandle baseColor;
    framegraph::VirtualResourceHandle material;
    framegraph::VirtualResourceHandle sourceColor;
    framegraph::VirtualResourceHandle motionVectors;
    framegraph::VirtualResourceHandle lightData;
    framegraph::VirtualResourceHandle clusterGrid;
    framegraph::VirtualResourceHandle lightIndexList;
    framegraph::VirtualResourceHandle environmentDistribution;
    framegraph::VirtualResourceHandle rawDiffuse;
    framegraph::VirtualResourceHandle rawSpecular;
    framegraph::VirtualResourceHandle emission;
    framegraph::VirtualResourceHandle normalRoughness;
    framegraph::VirtualResourceHandle albedoMetallic;
    framegraph::VirtualResourceHandle pathData;
    framegraph::VirtualResourceHandle surfaceData;
    framegraph::VirtualResourceHandle outMotion;
    WorldRadianceCacheResources worldCache;
    WorldRadianceCacheCB worldCacheConstants = {};
    nvrhi::IBuffer* worldCacheConstantBuffer = nullptr;
    WorldRadianceCache* worldCacheOwner = nullptr;
    RTGIRawCB cbData;
    u32 width = 0;
    u32 height = 0;
    framegraph::VirtualResourceHandle sky;
};

class RTGITemporalPassData
{
public:
    RenderDevice* device = nullptr;
    ReSTIRGIPassState* state = nullptr;
    LightingFrameState* lighting = nullptr;
    framegraph::VirtualResourceHandle rawDiffuse;
    framegraph::VirtualResourceHandle rawSpecular;
    framegraph::VirtualResourceHandle normalRoughness;
    framegraph::VirtualResourceHandle albedoMetallic;
    framegraph::VirtualResourceHandle surfaceData;
    framegraph::VirtualResourceHandle motion;
    framegraph::VirtualResourceHandle prevDepth;
    framegraph::VirtualResourceHandle prevNormal;
    framegraph::VirtualResourceHandle prevHistoryDiffuse;
    framegraph::VirtualResourceHandle prevHistorySpecular;
    framegraph::VirtualResourceHandle prevMoments;
    framegraph::VirtualResourceHandle prevFast;
    framegraph::VirtualResourceHandle historyDiffuse;
    framegraph::VirtualResourceHandle historySpecular;
    framegraph::VirtualResourceHandle moments;
    framegraph::VirtualResourceHandle fast;
    framegraph::VirtualResourceHandle reconstruction;
    RTGITemporalCB cbData;
    u32 width = 0;
    u32 height = 0;
};

class RTGIVariancePassData
{
public:
    RenderDevice* device = nullptr;
    ReSTIRGIPassState* state = nullptr;
    LightingFrameState* lighting = nullptr;
    framegraph::VirtualResourceHandle historyDiffuse;
    framegraph::VirtualResourceHandle historySpecular;
    framegraph::VirtualResourceHandle moments;
    framegraph::VirtualResourceHandle normalRoughness;
    framegraph::VirtualResourceHandle surfaceData;
    framegraph::VirtualResourceHandle diffuse;
    framegraph::VirtualResourceHandle specular;
    framegraph::VirtualResourceHandle depthGuide;
    RTGIFilterCB cbData;
    u32 width = 0;
    u32 height = 0;
};

class RTGIAtrousPassData
{
public:
    RenderDevice* device = nullptr;
    ReSTIRGIPassState* state = nullptr;
    LightingFrameState* lighting = nullptr;
    framegraph::VirtualResourceHandle inDiffuse;
    framegraph::VirtualResourceHandle inSpecular;
    framegraph::VirtualResourceHandle normalRoughness;
    framegraph::VirtualResourceHandle depthGuide;
    framegraph::VirtualResourceHandle outDiffuse;
    framegraph::VirtualResourceHandle outSpecular;
    RTGIFilterCB cbData;
    u32 width = 0;
    u32 height = 0;
    u32 iteration = 0;
    u32 iterations = 0;
};

class RTGICompositePassData
{
public:
    RenderDevice* device = nullptr;
    ReSTIRGIPassState* state = nullptr;
    LightingFrameState* lighting = nullptr;
    framegraph::VirtualResourceHandle diffuse;
    framegraph::VirtualResourceHandle specular;
    framegraph::VirtualResourceHandle emission;
    framegraph::VirtualResourceHandle albedoMetallic;
    framegraph::VirtualResourceHandle depth;
    framegraph::VirtualResourceHandle normal;
    framegraph::VirtualResourceHandle baseColor;
    framegraph::VirtualResourceHandle rtNormalRoughness;
    framegraph::VirtualResourceHandle rtSurfaceData;
    framegraph::VirtualResourceHandle sceneColor;
    RTGICompositeParams cbData;
    u32 bounces = 0;
    u32 samples = 0;
    float rayDistance = 0.0f;
    u32 staticDetailInstanceCount = 0;
    u32 width = 0;
    u32 height = 0;
    bool spatial = false;
    bool reconstructed = false;
    bool markRecorded = true;
};

LightingFallback EnsureReSTIRGIResources(RenderDevice* device, ReSTIRGIPassState& state, u32 width, u32 height,
    bool reuseRequested, bool dlssRayReconstruction = false);
ReSTIRGIOutput setupReSTIRGIPass(framegraph::FrameGraph& fg, RenderDevice* device, RTAccelStructManager* accelMgr,
    WorldRadianceCache* worldCache, const framegraph::DefaultOutputLayout& inputs,
    const ClusterLightOutput& clusterLights, const SkyEnvironmentFrame& sky, framegraph::VirtualResourceHandle prevNormals,
    framegraph::VirtualResourceHandle prevDepth, framegraph::VirtualResourceHandle motionVectors, const ViewFrame& viewFrame,
    float giIntensity, ReSTIRGIPassState& state, LightingFrameState& lighting, MetalFXPassState* metalFX = nullptr,
    bool dlssRayReconstruction = false, u32 rtFlags = 7u, bool additiveComposite = false);

void ShutdownReSTIRGI(ReSTIRGIPassState& state);
}
