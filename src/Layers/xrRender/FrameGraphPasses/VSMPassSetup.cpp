#include "stdafx.h"
#include "VSMPassSetup.h"
#include "PassCommon.h"
#include "ShaderConstants.h"
#include "Layers/xrRender/GPUCullingManager.h"
#include "Layers/xrRender/Geometry/SkinnedGeometryPools.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/Geometry/MaterialCache.h"
#include "Layers/xrRender/Bindless/MaterialBuffer.h"
#include "Layers/xrRender/xrRender_console.h"
#include "Layers/xrRender/Profiler/GPUProfiler.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"

namespace xray::render::fg::passes {

using namespace framegraph;

VSMReadbackSlot::VSMReadbackSlot() = default;

VSMReadbackSlot::~VSMReadbackSlot()
{
    if (lease && GEnv.Backend)
        GEnv.Backend->ReleaseSubmissionLease(lease);
}

namespace {

void DeclareGeometryReads(framegraph::RenderPassBuilder& passBuilder, const GeometryFrameResources& res)
{
    for (const auto handle : { res.skinnedEntries, res.deformedVertices, res.skinnedIndices,
        res.skinnedHudEntries, res.neutralFades, res.materials })
    {
        if (handle.is_valid())
            passBuilder.read(handle, framegraph::ResourceState::ShaderResource);
    }
    if (!res.valid)
        return;
    for (const auto handle : { res.clusterRefs, res.clusterMeta, res.instances,
        res.clusterPayload, res.clusterVertices, res.clusterPages, res.clusterGroups,
        res.groupResidency, res.shadowBvhNodes, res.shadowBvhIndices })
    {
        if (handle.is_valid())
            passBuilder.read(handle, framegraph::ResourceState::ShaderResource);
    }
}

}


namespace {

constexpr float kVSMRejectTol = 0.05f;
constexpr u32 kVSMCounterWords = 16;
constexpr u32 kReadbackBinOffset = kVSMCounterWords;
constexpr u32 kVSMDirtyListWords = kVSMStaticSlots;
constexpr u32 kReadbackDynOffset = kReadbackBinOffset + 8;
constexpr u32 kReadbackWords = kReadbackDynOffset + 16;
constexpr u64 kReadbackTileOffset = u64(kReadbackWords) * sizeof(u32);
constexpr u64 kReadbackPivotOffset = kReadbackTileOffset + u64(kVSMStaticSlots) * sizeof(u32) * 2;
constexpr u64 kReadbackSunOffset = kReadbackPivotOffset + u64(kVSMStaticSlots) * sizeof(Fvector4);
constexpr u64 kReadbackGeometryOffset = kReadbackSunOffset + u64(kVSMStaticSlots) * sizeof(Fvector4);
constexpr u64 kReadbackCacheBytes = kReadbackGeometryOffset + u64(kVSMStaticSlots) * sizeof(u32) * 2;
constexpr u32 kPairCaps[kVSMStreamCount] = { kVSMPairCapOpaque, kVSMPairCapTerrain, kVSMPairCapAT };
constexpr const char* kStreamNames[kVSMStreamCount] = { "Opaque", "Terrain", "AT" };

struct VsmMarkParams {
    Fmatrix invViewProj;
    Fvector4 screen;
    u32 markStep;
    u32 lodBias;
    u32 sampleOffset[2];
};

struct VsmBinParams {
    u32 includeAT;
    u32 capOpaque;
    u32 capTerrain;
    u32 capAT;
    u32 nodeCount;
    float errK;
    u32 residencyStreaming;
    u32 pad;
};

struct VsmReserveParams {
    s32 pageBase[12];
    u32 frame;
    u32 maxPages;
    u32 capOpaque;
    u32 capTerrain;
    u32 capAT;
    u32 pad[3];
    u32 interval[8];
    Fvector4 pivot;
    Fvector4 sun;
    Fvector4 levelOrigin[kVSMLevels];
};
static_assert(sizeof(VsmReserveParams) == 240, "VsmReserveParams layout is shader-visible");
static_assert(offsetof(VsmReserveParams, interval) == 80);
static_assert(offsetof(VsmReserveParams, pivot) == 112);
static_assert(offsetof(VsmReserveParams, sun) == 128);
static_assert(offsetof(VsmReserveParams, levelOrigin) == 144);

struct VsmArgsParams {
    u32 capOpaque;
    u32 capTerrain;
    u32 capAT;
    u32 pad;
};

struct VsmDynBinParams {
    u32 entryBase;
    u32 entryCount;
    u32 includeAT;
    u32 capOpaque;
    u32 capAT;
    u32 statsBase;
    u32 useSkinned;
    u32 pad;
};

struct VsmDynArgsParams {
    u32 capOpaque;
    u32 capAT;
    u32 capSkinned;
    u32 pad;
};

struct VsmResolveParams {
    Fmatrix invViewProj;
    Fmatrix prevViewProj;
    Fmatrix prevHudRasterViewProj;
    Fvector4 prevCamPos;
    Fvector4 curCamPos;
    Fvector4 screen;
    Fvector4 params;
    Fvector4 params2;
    Fvector4 params3;
    Fvector4 params4;
    Fmatrix hudViewProj;
    Fvector4 hudParams;
};

struct VsmHudParams {
    Fmatrix viewProj;
};

struct VSMResolveData {
    VirtualResourceHandle depth;
    VirtualResourceHandle material;
    VirtualResourceHandle normal;
    VirtualResourceHandle atlas;
    VirtualResourceHandle mask;
    VirtualResourceHandle dynAtlas;
    VirtualResourceHandle dynTable;
    VirtualResourceHandle hudMap;
    VSMCacheResources cache;
    VirtualResourceHandle geometryDirty;
    VirtualResourceHandle readback;
    u32 readbackSlot;
    VSMState* state;
    fg::RenderDevice* device;
    u32 width;
    u32 height;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VsmDebugParams {
    Fmatrix invViewProj;
    Fvector4 screen;
    u32 mode;
    u32 pad[3];
};

struct VsmFilterParams {
    Fvector4 screen;
};

struct VSMFilterData {
    VirtualResourceHandle maskIn;
    VirtualResourceHandle normal;
    VirtualResourceHandle maskOut;
    VSMState* state;
    fg::RenderDevice* device;
    u32 width;
    u32 height;
};

struct VSMMarkData {
    VirtualResourceHandle depth;
    VirtualResourceHandle material;
    VirtualResourceHandle order;
    VirtualResourceHandle needed;
    VirtualResourceHandle geometryDirty;
    VSMCacheResources cache;
    VSMState* state;
    fg::RenderDevice* device;
    u32 width;
    u32 height;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VSMResidData {
    VirtualResourceHandle needed;
    VirtualResourceHandle candList;
    VirtualResourceHandle drawClear;
    VirtualResourceHandle geometryCuts;
    VirtualResourceHandle geometryDirty;
    VSMCacheResources cache;
    VSMState* state;
    fg::RenderDevice* device;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VSMBinData {
    VirtualResourceHandle candList;
    VirtualResourceHandle dirtyList;
    VirtualResourceHandle drawClear;
    VirtualResourceHandle pageArgs[kVSMStreamCount];
    VirtualResourceHandle geometryDirty;
    VSMCacheResources cache;
    VSMState* state;
    fg::RenderDevice* device;
    VSMDrawConfig config;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VSMAtlasData {
    VirtualResourceHandle atlas;
    VirtualResourceHandle dirtyList;
    VirtualResourceHandle drawClear;
    VirtualResourceHandle pageArgs[kVSMStreamCount];
    VirtualResourceHandle geometryDirty;
    VSMCacheResources cache;
    VSMState* state;
    fg::RenderDevice* device;
    VSMDrawConfig config;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VSMDebugData {
    VirtualResourceHandle depth;
    VirtualResourceHandle material;
    VirtualResourceHandle dirtyList;
    VirtualResourceHandle mask;
    VirtualResourceHandle output;
    VSMCacheResources cache;
    VSMState* state;
    fg::RenderDevice* device;
    u32 width;
    u32 height;
};

struct VSMDynAllocData {
    VirtualResourceHandle needed;
    VirtualResourceHandle dynTable;
    VSMState* state;
    fg::RenderDevice* device;
    VSMDynConfig config;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VSMDynBinData {
    VirtualResourceHandle dynTable;
    VirtualResourceHandle order;
    VirtualResourceHandle dynArgs;
    VSMState* state;
    fg::RenderDevice* device;
    VSMDynConfig config;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VSMDynAtlasData {
    VirtualResourceHandle dynAtlas;
    VirtualResourceHandle dynArgs;
    VSMState* state;
    fg::RenderDevice* device;
    VSMDynConfig config;
    xray::profiler::GPUProfiler* gpuProfiler;
};

struct VSMHudData {
    VirtualResourceHandle hudMap;
    VirtualResourceHandle order;
    VSMState* state;
    fg::RenderDevice* device;
    VSMDynConfig config;
    xray::profiler::GPUProfiler* gpuProfiler;
};

nvrhi::BufferHandle MakeUAVBuffer(nvrhi::IDevice* nvDevice, const char* name, u64 bytes, u32 stride, bool raw)
{
    nvrhi::BufferDesc desc;
    desc.debugName = name;
    desc.byteSize = bytes;
    desc.structStride = raw ? 0 : stride;
    desc.canHaveUAVs = true;
    desc.canHaveRawViews = raw;
    desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
    desc.keepInitialState = true;
    return nvDevice->createBuffer(desc);
}

nvrhi::IBuffer* VsmParamsCB(nvrhi::ICommandList* cmdList, fg::RenderDevice* device, const VSMState& state)
{
    auto cb = GetPassResourceCache().GetOrCreateVolatileCB("VSM", "VsmParams", sizeof(VsmParams), device, 64);
    cmdList->writeBuffer(cb, &state.params, sizeof(VsmParams));
    return cb;
}

nvrhi::IBuffer* ResidParamsCB(nvrhi::ICommandList* cmdList, fg::RenderDevice* device, const VSMState& state)
{
    auto cb = GetPassResourceCache().GetOrCreateVolatileCB("VSM", "ResidParams", sizeof(VsmResidParams), device);
    cmdList->writeBuffer(cb, &state.residParams, sizeof(VsmResidParams));
    return cb;
}

bool EnsurePipelines(fg::RenderDevice* device, VSMState& state)
{
    if (state.markPipeline && state.residPipeline && state.debugPipeline && state.clearPipeline
        && state.binPrepPipeline && state.binCountPipeline && state.binReservePipeline
        && state.binPipeline && state.argsPipeline && state.pagePipeline && state.pageATPipeline && state.resolvePipeline
        && state.allocPipeline && state.dynBinPipeline && state.dynArgsPipeline && state.touchPipeline)
        return true;
    if (state.pipelinesFailed)
        return false;

    nvrhi::IDevice* nvDevice = device->GetNVRHIDevice();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    if (!nvDevice || !shaderLoader)
        return false;

    auto markResult = shaderLoader->LoadComputeShader("vsm_mark");
    auto residResult = shaderLoader->LoadComputeShader("vsm_resid");
    auto debugResult = shaderLoader->LoadComputeShader("vsm_debug_view");
    auto clearVsResult = shaderLoader->LoadVertexShader("vsm_clear", "main");
    auto clearPsResult = shaderLoader->LoadPixelShader("vsm_clear", "main");
    auto binPrepResult = shaderLoader->LoadComputeShader("vsm_bin_prep");
    auto binCountResult = shaderLoader->LoadComputeShader("vsm_bin_count");
    auto binReserveResult = shaderLoader->LoadComputeShader("vsm_bin_reserve");
    auto binResult = shaderLoader->LoadComputeShader("vsm_bin_cluster");
    auto argsResult = shaderLoader->LoadComputeShader("vsm_draw_args");
    auto pageVsResult = shaderLoader->LoadVertexShader("vsm_page_pull", "main");
    auto pagePsResult = shaderLoader->LoadPixelShader("vsm_page", "main");
    auto pageATPsResult = shaderLoader->LoadPixelShader("vsm_page_at", "main");
    auto resolveResult = shaderLoader->LoadComputeShader("vsm_resolve");
    if (!resolveResult.handle || !resolveResult.reflection) {
        Msg("! [VSM] resolve shader failed to load");
        state.pipelinesFailed = true;
        return false;
    }
    auto filterResult = shaderLoader->LoadComputeShader("vsm_filter");
    auto allocResult = shaderLoader->LoadComputeShader("vsm_alloc");
    auto dynBinResult = shaderLoader->LoadComputeShader("vsm_bin_dyn");
    auto dynArgsResult = shaderLoader->LoadComputeShader("vsm_dyn_draw_args");
    auto touchResult = shaderLoader->LoadComputeShader("vsm_dyn_touch");
    if (!allocResult.handle || !allocResult.reflection || !dynBinResult.handle || !dynBinResult.reflection
        || !dynArgsResult.handle || !dynArgsResult.reflection || !touchResult.handle || !touchResult.reflection) {
        Msg("! [VSM] dynamic atlas shaders failed to load");
        state.pipelinesFailed = true;
        return false;
    }
    if (!markResult.handle || !markResult.reflection || !residResult.handle || !residResult.reflection
        || !debugResult.handle || !debugResult.reflection || !clearVsResult.handle || !clearVsResult.reflection
        || !clearPsResult.handle || !clearPsResult.reflection || !binResult.handle || !binResult.reflection
        || !binPrepResult.handle || !binPrepResult.reflection
        || !binCountResult.handle || !binCountResult.reflection
        || !binReserveResult.handle || !binReserveResult.reflection
        || !argsResult.handle || !argsResult.reflection || !pageVsResult.handle || !pageVsResult.reflection
        || !pagePsResult.handle || !pagePsResult.reflection || !pageATPsResult.handle || !pageATPsResult.reflection) {
        Msg("! [VSM] shaders failed to load");
        state.pipelinesFailed = true;
        return false;
    }
    state.pageVS = pageVsResult.handle;
    state.pagePS = pagePsResult.handle;
    state.pageATPS = pageATPsResult.handle;

    auto& cache = GetPassResourceCache();
    state.markLayout = cache.GetOrCreateBindingLayoutFromReflection(*markResult.reflection, nvDevice);
    state.residLayout = cache.GetOrCreateBindingLayoutFromReflection(*residResult.reflection, nvDevice);
    state.debugLayout = cache.GetOrCreateBindingLayoutFromReflection(*debugResult.reflection, nvDevice);
    state.clearLayout = cache.GetOrCreateBindingLayoutFromReflection(*clearVsResult.reflection, *clearPsResult.reflection, nvDevice);
    state.binPrepLayout = cache.GetOrCreateBindingLayoutFromReflection(*binPrepResult.reflection, nvDevice);
    state.binCountLayout = cache.GetOrCreateBindingLayoutFromReflection(*binCountResult.reflection, nvDevice);
    state.binReserveLayout = cache.GetOrCreateBindingLayoutFromReflection(*binReserveResult.reflection, nvDevice);
    state.binLayout = cache.GetOrCreateBindingLayoutFromReflection(*binResult.reflection, nvDevice);
    state.argsLayout = cache.GetOrCreateBindingLayoutFromReflection(*argsResult.reflection, nvDevice);
    state.pageLayout = cache.GetOrCreateBindingLayoutFromReflection(*pageVsResult.reflection, *pagePsResult.reflection, nvDevice);
    state.pageATLayout = cache.GetOrCreateBindingLayoutFromReflection(*pageVsResult.reflection, *pageATPsResult.reflection, nvDevice);
    state.resolveLayout = cache.GetOrCreateBindingLayoutFromReflection(*resolveResult.reflection, nvDevice);
    if (filterResult.handle && filterResult.reflection)
        state.filterLayout = cache.GetOrCreateBindingLayoutFromReflection(*filterResult.reflection, nvDevice);
    state.allocLayout = cache.GetOrCreateBindingLayoutFromReflection(*allocResult.reflection, nvDevice);
    state.dynBinLayout = cache.GetOrCreateBindingLayoutFromReflection(*dynBinResult.reflection, nvDevice);
    state.dynArgsLayout = cache.GetOrCreateBindingLayoutFromReflection(*dynArgsResult.reflection, nvDevice);
    state.touchLayout = cache.GetOrCreateBindingLayoutFromReflection(*touchResult.reflection, nvDevice);
    if (!state.markLayout || !state.residLayout || !state.debugLayout || !state.clearLayout
        || !state.binPrepLayout || !state.binCountLayout || !state.binReserveLayout || !state.binLayout || !state.argsLayout || !state.pageLayout || !state.pageATLayout || !state.resolveLayout
        || !state.allocLayout || !state.dynBinLayout || !state.dynArgsLayout || !state.touchLayout
        ) {
        state.pipelinesFailed = true;
        return false;
    }

    nvrhi::ComputePipelineDesc markDesc;
    markDesc.CS = markResult.handle;
    markDesc.bindingLayouts = { state.markLayout };
    state.markPipeline = cache.GetOrCreateComputePipeline("VSMMark", markDesc, nvDevice);

    nvrhi::ComputePipelineDesc residDesc;
    residDesc.CS = residResult.handle;
    residDesc.bindingLayouts = { state.residLayout };
    state.residPipeline = cache.GetOrCreateComputePipeline("VSMResid", residDesc, nvDevice);

    nvrhi::ComputePipelineDesc debugDesc;
    debugDesc.CS = debugResult.handle;
    debugDesc.bindingLayouts = { state.debugLayout };
    state.debugPipeline = cache.GetOrCreateComputePipeline("VSMDebugView", debugDesc, nvDevice);

    nvrhi::FramebufferInfoEx fbInfo;
    fbInfo.depthFormat = nvrhi::Format::D16;
    nvrhi::GraphicsPipelineDesc clearDesc;
    clearDesc.VS = clearVsResult.handle;
    clearDesc.PS = clearPsResult.handle;
    clearDesc.inputLayout = nullptr;
    clearDesc.bindingLayouts = { state.clearLayout };
    clearDesc.primType = nvrhi::PrimitiveType::TriangleList;
    clearDesc.renderState.depthStencilState.depthTestEnable = true;
    clearDesc.renderState.depthStencilState.depthWriteEnable = true;
    clearDesc.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::Always;
    clearDesc.renderState.rasterState.frontCounterClockwise = false;
    clearDesc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
    state.clearPipeline = cache.GetOrCreatePipeline("VSMClear", clearDesc, fbInfo, nvDevice);

    nvrhi::ComputePipelineDesc binPrepDesc;
    binPrepDesc.CS = binPrepResult.handle;
    binPrepDesc.bindingLayouts = { state.binPrepLayout };
    state.binPrepPipeline = cache.GetOrCreateComputePipeline("VSMBinPrep", binPrepDesc, nvDevice);

    nvrhi::ComputePipelineDesc binCountDesc;
    binCountDesc.CS = binCountResult.handle;
    binCountDesc.bindingLayouts = { state.binCountLayout };
    state.binCountPipeline = cache.GetOrCreateComputePipeline("VSMBinCount", binCountDesc, nvDevice);

    nvrhi::ComputePipelineDesc binReserveDesc;
    binReserveDesc.CS = binReserveResult.handle;
    binReserveDesc.bindingLayouts = { state.binReserveLayout };
    state.binReservePipeline = cache.GetOrCreateComputePipeline("VSMBinReserve", binReserveDesc, nvDevice);

    nvrhi::ComputePipelineDesc binDesc;
    binDesc.CS = binResult.handle;
    binDesc.bindingLayouts = { state.binLayout };
    state.binPipeline = cache.GetOrCreateComputePipeline("VSMBin", binDesc, nvDevice);

    nvrhi::ComputePipelineDesc touchDesc;
    touchDesc.CS = touchResult.handle;
    touchDesc.bindingLayouts = { state.touchLayout };
    state.touchPipeline = cache.GetOrCreateComputePipeline("VSMDynTouch", touchDesc, nvDevice);

    nvrhi::ComputePipelineDesc argsDesc;
    argsDesc.CS = argsResult.handle;
    argsDesc.bindingLayouts = { state.argsLayout };
    state.argsPipeline = cache.GetOrCreateComputePipeline("VSMArgs", argsDesc, nvDevice);

    nvrhi::ComputePipelineDesc resolveDesc;
    resolveDesc.CS = resolveResult.handle;
    resolveDesc.bindingLayouts = { state.resolveLayout };
    state.resolvePipeline = cache.GetOrCreateComputePipeline("VSMResolve", resolveDesc, nvDevice);

    if (filterResult.handle && state.filterLayout) {
        nvrhi::ComputePipelineDesc filterDesc;
        filterDesc.CS = filterResult.handle;
        filterDesc.bindingLayouts = { state.filterLayout };
        state.filterPipeline = cache.GetOrCreateComputePipeline("VSMFilter", filterDesc, nvDevice);
    }

    nvrhi::ComputePipelineDesc allocDesc;
    allocDesc.CS = allocResult.handle;
    allocDesc.bindingLayouts = { state.allocLayout };
    state.allocPipeline = cache.GetOrCreateComputePipeline("VSMAlloc", allocDesc, nvDevice);

    nvrhi::ComputePipelineDesc dynBinDesc;
    dynBinDesc.CS = dynBinResult.handle;
    dynBinDesc.bindingLayouts = { state.dynBinLayout };
    state.dynBinPipeline = cache.GetOrCreateComputePipeline("VSMDynBin", dynBinDesc, nvDevice);

    nvrhi::ComputePipelineDesc dynArgsDesc;
    dynArgsDesc.CS = dynArgsResult.handle;
    dynArgsDesc.bindingLayouts = { state.dynArgsLayout };
    state.dynArgsPipeline = cache.GetOrCreateComputePipeline("VSMDynArgs", dynArgsDesc, nvDevice);

    auto* backend = device->GetBackend();
    nvrhi::IBindingLayout* bindlessLayout = backend ? backend->GetBindlessLayout() : nullptr;
    auto makePageDesc = [&](nvrhi::IShader* ps, nvrhi::IBindingLayout* layout, bool withBindless) {
        nvrhi::GraphicsPipelineDesc desc;
        desc.VS = state.pageVS;
        desc.PS = ps;
        desc.inputLayout = nullptr;
        if (withBindless && bindlessLayout)
            desc.bindingLayouts = { layout, bindlessLayout };
        else
            desc.bindingLayouts = { layout };
        desc.primType = nvrhi::PrimitiveType::TriangleList;
        desc.renderState.depthStencilState.depthTestEnable = true;
        desc.renderState.depthStencilState.depthWriteEnable = true;
        desc.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::GreaterOrEqual;
        desc.renderState.rasterState.frontCounterClockwise = false;
        desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
        desc.renderState.rasterState.depthBias = -int(roundf(state.rasterBias));
        desc.renderState.rasterState.slopeScaledDepthBias = -state.rasterSlope;
        desc.renderState.rasterState.depthBiasClamp = 0.0f;
        return desc;
    };
    state.pagePipeline = cache.GetOrCreatePipeline("VSMPage", makePageDesc(state.pagePS, state.pageLayout, false), fbInfo, nvDevice);
    state.pageATPipeline = cache.GetOrCreatePipeline("VSMPageAT", makePageDesc(state.pageATPS, state.pageATLayout, true), fbInfo, nvDevice);

    if (!state.markPipeline || !state.residPipeline || !state.debugPipeline || !state.clearPipeline
        || !state.binPrepPipeline || !state.binCountPipeline || !state.binReservePipeline
        || !state.binPipeline || !state.argsPipeline || !state.pagePipeline || !state.pageATPipeline || !state.resolvePipeline
        || !state.allocPipeline || !state.dynBinPipeline || !state.dynArgsPipeline) {
        Msg("! [VSM] pipeline creation failed");
        state.pipelinesFailed = true;
        return false;
    }
    Msg("* [VSM] pipelines initialized (raster bias %.2f / %.2f)", state.rasterBias, state.rasterSlope);
    return true;
}

bool EnsureResources(nvrhi::IDevice* nvDevice, VSMState& state)
{
    if (state.needed && state.atlas)
        return true;

    state.needed = MakeUAVBuffer(nvDevice, "VSM_Needed", u64(kVSMPageCount) * sizeof(u32), sizeof(u32), false);
    state.pageTable = MakeUAVBuffer(nvDevice, "VSM_PageTable", u64(kVSMPageCount) * sizeof(u32), sizeof(u32), false);
    state.pageList = MakeUAVBuffer(nvDevice, "VSM_PageList", u64(kVSMStaticSlots) * sizeof(u32) * 4, sizeof(u32) * 4, false);
    state.physTile = MakeUAVBuffer(nvDevice, "VSM_PhysTile", u64(kVSMStaticSlots) * sizeof(u32) * 2, sizeof(u32) * 2, false);
    state.slotDirty = MakeUAVBuffer(nvDevice, "VSM_SlotDirty", u64(kVSMStaticSlots) * sizeof(u32), sizeof(u32), false);
    state.geometryDirty = MakeUAVBuffer(nvDevice, "VSM_GeometryDirty",
        u64(kVSMStaticSlots) * sizeof(u32) * 2, sizeof(u32) * 2, false);
    state.dirtyList = MakeUAVBuffer(nvDevice, "VSM_DirtyList", u64(kVSMDirtyListWords) * sizeof(u32), sizeof(u32), false);
    state.slotFrame = MakeUAVBuffer(nvDevice, "VSM_SlotFrame", u64(kVSMStaticSlots) * sizeof(u32), sizeof(u32), false);
    state.slotPivot = MakeUAVBuffer(nvDevice, "VSM_SlotPivot", u64(kVSMStaticSlots) * sizeof(float) * 4, sizeof(float) * 4, false);
    state.slotSun = MakeUAVBuffer(nvDevice, "VSM_SlotSun", u64(kVSMStaticSlots) * sizeof(float) * 4, sizeof(float) * 4, false);
    state.dynPageTable = MakeUAVBuffer(nvDevice, "VSM_DynPageTable", u64(kVSMPageCount) * sizeof(u32), sizeof(u32), false);
    state.dynPageList = MakeUAVBuffer(nvDevice, "VSM_DynPageList", u64(kVSMMaxPhys) * sizeof(u32) * 4, sizeof(u32) * 4, false);
    state.dynAllocInfo = MakeUAVBuffer(nvDevice, "VSM_DynAllocInfo", sizeof(u32) * 8, sizeof(u32), false);
    state.dynStats = MakeUAVBuffer(nvDevice, "VSM_DynStats", sizeof(u32) * 16, sizeof(u32), false);
    {
        static const u32 kDynCaps[kVSMDynStreamCount] = { kVSMDynPairCapOpaque, kVSMDynPairCapAT, kVSMDynPairCapSkinned };
        static const char* kDynNames[kVSMDynStreamCount] = { "Opaque", "AT", "Skinned" };
        for (u32 i = 0; i < kVSMDynStreamCount; ++i) {
            string64 nm;
            xr_sprintf(nm, "VSM_DynPairs%s", kDynNames[i]);
            state.dynPairs[i] = MakeUAVBuffer(nvDevice, nm, u64(kDynCaps[i]) * sizeof(u32) * 2, sizeof(u32) * 2, false);
            nvrhi::BufferDesc desc;
            xr_sprintf(nm, "VSM_DynArgs%s", kDynNames[i]);
            desc.debugName = nm;
            desc.byteSize = sizeof(u32) * 4;
            desc.canHaveUAVs = true;
            desc.canHaveRawViews = true;
            desc.isDrawIndirectArgs = true;
            desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
            desc.keepInitialState = true;
            state.dynArgs[i] = nvDevice->createBuffer(desc);
            if (!state.dynPairs[i] || !state.dynArgs[i]) {
                Msg("! [VSM] dynamic pair arena creation failed");
                state.needed = nullptr;
                return false;
            }
        }
    }
    {
        nvrhi::BufferDesc desc;
        desc.debugName = "VSM_Counters";
        desc.byteSize = sizeof(u32) * kVSMCounterWords;
        desc.canHaveUAVs = true;
        desc.canHaveRawViews = true;
        desc.isDrawIndirectArgs = true;
        desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
        desc.keepInitialState = true;
        state.drawClear = nvDevice->createBuffer(desc);
        desc.debugName = "VSM_DynClearArgs";
        desc.byteSize = sizeof(u32) * 4;
        state.dynClearArgs = nvDevice->createBuffer(desc);
    }
    state.binStats = MakeUAVBuffer(nvDevice, "VSM_BinStats", sizeof(u32) * 8, sizeof(u32), false);
    state.candList = MakeUAVBuffer(nvDevice, "VSM_CandList", u64(2) * kVSMDirtyListWords * sizeof(u32) * 4, sizeof(u32) * 4, false);
    state.pageCount = MakeUAVBuffer(nvDevice, "VSM_PageCount", u64(kVSMDirtyListWords) * sizeof(u32) * 4, sizeof(u32) * 4, false);
    state.pairBase = MakeUAVBuffer(nvDevice, "VSM_PairBase", u64(kVSMDirtyListWords) * sizeof(u32) * 4, sizeof(u32) * 4, false);
    {
        nvrhi::BufferDesc desc;
        desc.debugName = "VSM_BinArgs";
        desc.byteSize = sizeof(u32) * 4;
        desc.canHaveUAVs = true;
        desc.canHaveRawViews = true;
        desc.isDrawIndirectArgs = true;
        desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
        desc.keepInitialState = true;
        state.binArgs = nvDevice->createBuffer(desc);
        desc.debugName = "VSM_EmitArgs";
        state.emitArgs = nvDevice->createBuffer(desc);
    }
    for (u32 i = 0; i < kVSMStreamCount; ++i) {
        string64 nm;
        xr_sprintf(nm, "VSM_Pairs%s", kStreamNames[i]);
        state.pairs[i] = MakeUAVBuffer(nvDevice, nm, u64(kPairCaps[i]) * sizeof(u32) * 2, sizeof(u32) * 2, false);
        state.pairCapacity[i] = kPairCaps[i];
        nvrhi::BufferDesc desc;
        xr_sprintf(nm, "VSM_PageArgs%s", kStreamNames[i]);
        desc.debugName = nm;
        desc.byteSize = sizeof(u32) * 4;
        desc.canHaveUAVs = true;
        desc.canHaveRawViews = true;
        desc.isDrawIndirectArgs = true;
        desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
        desc.keepInitialState = true;
        state.pageArgs[i] = nvDevice->createBuffer(desc);
        if (!state.pairs[i] || !state.pageArgs[i]) {
            Msg("! [VSM] pair arena creation failed");
            state.needed = nullptr;
            return false;
        }
    }
    {
        nvrhi::TextureDesc desc;
        desc.width = kVSMAtlasW * kVSMPageSize;
        desc.height = kVSMAtlasH * kVSMPageSize;
        desc.format = nvrhi::Format::D16;
        desc.debugName = "VSM_Atlas";
        desc.isShaderResource = true;
        desc.isRenderTarget = true;
        desc.isTypeless = true;
        desc.useClearValue = true;
        desc.clearValue = nvrhi::Color(0.0f);
        desc.initialState = nvrhi::ResourceStates::DepthWrite;
        desc.keepInitialState = true;
        state.atlas = nvDevice->createTexture(desc);
    }
    {
        nvrhi::TextureDesc desc;
        desc.width = kVSMAtlasWDyn * kVSMPageSize;
        desc.height = kVSMAtlasHDyn * kVSMPageSize;
        desc.format = nvrhi::Format::D16;
        desc.debugName = "VSM_AtlasDyn";
        desc.isShaderResource = true;
        desc.isRenderTarget = true;
        desc.isTypeless = true;
        desc.useClearValue = true;
        desc.clearValue = nvrhi::Color(0.0f);
        desc.initialState = nvrhi::ResourceStates::DepthWrite;
        desc.keepInitialState = true;
        state.dynAtlas = nvDevice->createTexture(desc);
    }
    {
        nvrhi::TextureDesc desc;
        desc.width = kVSMHudMapSize;
        desc.height = kVSMHudMapSize;
        desc.format = nvrhi::Format::D16;
        desc.debugName = "VSM_Hud";
        desc.isShaderResource = true;
        desc.isRenderTarget = true;
        desc.isTypeless = true;
        desc.useClearValue = true;
        desc.clearValue = nvrhi::Color(0.0f);
        desc.initialState = nvrhi::ResourceStates::DepthWrite;
        desc.keepInitialState = true;
        state.hudMap = nvDevice->createTexture(desc);
    }
    state.physInit = false;
    state.atlasFirst = true;
    state.primeFrames = kVSMPrimeFrames;
    state.primeTraceLeft = kVSMPrimeTraceFrames;
    state.primeTraceIdx = 0;
    state.primeTraceQuiet = 0;

    if (!state.needed || !state.dynClearArgs || !state.pageTable || !state.pageList || !state.physTile
        || !state.slotDirty || !state.dirtyList || !state.drawClear || !state.slotFrame || !state.slotPivot || !state.slotSun || !state.atlas || !state.binStats
        || !state.binArgs || !state.emitArgs || !state.candList || !state.pageCount || !state.pairBase
        || !state.geometryDirty
        || !state.dynPageTable || !state.dynPageList || !state.dynAllocInfo || !state.dynAtlas || !state.dynStats || !state.hudMap) {
        Msg("! [VSM] resource creation failed");
        state.needed = nullptr;
        state.atlas = nullptr;
        return false;
    }
    Msg("* [VSM] static atlas %ux%u D16, %u toroidal slots", kVSMAtlasW * kVSMPageSize, kVSMAtlasH * kVSMPageSize, kVSMStaticSlots);
    return true;
}

bool EnsurePairCapacity(nvrhi::IDevice* nvDevice, VSMState& state, const VSMDrawConfig& config)
{
    nvrhi::BufferHandle buffers[kVSMStreamCount];
    u32 capacity[kVSMStreamCount];
    for (u32 i = 0; i < kVSMStreamCount; ++i) {
        capacity[i] = std::max(state.pairCapacity[i], config.minimumPairCapacity[i]);
        buffers[i] = state.pairs[i];
        if (capacity[i] == state.pairCapacity[i])
            continue;
        string64 name;
        xr_sprintf(name, "VSM_Pairs%s", kStreamNames[i]);
        buffers[i] = MakeUAVBuffer(nvDevice, name, u64(capacity[i]) * sizeof(u32) * 2, sizeof(u32) * 2, false);
        if (!buffers[i]) {
            Msg("! [VSM] cannot allocate %u %s pairs for complete coarse coverage", capacity[i], kStreamNames[i]);
            return false;
        }
    }
    for (u32 i = 0; i < kVSMStreamCount; ++i) {
        if (capacity[i] != state.pairCapacity[i])
            Msg("* [VSM] %s pair capacity: %u -> %u", kStreamNames[i], state.pairCapacity[i], capacity[i]);
        state.pairs[i] = buffers[i];
        state.pairCapacity[i] = capacity[i];
    }
    return true;
}

bool EnsureMaskTargets(nvrhi::IDevice* nvDevice, VSMState& state, u32 width, u32 height)
{
    if (state.mask[0] && state.mask[1] && state.maskWidth == width && state.maskHeight == height)
        return true;
    for (u32 i = 0; i < 2; ++i) {
        nvrhi::TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = nvrhi::Format::RGBA16_FLOAT;
        desc.debugName = i == 0 ? "VSM_Mask0" : "VSM_Mask1";
        desc.isShaderResource = true;
        desc.isUAV = true;
        desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
        desc.keepInitialState = true;
        state.mask[i] = nvDevice->createTexture(desc);
    }
    state.maskWidth = width;
    state.maskHeight = height;
    state.maskSlot = 0;
    state.resolveCount = 0;
    state.maskReady = false;
    if (!state.mask[0] || !state.mask[1]) {
        Msg("! [VSM] mask creation failed (%ux%u)", width, height);
        return false;
    }
    Msg("* [VSM] mask targets %ux%u RGBA16F x2", width, height);
    return true;
}

void ProcessReadback(nvrhi::IDevice* nvDevice, VSMState& state)
{
    for (auto& slot : state.readback)
    {
        if (!slot.lease)
            continue;
        R_ASSERT(GEnv.Backend);
        const auto completion = GEnv.Backend->PollSubmissionLease(slot.lease);
        R_ASSERT2(completion != IRenderBackend::SubmissionLeaseState::Unknown,
            "VSM readback lost its submission lease");
        if (completion == IRenderBackend::SubmissionLeaseState::Open
            || completion == IRenderBackend::SubmissionLeaseState::Pending)
            continue;
        if (completion == IRenderBackend::SubmissionLeaseState::Failed || !slot.captured)
        {
            if (slot.cacheEpoch == state.invalidations)
                InvalidateVSMCache(state);
        }
        else if (slot.sequence > state.readbackLatest)
        {
            const auto* mapped = static_cast<const u8*>(nvDevice->mapBuffer(slot.buffer, nvrhi::CpuAccessMode::Read));
            R_ASSERT2(mapped, "Cannot map a completed VSM readback");
            const auto* words = reinterpret_cast<const u32*>(mapped);
            u32 total = 0;
            for (u32 level = 0; level < kVSMLevels; ++level)
            {
                state.levelPages[level] = std::min(words[8 + level], kVSMPagesPerLevel);
                total += state.levelPages[level];
            }
            state.markPages = total;
            state.dirtyPages = std::min(words[1], kVSMStaticSlots);
            state.deferredPages = std::min(words[7], 2u * kVSMStaticSlots);
            state.wrongPages = std::min(words[4], kVSMStaticSlots);
            state.refreshPages = std::min(words[5], kVSMStaticSlots);
            state.overduePages = std::min(words[6], kVSMStaticSlots);
            const u32* bin = words + kReadbackBinOffset;
            state.binDraws = bin[0];
            state.binInstances = bin[1];
            state.binMaxVisited = bin[2];
            state.binLodCulled = bin[3];
            state.binDrops = bin[7];
            const u32* dyn = words + kReadbackDynOffset;
            state.dynCasters = dyn[0] + dyn[8];
            state.dynInstances = dyn[1] + dyn[9];
            state.dynMaxPages = std::max(dyn[2], dyn[10]);
            if (slot.cacheCaptured && slot.cacheEpoch == state.invalidations)
            {
                const auto* tiles = reinterpret_cast<const u32*>(mapped + kReadbackTileOffset);
                const auto* pivots = reinterpret_cast<const Fvector4*>(mapped + kReadbackPivotOffset);
                const auto* suns = reinterpret_cast<const Fvector4*>(mapped + kReadbackSunOffset);
                const auto* geometry = reinterpret_cast<const u32*>(mapped + kReadbackGeometryOffset);
                state.cachedTiles.resize(kVSMStaticSlots);
                for (u32 i = 0; i < kVSMStaticSlots; ++i)
                {
                    auto& tile = state.cachedTiles[i];
                    tile.page[0] = tiles[2 * i];
                    tile.page[1] = tiles[2 * i + 1];
                    tile.pivot = pivots[i];
                    tile.sun = suns[i];
                    tile.published = geometry[2 * i + 1] != 2u
                        && (tile.sun.x != 0.0f || tile.sun.y != 0.0f || tile.sun.z != 0.0f);
                }
                state.cachedDemandEpoch = slot.cacheEpoch;
            }
            nvDevice->unmapBuffer(slot.buffer);
            state.readbackLatest = slot.sequence;
        }
        GEnv.Backend->ReleaseSubmissionLease(slot.lease);
        slot.lease = 0;
    }
}

void PrepareReadback(nvrhi::IDevice* device, VSMState& state)
{
    R_ASSERT(GEnv.Backend && GEnv.Backend->SupportsSubmissionLeases());
    auto& slot = state.readback[state.readbackWrite];
    if (slot.lease)
    {
        GEnv.Backend->WaitForIdle();
        ProcessReadback(device, state);
    }
    R_ASSERT2(!slot.lease, "Cannot reuse an incomplete VSM readback");
    const u64 bytes = state.cachedDemandEnabled ? kReadbackCacheBytes : kReadbackTileOffset;
    if (!slot.buffer || slot.buffer->getDesc().byteSize < bytes)
    {
        nvrhi::BufferDesc desc;
        desc.debugName = "VSM_Readback";
        desc.byteSize = bytes;
        desc.cpuAccess = nvrhi::CpuAccessMode::Read;
        desc.initialState = nvrhi::ResourceStates::CopyDest;
        desc.keepInitialState = true;
        slot.buffer = device->createBuffer(desc);
        R_ASSERT2(slot.buffer, "Cannot allocate the VSM readback snapshot");
    }
    slot.lease = GEnv.Backend->OpenSubmissionLease();
    R_ASSERT(slot.lease);
    slot.sequence = ++state.readbackSequence;
    slot.cacheEpoch = state.invalidations;
    slot.demand = state.params;
    slot.captured = false;
    slot.cacheCaptured = false;
    state.readbackRecording = state.readbackWrite;
    state.readbackWrite = (state.readbackWrite + 1) % VSMState::kReadbackSlots;
}

void ScheduleReadback(nvrhi::ICommandList* cmdList, const FrameGraph& graph, const VSMResolveData& data)
{
    auto& state = *data.state;
    auto& slot = state.readback[data.readbackSlot];
    auto* destination = graph.GetPhysicalBuffer(data.readback);
    R_ASSERT(slot.lease && destination == slot.buffer.Get());
    cmdList->setBufferState(destination, nvrhi::ResourceStates::CopyDest);
    cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::CopySource);
    cmdList->setBufferState(state.binStats, nvrhi::ResourceStates::CopySource);
    cmdList->setBufferState(state.dynStats, nvrhi::ResourceStates::CopySource);
    cmdList->copyBuffer(destination, 0, state.drawClear, 0, sizeof(u32) * kVSMCounterWords);
    cmdList->copyBuffer(destination, u64(kReadbackBinOffset) * sizeof(u32), state.binStats, 0, sizeof(u32) * 8);
    cmdList->copyBuffer(destination, u64(kReadbackDynOffset) * sizeof(u32), state.dynStats, 0, sizeof(u32) * 16);
    if (state.cachedDemandEnabled && state.physInit)
    {
        auto copy = [&](VirtualResourceHandle handle, u64 offset, u64 bytes)
        {
            auto* source = graph.GetPhysicalBuffer(handle);
            cmdList->setBufferState(source, nvrhi::ResourceStates::CopySource);
            cmdList->copyBuffer(destination, offset, source, 0, bytes);
        };
        copy(data.cache.physTile, kReadbackTileOffset, u64(kVSMStaticSlots) * sizeof(u32) * 2);
        copy(data.cache.slotPivot, kReadbackPivotOffset, u64(kVSMStaticSlots) * sizeof(Fvector4));
        copy(data.cache.slotSun, kReadbackSunOffset, u64(kVSMStaticSlots) * sizeof(Fvector4));
        copy(data.geometryDirty, kReadbackGeometryOffset, u64(kVSMStaticSlots) * sizeof(u32) * 2);
        slot.cacheCaptured = true;
    }
    slot.captured = true;
}

void AddGeometryDemand(GPUCullingManager& geometry, const VSMState& state)
{
    const float errorScale = std::max(0.1f, ps_r_vsm_cluster_lod) / float(kVSMVirtualRes);
    const auto addView = [&](const VsmParams& params)
    {
        for (const auto& footprint : params.level)
        {
            if (!(footprint.z > 0.0f))
                continue;
            GeometryDemandView demand;
            demand.valid = true;
            demand.errorBound = footprint.z * errorScale;
            demand.orthographicBounds = true;
            demand.worldToBounds = params.view;
            demand.boundsMinimum.set(footprint.x, footprint.y, kVSMZNear);
            demand.boundsMaximum.set(footprint.x + footprint.z, footprint.y + footprint.z, kVSMZFar);
            geometry.AddShadowGeometryDemand(demand);
        }
    };
    addView(state.params);
    if (!state.cachedDemandEnabled)
        return;
    for (const auto& slot : state.readback)
    {
        if (slot.lease && slot.sequence > state.readbackLatest && slot.cacheEpoch == state.invalidations
            && memcmp(&slot.demand, &state.params, sizeof(VsmParams)) != 0)
            addView(slot.demand);
    }
    if (state.cachedDemandEpoch != state.invalidations)
        return;
    for (u32 level = 0; level < kVSMLevels; ++level)
    {
        Fbox bounds;
        bounds.invalidate();
        bool valid = false;
        const u32 baseX = u32(state.pageBase[level][0]) + u32(state.tileBias[level][0]);
        const u32 baseY = u32(state.pageBase[level][1]) + u32(state.tileBias[level][1]);
        const float width = state.params.level[level].z / float(kVSMPagesAxis);
        for (u32 i = level * kVSMPagesPerLevel; i < (level + 1) * kVSMPagesPerLevel; ++i)
        {
            const auto& tile = state.cachedTiles[i];
            if (!tile.published || tile.page[0] - baseX >= kVSMPagesAxis
                || tile.page[1] - baseY >= kVSMPagesAxis)
                continue;
            const Fvector pivot = { tile.pivot.x, tile.pivot.y, tile.pivot.z };
            const Fvector sun = { tile.sun.x, tile.sun.y, tile.sun.z };
            Fvector up = { 0.0f, 1.0f, 0.0f };
            if (_abs(sun.y) > 0.99f)
                up.set(0.0f, 0.0f, 1.0f);
            up.mad(sun, -up.dotproduct(sun)).normalize();
            Fvector right;
            right.crossproduct(up, sun);
            Fvector center = pivot;
            center.mad(right, tile.pivot.w + width * 0.5f);
            center.mad(up, tile.sun.w + width * 0.5f);
            center.mad(sun, (kVSMZNear + kVSMZFar) * 0.5f);
            state.sunView.transform_tiny(center);
            Fvector localRight, localUp, localForward;
            state.sunView.transform_dir(localRight, right);
            state.sunView.transform_dir(localUp, up);
            state.sunView.transform_dir(localForward, sun);
            const float halfWidth = width * 0.5f;
            const float halfDepth = (kVSMZFar - kVSMZNear) * 0.5f;
            const Fvector radius = {
                (_abs(localRight.x) + _abs(localUp.x)) * halfWidth + _abs(localForward.x) * halfDepth,
                (_abs(localRight.y) + _abs(localUp.y)) * halfWidth + _abs(localForward.y) * halfDepth,
                (_abs(localRight.z) + _abs(localUp.z)) * halfWidth + _abs(localForward.z) * halfDepth };
            Fvector corner;
            corner.sub(center, radius);
            bounds.modify(corner);
            corner.add(center, radius);
            bounds.modify(corner);
            valid = true;
        }
        if (valid)
        {
            GeometryDemandView demand;
            demand.valid = true;
            demand.errorBound = state.params.level[level].z * errorScale;
            demand.orthographicBounds = true;
            demand.worldToBounds = state.sunView;
            demand.boundsMinimum = bounds.vMin;
            demand.boundsMaximum = bounds.vMax;
            geometry.AddShadowGeometryDemand(demand);
        }
    }
}

void LogPrimeTrace(VSMState& state)
{
    if (state.primeTraceLeft == 0 || state.readbackLatest == 0)
        return;
    --state.primeTraceLeft;
    const bool onScreen = Device.dwPrecacheFrame == 0;
    Msg("[VSM prime] f=%u primeLeft=%u wrong=%u dirty=%u budget=%d loadscreen=%d",
        state.primeTraceIdx++, state.primeFrames, state.wrongPages, state.dirtyPages, ps_r_vsm_dirty_budget, onScreen ? 0 : 1);
    state.primeTraceQuiet = (onScreen && state.dirtyPages == 0) ? state.primeTraceQuiet + 1 : 0;
    if (state.primeTraceQuiet >= kVSMPrimeTraceQuiet) {
        Msg("[VSM prime] drained: world visible and dirty==0 by frame %u", state.primeTraceIdx);
        state.primeTraceLeft = 0;
    }
}

void LogTelemetry(VSMState& state)
{
    if (ps_r_vsm_debug < 1)
        return;
    LogPrimeTrace(state);
    if (Device.dwTimeGlobal - state.lastLogTime < 2000)
        return;
    state.lastLogTime = Device.dwTimeGlobal;
    Msg("[VSM] mark: pages=%u | L0=%u L1=%u L2=%u L3=%u L4=%u L5=%u | sun %s rate %.2e rad/f step max %.3f deg | pivot (%.0f %.0f %.0f) relabels %u | base %.1f m k %.2f | inval %u boltHeld %u",
        state.markPages, state.levelPages[0], state.levelPages[1], state.levelPages[2],
        state.levelPages[3], state.levelPages[4], state.levelPages[5],
        state.sunMoving ? "moving" : "static", state.sunRate, state.sunStepMax,
        state.pivot.x, state.pivot.y, state.pivot.z, state.relabels,
        ps_r_vsm_base, ps_r_vsm_cluster_lod, state.invalidations, state.boltHeld);
    state.boltHeld = 0;
    state.relabels = 0;
    Msg("[VSM] static: dirty=%u/%u rendered | deferred=%u | wrong=%u refresh=%u overdue=%u | fine wrong budget=%d fine refresh budget=%u (floor %d, stretch %.1f, lod bias %u) prime=%u | interval L0=%u L1=%u L2=%u L3=%u L4=%u L5=%u | cache %s",
        state.dirtyPages, state.markPages, state.deferredPages, state.wrongPages, state.refreshPages, state.overduePages, ps_r_vsm_dirty_budget, state.refreshBudget, ps_r_vsm_refresh_budget, state.refreshStretch, state.lodBias, state.primeFrames,
        state.refreshInterval[0], state.refreshInterval[1], state.refreshInterval[2], state.refreshInterval[3], state.refreshInterval[4], state.refreshInterval[5],
        ps_r_vsm_cache ? "on" : "off");
    Msg("[VSM] bin: pages=%u pairs=%u maxVisited=%u drops=%u | k=%.2f at=%d",
        state.binDraws, state.binInstances, state.binMaxVisited, state.binDrops, ps_r_vsm_cluster_lod, ps_r_vsm_at);
    Msg("[VSM] dyn: casters=%u instances=%u maxPages=%u | blend_dyn %.2f",
        state.dynCasters, state.dynInstances, state.dynMaxPages, ps_r_vsm_ta_blend_dyn);
    state.sunStepMax = 0.0f;
}

void ExecuteMark(fg::RenderContext* ctx, const FrameGraph& fg, const VSMMarkData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    nvrhi::ITexture* depth = fg.GetPhysicalTexture(data.depth);
    nvrhi::ITexture* material = fg.GetPhysicalTexture(data.material);
    if (!cmdList || !nvDevice || !depth || !material)
        return;
    if (!EnsurePipelines(data.device, state))
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* markRefl = shaderLoader->GetCachedReflection("vsm_mark", ".cs");
    if (!markRefl)
        return;

    auto vsmCB = VsmParamsCB(cmdList, data.device, state);

    const u32 markStep = ps_r_vsm_mark_half ? ((data.width >= 2560u || data.height >= 1440u) ? 4u : 2u) : 1u;
    static constexpr u8 kQuadJitter[16][2] = {
        {0,0},{2,2},{2,0},{0,2}, {1,1},{3,3},{3,1},{1,3},
        {1,0},{3,2},{3,0},{1,2}, {0,1},{2,3},{2,1},{0,3},
    };
    VsmMarkParams mp = {};
    mp.invViewProj = state.curViewProjValid ? state.curInvViewProj : Device.mInvFullTransform;
    mp.screen.set(float(data.width), float(data.height), 1.0f / float(data.width), 1.0f / float(data.height));
    mp.markStep = markStep;
    mp.lodBias = state.lodBias;
    if (markStep > 1u) {
        const u32 idx = state.frame & (markStep == 4u ? 15u : 3u);
        const u32 shift = markStep == 4u ? 0u : 1u;
        mp.sampleOffset[0] = kQuadJitter[idx][0] >> shift;
        mp.sampleOffset[1] = kQuadJitter[idx][1] >> shift;
    }
    auto markCB = cache.GetOrCreateVolatileCB("VSM", "MarkParams", sizeof(VsmMarkParams), data.device);
    cmdList->writeBuffer(markCB, &mp, sizeof(mp));

    const bool dyn = state.dynActive;
    cmdList->setBufferState(state.needed, nvrhi::ResourceStates::CopyDest);
    cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::CopyDest);
    cmdList->setBufferState(state.binStats, nvrhi::ResourceStates::CopyDest);
    if (dyn) {
        cmdList->setBufferState(state.dynPageTable, nvrhi::ResourceStates::CopyDest);
        cmdList->setBufferState(state.dynAllocInfo, nvrhi::ResourceStates::CopyDest);
        cmdList->setBufferState(state.dynStats, nvrhi::ResourceStates::CopyDest);
    }
    if (!state.physInit) {
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.physTile), nvrhi::ResourceStates::CopyDest);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotFrame), nvrhi::ResourceStates::CopyDest);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotPivot), nvrhi::ResourceStates::CopyDest);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotSun), nvrhi::ResourceStates::CopyDest);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotDirty), nvrhi::ResourceStates::CopyDest);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.geometryDirty), nvrhi::ResourceStates::CopyDest);
    }
    cmdList->clearBufferUInt(state.needed, 0);
    cmdList->clearBufferUInt(state.drawClear, 0);
    cmdList->clearBufferUInt(state.binStats, 0);
    if (dyn) {
        cmdList->clearBufferUInt(state.dynPageTable, 0xFFFFFFFFu);
        cmdList->clearBufferUInt(state.dynAllocInfo, 0);
        cmdList->clearBufferUInt(state.dynStats, 0);
    }
    if (!state.physInit) {
        cmdList->clearBufferUInt(fg.GetPhysicalBuffer(data.cache.physTile), 0xFFFFFFFFu);
        cmdList->clearBufferUInt(fg.GetPhysicalBuffer(data.cache.slotFrame), 0);
        cmdList->clearBufferUInt(fg.GetPhysicalBuffer(data.cache.slotPivot), 0);
        cmdList->clearBufferUInt(fg.GetPhysicalBuffer(data.cache.slotSun), 0);
        cmdList->clearBufferUInt(fg.GetPhysicalBuffer(data.cache.slotDirty), 0);
        cmdList->clearBufferUInt(fg.GetPhysicalBuffer(data.geometryDirty), 0);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.physTile), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotFrame), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotPivot), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotSun), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotDirty), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.geometryDirty), nvrhi::ResourceStates::UnorderedAccess);
        state.physInit = true;
    }
    cmdList->setBufferState(state.needed, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.binStats, nvrhi::ResourceStates::UnorderedAccess);
    if (dyn) {
        cmdList->setBufferState(state.dynPageTable, nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(state.dynAllocInfo, nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(state.dynStats, nvrhi::ResourceStates::UnorderedAccess);
    }

    auto* staticGlobals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), data.device);
    BindingSetBuilder bsb(*markRefl, nvDevice, "VSM.Mark");
    bsb.ConstantBuffer("static_globals", staticGlobals)
       .ConstantBuffer("VsmParams", vsmCB)
       .ConstantBuffer("VsmMarkParams", markCB)
       .Texture("g_Depth", depth)
       .Texture("g_Material", material)
       .BufferUAV("g_Needed", state.needed);
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.markLayout, nvDevice);
    if (!bindingSet)
        return;

    nvrhi::ComputeState cs;
    cs.pipeline = state.markPipeline;
    cs.bindings = { bindingSet };
    cmdList->setComputeState(cs);
    const u32 mw = (data.width + markStep - 1) / markStep;
    const u32 mh = (data.height + markStep - 1) / markStep;
    cmdList->dispatch((mw + 7) / 8, (mh + 7) / 8, 1);
    cmdList->setBufferState(state.needed, nvrhi::ResourceStates::NonPixelShaderResource);
}

void ExecuteResid(fg::RenderContext* ctx, const FrameGraph& fg, const VSMResidData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    if (!cmdList || !nvDevice || !state.residPipeline)
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* refl = shaderLoader->GetCachedReflection("vsm_resid", ".cs");
    if (!refl)
        return;

    VsmResidParams& rp = state.residParams;
    rp = {};
    float demand = 0.0f;
    for (u32 L = 0; L + 1 < kVSMLevels; ++L)
        demand += float(state.levelPages[L]) / float(std::max(state.refreshInterval[L], 1u));
    const u32 floorBudget = u32(std::max(ps_r_vsm_refresh_budget, 0));
    state.refreshBudget = std::min(std::max(u32(ceilf(demand * 1.25f)) + 2u, floorBudget), kVSMRefreshBudgetMax);
    const float unbiased = demand * float(1u << (2u * state.lodBias)) / float(kVSMRefreshBudgetMax);
    u32 target = 0;
    while (target < kVSMLodBiasMax && unbiased > float(1u << (2u * target)))
        ++target;
    if (state.lodBiasHold > 0) {
        --state.lodBiasHold;
    } else if (target > state.lodBias) {
        state.lodBias = target;
        state.lodBiasHold = kVSMLodBiasHold;
    } else if (target < state.lodBias && unbiased * 2.0f <= float(1u << (2u * (state.lodBias - 1u)))) {
        --state.lodBias;
        state.lodBiasHold = kVSMLodBiasHold;
    }
    state.refreshStretch = std::max(unbiased / float(1u << (2u * state.lodBias)), 1.0f);
    for (u32 L = 0; L < kVSMLevels; ++L) {
        rp.pageBase[2 * L] = state.pageBase[L][0] + state.tileBias[L][0];
        rp.pageBase[2 * L + 1] = state.pageBase[L][1] + state.tileBias[L][1];
        const float stretched = float(state.refreshInterval[L]) * state.refreshStretch;
        rp.interval[L] = stretched >= float(kVSMRefreshIntervalMax) ? kVSMRefreshIntervalMax : u32(stretched);
        state.stretchedInterval[L] = rp.interval[L];
    }
    rp.frame = state.frame;
    rp.refreshBudget = state.refreshBudget;
    rp.forceDirty = ps_r_vsm_cache ? 0u : 1u;
    const int wrongBudget = state.primeFrames > 0 ? 0 : std::max(ps_r_vsm_dirty_budget, 0);
    if (state.primeFrames > 0)
        --state.primeFrames;
    rp.wrongBudget = u32(wrongBudget);
    rp.pivot.set(state.pivot.x, state.pivot.y, state.pivot.z, kVSMZNear);
    rp.sun.set(state.sunDir.x, state.sunDir.y, state.sunDir.z, kVSMZFar);
    for (u32 L = 0; L < kVSMLevels; ++L)
        rp.levelOrigin[L].set(state.params.level[L].x, state.params.level[L].y, state.params.level[L].z / float(kVSMPagesAxis), 0.0f);
    auto residCB = ResidParamsCB(cmdList, data.device, state);

    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.pageTable), nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.pageList), nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.physTile), nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotDirty), nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.candList, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotFrame), nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotPivot), nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotSun), nvrhi::ResourceStates::NonPixelShaderResource);

    BindingSetBuilder bsb(*refl, nvDevice, "VSM.Resid");
    bsb.ConstantBuffer("VsmResidParams", residCB)
       .BufferSRV("g_Needed", state.needed)
       .BufferSRV("g_GeometryCuts", fg.GetPhysicalBuffer(data.geometryCuts))
       .BufferSRV("g_SlotPivot", fg.GetPhysicalBuffer(data.cache.slotPivot))
       .BufferSRV("g_SlotSun", fg.GetPhysicalBuffer(data.cache.slotSun))
       .BufferUAV("g_GeometryDirty", fg.GetPhysicalBuffer(data.geometryDirty))
       .BufferUAV("g_PageTable", fg.GetPhysicalBuffer(data.cache.pageTable))
       .BufferUAV("g_PageList", fg.GetPhysicalBuffer(data.cache.pageList))
       .BufferSRV("g_PhysTile", fg.GetPhysicalBuffer(data.cache.physTile))
       .BufferUAV("g_SlotDirty", fg.GetPhysicalBuffer(data.cache.slotDirty))
       .BufferUAV("g_CandList", state.candList)
       .BufferUAV("g_Counters", state.drawClear)
       .BufferSRV("g_SlotFrame", fg.GetPhysicalBuffer(data.cache.slotFrame));
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.residLayout, nvDevice);
    if (!bindingSet)
        return;

    nvrhi::ComputeState cs;
    cs.pipeline = state.residPipeline;
    cs.bindings = { bindingSet };
    cmdList->setComputeState(cs);
    cmdList->dispatch((kVSMPageCount + 63) / 64, 1, 1);
}

void ExecuteBin(fg::RenderContext* ctx, const FrameGraph& fg, const VSMBinData& data)
{
    VSMState& state = *data.state;
    state.binRecorded = false;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    if (!cmdList || !nvDevice || !state.binPrepPipeline || !state.binCountPipeline
        || !state.binReservePipeline || !state.binPipeline || !state.argsPipeline)
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* prepRefl = shaderLoader->GetCachedReflection("vsm_bin_prep", ".cs");
    auto* countRefl = shaderLoader->GetCachedReflection("vsm_bin_count", ".cs");
    auto* reserveRefl = shaderLoader->GetCachedReflection("vsm_bin_reserve", ".cs");
    auto* binRefl = shaderLoader->GetCachedReflection("vsm_bin_cluster", ".cs");
    auto* argsRefl = shaderLoader->GetCachedReflection("vsm_draw_args", ".cs");
    if (!prepRefl || !countRefl || !reserveRefl || !binRefl || !argsRefl)
        return;

    cmdList->setBufferState(state.binStats, nvrhi::ResourceStates::UnorderedAccess);
    for (u32 i = 0; i < kVSMStreamCount; ++i)
        cmdList->setBufferState(state.pairs[i], nvrhi::ResourceStates::UnorderedAccess);

    VSMDrawConfig cfg = data.config;
    cfg.geometry = ResolveGeometryResources(fg, cfg.geometryResources);
    const bool haveEntries = cfg.geometry.clusterRefs && cfg.refCount > 0
        && cfg.geometry.shadowBvhNodes && cfg.geometry.shadowBvhIndices && cfg.bvhNodeCount > 0;
    {
        auto vsmCB = VsmParamsCB(cmdList, data.device, state);

        VsmBinParams bp = {};
        bp.includeAT = ps_r_vsm_at ? 1u : 0u;
        bp.capOpaque = state.pairCapacity[0];
        bp.capTerrain = state.pairCapacity[1];
        bp.capAT = state.pairCapacity[2];
        bp.nodeCount = data.config.bvhNodeCount;
        bp.errK = std::max(0.1f, ps_r_vsm_cluster_lod);
        bp.residencyStreaming = data.config.residencyStreaming ? 1u : 0u;
        auto binCB = cache.GetOrCreateVolatileCB("VSM", "BinParams", sizeof(VsmBinParams), data.device);
        cmdList->writeBuffer(binCB, &bp, sizeof(bp));

        VsmReserveParams rsp = {};
        for (u32 L = 0; L < kVSMLevels; ++L) {
            rsp.pageBase[2 * L] = state.pageBase[L][0] + state.tileBias[L][0];
            rsp.pageBase[2 * L + 1] = state.pageBase[L][1] + state.tileBias[L][1];
            rsp.interval[L] = state.stretchedInterval[L];
            rsp.levelOrigin[L].set(state.params.level[L].x, state.params.level[L].y,
                state.params.level[L].z / float(kVSMPagesAxis), 0.0f);
        }
        rsp.frame = state.frame;
        rsp.maxPages = kVSMDirtyListWords;
        rsp.capOpaque = state.pairCapacity[0];
        rsp.capTerrain = state.pairCapacity[1];
        rsp.capAT = state.pairCapacity[2];
        rsp.pivot.set(state.pivot.x, state.pivot.y, state.pivot.z, 0.0f);
        rsp.sun.set(state.sunDir.x, state.sunDir.y, state.sunDir.z, 0.0f);
        auto reserveCB = cache.GetOrCreateVolatileCB("VSM", "ReserveParams", sizeof(VsmReserveParams), data.device, 16);
        cmdList->writeBuffer(reserveCB, &rsp, sizeof(rsp));

        cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(state.binArgs, nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(state.candList, nvrhi::ResourceStates::UnorderedAccess);
        auto residCB = ResidParamsCB(cmdList, data.device, state);
        BindingSetBuilder pbs(*prepRefl, nvDevice, "VSM.BinPrep");
        pbs.ConstantBuffer("VsmResidParams", residCB)
           .BufferUAV("g_Counters", state.drawClear)
           .BufferUAV("g_BinArgs", state.binArgs)
           .BufferUAV("g_CandList", state.candList);
        auto prepSet = cache.GetOrCreateBindingSet(pbs.Build(), state.binPrepLayout, nvDevice);
        if (!prepSet)
            return;
        {
            nvrhi::ComputeState cs;
            cs.pipeline = state.binPrepPipeline;
            cs.bindings = { prepSet };
            cmdList->setComputeState(cs);
            cmdList->dispatch(1, 1, 1);
        }
        cmdList->setBufferState(state.binArgs, nvrhi::ResourceStates::IndirectArgument);

        if (haveEntries) {
            cmdList->setBufferState(state.candList, nvrhi::ResourceStates::NonPixelShaderResource);
            cmdList->setBufferState(state.pageCount, nvrhi::ResourceStates::UnorderedAccess);
            cmdList->setBufferState(cfg.geometry.shadowBvhNodes, nvrhi::ResourceStates::NonPixelShaderResource);
            cmdList->setBufferState(cfg.geometry.shadowBvhIndices, nvrhi::ResourceStates::NonPixelShaderResource);
            BindingSetBuilder cbs(*countRefl, nvDevice, "VSM.BinCount");
            cbs.ConstantBuffer("VsmParams", vsmCB)
               .ConstantBuffer("VsmBinParams", binCB)
               .BufferSRV("g_ClusterRefs", cfg.geometry.clusterRefs)
               .BufferSRV("g_ClusterMeta", cfg.geometry.clusterMeta)
               .BufferSRV("g_GeoInstances", cfg.geometry.instances)
               .BufferSRV("g_ClusterGroups", cfg.geometry.clusterGroups)
               .BufferSRV("g_ClusterGroupState", cfg.geometry.groupResidency)
               .BufferSRV("g_CandList", state.candList)
               .BufferSRV("g_BvhNodes", cfg.geometry.shadowBvhNodes)
               .BufferSRV("g_BvhIndex", cfg.geometry.shadowBvhIndices)
               .BufferUAV("g_PageCount", state.pageCount);
            auto countSet = cache.GetOrCreateBindingSet(cbs.Build(), state.binCountLayout, nvDevice);
            if (!countSet)
                return;
            nvrhi::ComputeState cs;
            cs.pipeline = state.binCountPipeline;
            cs.bindings = { countSet };
            cs.indirectParams = state.binArgs;
            cmdList->setComputeState(cs);
            cmdList->dispatchIndirect(0);
        } else {
            cmdList->setBufferState(state.pageCount, nvrhi::ResourceStates::CopyDest);
            cmdList->clearBufferUInt(state.pageCount, 0);
        }

        cmdList->setBufferState(state.pageCount, nvrhi::ResourceStates::NonPixelShaderResource);
        cmdList->setBufferState(state.candList, nvrhi::ResourceStates::NonPixelShaderResource);
        cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(state.dirtyList, nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(state.pairBase, nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.pageTable), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.physTile), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotFrame), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotPivot), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotSun), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotDirty), nvrhi::ResourceStates::UnorderedAccess);
        cmdList->setBufferState(state.emitArgs, nvrhi::ResourceStates::UnorderedAccess);
        BindingSetBuilder rbs(*reserveRefl, nvDevice, "VSM.BinReserve");
        rbs.ConstantBuffer("VsmReserveParams", reserveCB)
           .BufferSRV("g_PageCount", state.pageCount)
           .BufferSRV("g_CandList", state.candList)
           .BufferUAV("g_Counters", state.drawClear)
           .BufferUAV("g_DirtyList", state.dirtyList)
           .BufferUAV("g_PairBase", state.pairBase)
           .BufferUAV("g_PageTable", fg.GetPhysicalBuffer(data.cache.pageTable))
           .BufferUAV("g_PhysTile", fg.GetPhysicalBuffer(data.cache.physTile))
           .BufferUAV("g_SlotFrame", fg.GetPhysicalBuffer(data.cache.slotFrame))
           .BufferUAV("g_SlotPivot", fg.GetPhysicalBuffer(data.cache.slotPivot))
           .BufferUAV("g_SlotSun", fg.GetPhysicalBuffer(data.cache.slotSun))
           .BufferUAV("g_SlotDirty", fg.GetPhysicalBuffer(data.cache.slotDirty))
           .BufferUAV("g_GeometryDirty", fg.GetPhysicalBuffer(data.geometryDirty))
           .BufferUAV("g_Stats", state.binStats)
           .BufferUAV("g_EmitArgs", state.emitArgs);
        auto reserveSet = cache.GetOrCreateBindingSet(rbs.Build(), state.binReserveLayout, nvDevice);
        if (!reserveSet)
            return;
        {
            nvrhi::ComputeState cs;
            cs.pipeline = state.binReservePipeline;
            cs.bindings = { reserveSet };
            cmdList->setComputeState(cs);
            cmdList->dispatch(1, 1, 1);
        }

        if (haveEntries) {
            cmdList->setBufferState(state.emitArgs, nvrhi::ResourceStates::IndirectArgument);
            cmdList->setBufferState(state.dirtyList, nvrhi::ResourceStates::NonPixelShaderResource);
            cmdList->setBufferState(state.pairBase, nvrhi::ResourceStates::NonPixelShaderResource);
            cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.pageList), nvrhi::ResourceStates::NonPixelShaderResource);
            BindingSetBuilder bsb(*binRefl, nvDevice, "VSM.Bin");
            bsb.ConstantBuffer("VsmParams", vsmCB)
               .ConstantBuffer("VsmBinParams", binCB)
               .BufferSRV("g_ClusterRefs", cfg.geometry.clusterRefs)
               .BufferSRV("g_ClusterMeta", cfg.geometry.clusterMeta)
               .BufferSRV("g_GeoInstances", cfg.geometry.instances)
               .BufferSRV("g_ClusterGroups", cfg.geometry.clusterGroups)
               .BufferSRV("g_ClusterGroupState", cfg.geometry.groupResidency)
               .BufferSRV("g_DirtyList", state.dirtyList)
               .BufferSRV("g_PageList", fg.GetPhysicalBuffer(data.cache.pageList))
               .BufferSRV("g_PairBase", state.pairBase)
               .BufferSRV("g_BvhNodes", cfg.geometry.shadowBvhNodes)
               .BufferSRV("g_BvhIndex", cfg.geometry.shadowBvhIndices)
               .BufferUAV("g_Stats", state.binStats)
               .BufferUAV("g_PairsOpaque", state.pairs[0])
               .BufferUAV("g_PairsTerrain", state.pairs[1])
               .BufferUAV("g_PairsAT", state.pairs[2]);
            auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.binLayout, nvDevice);
            if (!bindingSet)
                return;
            if (bindingSet) {
                nvrhi::ComputeState cs;
                cs.pipeline = state.binPipeline;
                cs.bindings = { bindingSet };
                cs.indirectParams = state.emitArgs;
                cmdList->setComputeState(cs);
                cmdList->dispatchIndirect(0);
            }
        }
    }

    VsmArgsParams ap = {};
    ap.capOpaque = state.pairCapacity[0];
    ap.capTerrain = state.pairCapacity[1];
    ap.capAT = state.pairCapacity[2];
    auto argsCB = cache.GetOrCreateVolatileCB("VSM", "ArgsParams", sizeof(VsmArgsParams), data.device);
    cmdList->writeBuffer(argsCB, &ap, sizeof(ap));
    for (u32 i = 0; i < kVSMStreamCount; ++i)
        cmdList->setBufferState(state.pageArgs[i], nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.binStats, nvrhi::ResourceStates::NonPixelShaderResource);

    BindingSetBuilder abs(*argsRefl, nvDevice, "VSM.Args");
    abs.ConstantBuffer("VsmArgsParams", argsCB)
       .BufferSRV("g_Stats", state.binStats)
       .BufferUAV("g_ArgsOpaque", state.pageArgs[0])
       .BufferUAV("g_ArgsTerrain", state.pageArgs[1])
       .BufferUAV("g_ArgsAT", state.pageArgs[2]);
    auto argsSet = cache.GetOrCreateBindingSet(abs.Build(), state.argsLayout, nvDevice);
    if (!argsSet)
        return;
    if (argsSet) {
        nvrhi::ComputeState cs;
        cs.pipeline = state.argsPipeline;
        cs.bindings = { argsSet };
        cmdList->setComputeState(cs);
        cmdList->dispatch(1, 1, 1);
    }

    state.binRecorded = true;
    cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::IndirectArgument);
    cmdList->setBufferState(state.dirtyList, nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.pageTable), nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.pageList), nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotDirty), nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotPivot), nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(fg.GetPhysicalBuffer(data.cache.slotSun), nvrhi::ResourceStates::NonPixelShaderResource);
    for (u32 i = 0; i < kVSMStreamCount; ++i) {
        cmdList->setBufferState(state.pageArgs[i], nvrhi::ResourceStates::IndirectArgument);
        cmdList->setBufferState(state.pairs[i], nvrhi::ResourceStates::NonPixelShaderResource);
    }
}

bool DrawPages(fg::RenderContext* ctx, const FrameGraph& graph, const VSMAtlasData& data, nvrhi::IFramebuffer* framebuffer,
    const nvrhi::Viewport& viewport, const nvrhi::Rect& scissor)
{
    VSMState& state = *data.state;
    VSMDrawConfig cfg = data.config;
    cfg.geometry = ResolveGeometryResources(graph, cfg.geometryResources);
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    if (cfg.refCount == 0)
        return true;
    if (!cfg.geometry.clusterRefs || !cfg.geometry.clusterPayload || !cfg.geometry.clusterVertices || !cfg.geometry.clusterPages || !state.pagePipeline)
        return false;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* vsRefl = shaderLoader->GetCachedReflection("vsm_page_pull", ".vs");
    auto* psRefl = shaderLoader->GetCachedReflection("vsm_page", ".ps");
    auto* atRefl = shaderLoader->GetCachedReflection("vsm_page_at", ".ps");
    if (!vsRefl || !psRefl || !atRefl)
        return false;


    auto vsmCB = VsmParamsCB(cmdList, data.device, state);
    auto* backend = data.device->GetBackend();
    nvrhi::IBindingSet* bindlessTable = backend ? backend->GetBindlessDescriptorTable() : nullptr;
    bool complete = true;

    auto drawStream = [&](u32 stream, nvrhi::IGraphicsPipeline* pipeline, nvrhi::IBindingLayout* layout,
                          const ExtractedReflection& ps, nvrhi::IBuffer* instanceBuffer, bool withBindless, const char* label) {
        if (!pipeline || !layout || !instanceBuffer || (withBindless && !bindlessTable))
        {
            complete = false;
            return;
        }
        BindingSetBuilder bsb(*vsRefl, ps, nvDevice, label);
        bsb.ConstantBuffer("VsmParams", vsmCB);
        bsb.BufferSRV("g_ClusterRefs", cfg.geometry.clusterRefs);
        bsb.BufferSRV("g_ClusterMeta", cfg.geometry.clusterMeta);
        bsb.BufferSRV("g_GeoInstances", cfg.geometry.instances);
        bsb.BufferSRV("g_Pairs", state.pairs[stream]);
        bsb.BufferSRV("g_PageList", graph.GetPhysicalBuffer(data.cache.pageList));
        bsb.BufferSRV("g_ClusterPayload", cfg.geometry.clusterPayload);
        bsb.BufferSRV("g_ClusterVertices", cfg.geometry.clusterVertices);
        bsb.BufferSRV("g_ClusterPages", cfg.geometry.clusterPages);
        if (withBindless)
            bsb.BufferSRV("g_Materials", cfg.geometry.materials);
        auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), layout, nvDevice);
        if (!bindingSet)
        {
            complete = false;
            return;
        }
        nvrhi::GraphicsState gs;
        gs.pipeline = pipeline;
        gs.framebuffer = framebuffer;
        gs.bindings = { bindingSet };
        if (withBindless && bindlessTable)
            gs.addBindingSet(bindlessTable);
        gs.indirectParams = state.pageArgs[stream];
        gs.viewport.addViewport(viewport);
        gs.viewport.addScissorRect(scissor);
        cmdList->setGraphicsState(gs);
        cmdList->drawIndirect(0, 1);
    };

    drawStream(0, state.pagePipeline, state.pageLayout, *psRefl, cfg.geometry.instances, false, "VSM.PageOpaque");
    drawStream(1, state.pagePipeline, state.pageLayout, *psRefl, cfg.geometry.instances, false, "VSM.PageTerrain");
    drawStream(2, state.pageATPipeline, state.pageATLayout, *atRefl, cfg.geometry.instances, true, "VSM.PageAT");
    return complete;
}

void ExecuteAtlas(fg::RenderContext* ctx, const FrameGraph& fg, const VSMAtlasData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    nvrhi::ITexture* atlas = fg.GetPhysicalTexture(data.atlas);
    if (!cmdList || !nvDevice || !atlas || !state.clearPipeline || !state.binRecorded)
        return;

    if (state.atlasFirst) {
        cmdList->clearDepthStencilTexture(atlas, nvrhi::AllSubresources, true, 0.0f, false, 0);
        state.atlasFirst = false;
    }

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* vsRefl = shaderLoader->GetCachedReflection("vsm_clear", ".vs");
    auto* psRefl = shaderLoader->GetCachedReflection("vsm_clear", ".ps");
    if (!vsRefl || !psRefl)
        return;

    {
        VSMDrawConfig cfg = data.config;
    cfg.geometry = ResolveGeometryResources(fg, cfg.geometryResources);
        auto srv = [&](nvrhi::IBuffer* b) {
            if (b)
                cmdList->setBufferState(b, nvrhi::ResourceStates::ShaderResource);
        };
        srv(state.dirtyList);
        srv(fg.GetPhysicalBuffer(data.cache.pageList));
        srv(cfg.geometry.clusterRefs);
        srv(cfg.geometry.instances);
        srv(cfg.geometry.clusterPayload);
        srv(cfg.geometry.clusterVertices);
        srv(cfg.geometry.clusterPages);
        srv(cfg.geometry.materials);
        for (u32 i = 0; i < kVSMStreamCount; ++i) {
            srv(state.pairs[i]);
            cmdList->setBufferState(state.pageArgs[i], nvrhi::ResourceStates::IndirectArgument);
        }
        cmdList->setBufferState(state.drawClear, nvrhi::ResourceStates::IndirectArgument);
        cmdList->setTextureState(atlas, nvrhi::AllSubresources, nvrhi::ResourceStates::DepthWrite);
        cmdList->commitBarriers();
    }

    nvrhi::FramebufferDesc fbDesc;
    fbDesc.setDepthAttachment(atlas);
    auto framebuffer = cache.GetOrCreateFramebuffer(fbDesc, nvDevice);
    if (!framebuffer)
        return;

    BindingSetBuilder bsb(*vsRefl, *psRefl, nvDevice, "VSM.Clear");
    bsb.BufferSRV("g_DirtyList", state.dirtyList);
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.clearLayout, nvDevice);
    if (!bindingSet)
        return;

    const auto& rtDesc = atlas->getDesc();
    nvrhi::GraphicsState gs;
    gs.pipeline = state.clearPipeline;
    gs.framebuffer = framebuffer;
    gs.bindings = { bindingSet };
    gs.indirectParams = state.drawClear;
    gs.viewport.addViewport(nvrhi::Viewport(0.0f, float(rtDesc.width), 0.0f, float(rtDesc.height), 0.0f, 1.0f));
    gs.viewport.addScissorRect(nvrhi::Rect(rtDesc.width, rtDesc.height));
    cmdList->setGraphicsState(gs);
    cmdList->drawIndirect(0, 1);

    if (DrawPages(ctx, fg, data, framebuffer,
        nvrhi::Viewport(0.0f, float(rtDesc.width), 0.0f, float(rtDesc.height), 0.0f, 1.0f),
        nvrhi::Rect(rtDesc.width, rtDesc.height)))
    {
        RecordGeometryShadowDraw(cmdList, nvDevice, fg.GetPhysicalBuffer(data.dirtyList),
            fg.GetPhysicalBuffer(data.drawClear), fg.GetPhysicalBuffer(data.geometryDirty), kVSMStaticSlots,
            ShadowPublication::VSM, fg.GetPhysicalBuffer(data.cache.pageTable),
            fg.GetPhysicalBuffer(data.cache.pageList), state.publicationPipeline);
    }
}

bool EnsureDynPagePipelines(fg::RenderDevice* device, VSMState& state)
{
    if (state.dynPipelinesReady)
        return true;
    if (state.dynPipelinesFailed || !state.pagePS || !state.pageATPS)
        return false;
    nvrhi::IDevice* nvDevice = device->GetNVRHIDevice();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    if (!nvDevice || !shaderLoader)
        return false;
    auto& cache = GetPassResourceCache();
    if (!state.dynPageVS) {
        auto vsResult = shaderLoader->LoadVertexShader("vsm_page_pull_dyn", "main");
        if (vsResult.handle && vsResult.reflection)
            state.dynPageVS = vsResult.handle;
    }
    if (!state.dynSkinPageVS) {
        auto vsResult = shaderLoader->LoadVertexShader("vsm_page_pull_skinned", "main");
        if (vsResult.handle && vsResult.reflection)
            state.dynSkinPageVS = vsResult.handle;
    }
    if (!state.dynClearVS) {
        auto vsResult = shaderLoader->LoadVertexShader("vsm_clear_dyn", "main");
        if (vsResult.handle && vsResult.reflection)
            state.dynClearVS = vsResult.handle;
    }
    auto* dynVsRefl = shaderLoader->GetCachedReflection("vsm_page_pull_dyn", ".vs");
    auto* skinVsRefl = shaderLoader->GetCachedReflection("vsm_page_pull_skinned", ".vs");
    auto* psRefl = shaderLoader->GetCachedReflection("vsm_page", ".ps");
    auto* atRefl = shaderLoader->GetCachedReflection("vsm_page_at", ".ps");
    if (!state.dynPageVS || !state.dynSkinPageVS || !state.dynClearVS || !dynVsRefl || !skinVsRefl || !psRefl || !atRefl) {
        Msg("! [VSM] dynamic page shaders failed to load");
        state.dynPipelinesFailed = true;
        return false;
    }
    state.dynPageLayout = cache.GetOrCreateBindingLayoutFromReflection(*dynVsRefl, *psRefl, nvDevice);
    state.dynPageATLayout = cache.GetOrCreateBindingLayoutFromReflection(*dynVsRefl, *atRefl, nvDevice);
    state.dynSkinPageLayout = cache.GetOrCreateBindingLayoutFromReflection(*skinVsRefl, *atRefl, nvDevice);
    if (!state.dynPageLayout || !state.dynPageATLayout || !state.dynSkinPageLayout) {
        state.dynPipelinesFailed = true;
        return false;
    }
    auto* backend = device->GetBackend();
    nvrhi::IBindingLayout* bindlessLayout = backend ? backend->GetBindlessLayout() : nullptr;
    nvrhi::FramebufferInfoEx fbInfo;
    fbInfo.depthFormat = nvrhi::Format::D16;
    auto makeDesc = [&](nvrhi::IShader* vs, nvrhi::IShader* ps, nvrhi::IBindingLayout* layout, bool withBindless) {
        nvrhi::GraphicsPipelineDesc desc;
        desc.VS = vs;
        desc.PS = ps;
        desc.inputLayout = nullptr;
        if (withBindless && bindlessLayout)
            desc.bindingLayouts = { layout, bindlessLayout };
        else
            desc.bindingLayouts = { layout };
        desc.primType = nvrhi::PrimitiveType::TriangleList;
        desc.renderState.depthStencilState.depthTestEnable = true;
        desc.renderState.depthStencilState.depthWriteEnable = true;
        desc.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::GreaterOrEqual;
        desc.renderState.rasterState.frontCounterClockwise = false;
        desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
        desc.renderState.rasterState.depthBias = -int(roundf(state.rasterBias));
        desc.renderState.rasterState.slopeScaledDepthBias = -state.rasterSlope;
        desc.renderState.rasterState.depthBiasClamp = 0.0f;
        return desc;
    };
    string128 name;
    xr_sprintf(name, "VSMDynPage_b%.2f_s%.2f", state.rasterBias, state.rasterSlope);
    state.dynPagePipeline = cache.GetOrCreatePipeline(name, makeDesc(state.dynPageVS, state.pagePS, state.dynPageLayout, false), fbInfo, nvDevice);
    xr_sprintf(name, "VSMDynPageAT_b%.2f_s%.2f", state.rasterBias, state.rasterSlope);
    state.dynPageATPipeline = cache.GetOrCreatePipeline(name, makeDesc(state.dynPageVS, state.pageATPS, state.dynPageATLayout, true), fbInfo, nvDevice);
    xr_sprintf(name, "VSMDynSkinPage_b%.2f_s%.2f", state.rasterBias, state.rasterSlope);
    state.dynSkinPagePipeline = cache.GetOrCreatePipeline(name, makeDesc(state.dynSkinPageVS, state.pageATPS, state.dynSkinPageLayout, true), fbInfo, nvDevice);
    {
        nvrhi::GraphicsPipelineDesc clearDesc;
        clearDesc.VS = state.dynClearVS;
        clearDesc.PS = state.clearPipeline ? state.clearPipeline->getDesc().PS : nullptr;
        clearDesc.inputLayout = nullptr;
        clearDesc.bindingLayouts = {};
        clearDesc.primType = nvrhi::PrimitiveType::TriangleList;
        clearDesc.renderState.depthStencilState.depthTestEnable = true;
        clearDesc.renderState.depthStencilState.depthWriteEnable = true;
        clearDesc.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::Always;
        clearDesc.renderState.rasterState.frontCounterClockwise = false;
        clearDesc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
        state.dynClearPipeline = cache.GetOrCreatePipeline("VSMDynClear", clearDesc, fbInfo, nvDevice);
    }
    if (!state.dynPagePipeline || !state.dynPageATPipeline || !state.dynSkinPagePipeline || !state.dynClearPipeline) {
        Msg("! [VSM] dynamic page pipelines failed");
        state.dynPipelinesFailed = true;
        return false;
    }
    state.dynPipelinesReady = true;
    Msg("* [VSM] dynamic page pipelines initialized");
    return true;
}

void ExecuteDynAlloc(fg::RenderContext* ctx, const FrameGraph& fg, const VSMDynAllocData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    if (!cmdList || !nvDevice || !state.allocPipeline)
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* refl = shaderLoader->GetCachedReflection("vsm_alloc", ".cs");
    auto* touchRefl = shaderLoader->GetCachedReflection("vsm_dyn_touch", ".cs");
    if (!refl || !touchRefl || !state.touchPipeline || !data.config.gpuCulling)
        return;

    cmdList->setBufferState(state.dynPageTable, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.dynAllocInfo, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.dynPageList, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.needed, nvrhi::ResourceStates::NonPixelShaderResource);

    auto vsmCB = VsmParamsCB(cmdList, data.device, state);
    GPUCullingManager& gpuCulling = *data.config.gpuCulling;
    VSMDynConfig cfg = data.config;
    cfg.geometry = ResolveGeometryResources(fg, cfg.geometryResources);
    auto touch = [&](nvrhi::IBuffer* entries, u32 entryBase, u32 entryCount, bool skinnedSource, const char* label) {
        if (!entries || entryCount == 0)
            return;
        VsmDynBinParams tp = {};
        tp.entryBase = entryBase;
        tp.entryCount = entryCount;
        tp.includeAT = ps_r_vsm_at ? 1u : 0u;
        tp.useSkinned = skinnedSource ? 1u : 0u;
        auto touchCB = cache.GetOrCreateVolatileCB("VSM", "DynTouchParams", sizeof(VsmDynBinParams), data.device, 64);
        cmdList->writeBuffer(touchCB, &tp, sizeof(tp));
        cmdList->setBufferState(entries, nvrhi::ResourceStates::NonPixelShaderResource);
        BindingSetBuilder tbs(*touchRefl, nvDevice, label);
        tbs.ConstantBuffer("VsmParams", vsmCB)
           .ConstantBuffer("VsmDynBinParams", touchCB)
           .BufferSRV("g_SkinnedEntries", skinnedSource ? entries : cfg.geometry.clusterMeta)
           .BufferSRV("g_ClusterRefs", cfg.geometry.clusterRefs)
           .BufferSRV("g_ClusterMeta", cfg.geometry.clusterMeta)
           .BufferSRV("g_GeoInstances", cfg.geometry.instances)
           .BufferSRV("g_ClusterGroups", cfg.geometry.clusterGroups)
           .BufferSRV("g_ClusterGroupState", cfg.geometry.groupResidency)
           .BufferUAV("g_DynPageTable", state.dynPageTable);
        auto set = cache.GetOrCreateBindingSet(tbs.Build(), state.touchLayout, nvDevice);
        if (!set)
            return;
        nvrhi::ComputeState cs;
        cs.pipeline = state.touchPipeline;
        cs.bindings = { set };
        cmdList->setComputeState(cs);
        cmdList->dispatch((entryCount + 63) / 64, 1, 1);
    };
    touch(cfg.geometry.clusterRefs, gpuCulling.GetClusterRefCount(), gpuCulling.GetDynamicClusterRefCount(), false, "VSM.DynTouch");
    touch(cfg.geometry.skinnedEntries, 0u, gpuCulling.GetSkinnedEntryCount(), true, "VSM.DynTouchSkinned");

    BindingSetBuilder bsb(*refl, nvDevice, "VSM.DynAlloc");
    bsb.BufferSRV("g_Needed", state.needed)
       .BufferUAV("g_DynPageTable", state.dynPageTable)
       .BufferUAV("g_DynPageList", state.dynPageList)
       .BufferUAV("g_DynAllocInfo", state.dynAllocInfo);
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.allocLayout, nvDevice);
    if (!bindingSet)
        return;

    nvrhi::ComputeState cs;
    cs.pipeline = state.allocPipeline;
    cs.bindings = { bindingSet };
    cmdList->setComputeState(cs);
    cmdList->dispatch((kVSMPageCount + 63) / 64, 1, 1);

    cmdList->setBufferState(state.dynPageTable, nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(state.dynPageList, nvrhi::ResourceStates::NonPixelShaderResource);
}

void ExecuteDynBin(fg::RenderContext* ctx, const FrameGraph& fg, const VSMDynBinData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    if (!cmdList || !nvDevice || !state.dynBinPipeline || !state.dynArgsPipeline || !data.config.gpuCulling)
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* binRefl = shaderLoader->GetCachedReflection("vsm_bin_dyn", ".cs");
    auto* argsRefl = shaderLoader->GetCachedReflection("vsm_dyn_draw_args", ".cs");
    if (!binRefl || !argsRefl)
        return;

    cmdList->setBufferState(state.dynStats, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.dynPageTable, nvrhi::ResourceStates::NonPixelShaderResource);
    for (u32 i = 0; i < kVSMDynStreamCount; ++i)
        cmdList->setBufferState(state.dynPairs[i], nvrhi::ResourceStates::UnorderedAccess);

    auto vsmCB = VsmParamsCB(cmdList, data.device, state);
    GPUCullingManager& gpuCulling = *data.config.gpuCulling;
    VSMDynConfig cfg = data.config;
    cfg.geometry = ResolveGeometryResources(fg, cfg.geometryResources);
    auto dispatchSource = [&](nvrhi::IBuffer* entries, u32 entryBase, u32 entryCount, u32 statsBase, bool skinnedSource,
                              nvrhi::IBuffer* pairsOpaque, nvrhi::IBuffer* pairsAT, u32 capOpaque, u32 capAT, const char* label) {
        if (!entries || entryCount == 0)
            return;
        VsmDynBinParams bp = {};
        bp.entryBase = entryBase;
        bp.entryCount = entryCount;
        bp.includeAT = ps_r_vsm_at ? 1u : 0u;
        bp.capOpaque = capOpaque;
        bp.capAT = capAT;
        bp.statsBase = statsBase;
        bp.useSkinned = skinnedSource ? 1u : 0u;
        auto binCB = cache.GetOrCreateVolatileCB("VSM", "DynBinParams", sizeof(VsmDynBinParams), data.device, 64);
        cmdList->writeBuffer(binCB, &bp, sizeof(bp));
        cmdList->setBufferState(entries, nvrhi::ResourceStates::NonPixelShaderResource);

        BindingSetBuilder bsb(*binRefl, nvDevice, label);
        bsb.ConstantBuffer("VsmParams", vsmCB)
           .ConstantBuffer("VsmDynBinParams", binCB)
           .BufferSRV("g_SkinnedEntries", skinnedSource ? entries : cfg.geometry.clusterMeta)
           .BufferSRV("g_ClusterRefs", cfg.geometry.clusterRefs)
           .BufferSRV("g_ClusterMeta", cfg.geometry.clusterMeta)
           .BufferSRV("g_GeoInstances", cfg.geometry.instances)
           .BufferSRV("g_ClusterGroups", cfg.geometry.clusterGroups)
           .BufferSRV("g_ClusterGroupState", cfg.geometry.groupResidency)
           .BufferSRV("g_DynPageTable", state.dynPageTable)
           .BufferUAV("g_Stats", state.dynStats)
           .BufferUAV("g_PairsOpaque", pairsOpaque)
           .BufferUAV("g_PairsAT", pairsAT);
        auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.dynBinLayout, nvDevice);
        if (!bindingSet)
            return;
        nvrhi::ComputeState cs;
        cs.pipeline = state.dynBinPipeline;
        cs.bindings = { bindingSet };
        cmdList->setComputeState(cs);
        cmdList->dispatch((entryCount + 63) / 64, 1, 1);
    };
    dispatchSource(cfg.geometry.clusterRefs, gpuCulling.GetClusterRefCount(), gpuCulling.GetDynamicClusterRefCount(), 0u, false,
        state.dynPairs[0], state.dynPairs[1], kVSMDynPairCapOpaque, kVSMDynPairCapAT, "VSM.DynBin");
    dispatchSource(cfg.geometry.skinnedEntries, 0u, gpuCulling.GetSkinnedEntryCount(), 8u, true,
        state.dynPairs[2], state.dynPairs[1], kVSMDynPairCapSkinned, 0u, "VSM.DynBinSkinned");

    VsmDynArgsParams ap = {};
    ap.capOpaque = kVSMDynPairCapOpaque;
    ap.capAT = kVSMDynPairCapAT;
    ap.capSkinned = kVSMDynPairCapSkinned;
    auto argsCB = cache.GetOrCreateVolatileCB("VSM", "DynArgsParams", sizeof(VsmDynArgsParams), data.device);
    cmdList->writeBuffer(argsCB, &ap, sizeof(ap));
    for (u32 i = 0; i < kVSMDynStreamCount; ++i)
        cmdList->setBufferState(state.dynArgs[i], nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.dynClearArgs, nvrhi::ResourceStates::UnorderedAccess);
    cmdList->setBufferState(state.dynStats, nvrhi::ResourceStates::NonPixelShaderResource);
    cmdList->setBufferState(state.dynAllocInfo, nvrhi::ResourceStates::NonPixelShaderResource);

    BindingSetBuilder abs(*argsRefl, nvDevice, "VSM.DynArgs");
    abs.ConstantBuffer("VsmDynArgsParams", argsCB)
       .BufferSRV("g_Stats", state.dynStats)
       .BufferSRV("g_DynAllocInfo", state.dynAllocInfo)
       .BufferUAV("g_ArgsOpaque", state.dynArgs[0])
       .BufferUAV("g_ArgsAT", state.dynArgs[1])
       .BufferUAV("g_ArgsSkinned", state.dynArgs[2])
       .BufferUAV("g_ArgsClear", state.dynClearArgs);
    auto argsSet = cache.GetOrCreateBindingSet(abs.Build(), state.dynArgsLayout, nvDevice);
    if (argsSet) {
        nvrhi::ComputeState cs;
        cs.pipeline = state.dynArgsPipeline;
        cs.bindings = { argsSet };
        cmdList->setComputeState(cs);
        cmdList->dispatch(1, 1, 1);
    }

    for (u32 i = 0; i < kVSMDynStreamCount; ++i) {
        cmdList->setBufferState(state.dynArgs[i], nvrhi::ResourceStates::IndirectArgument);
        cmdList->setBufferState(state.dynPairs[i], nvrhi::ResourceStates::NonPixelShaderResource);
    }
    cmdList->setBufferState(state.dynClearArgs, nvrhi::ResourceStates::IndirectArgument);
}

void ExecuteDynAtlas(fg::RenderContext* ctx, const FrameGraph& fg, const VSMDynAtlasData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    nvrhi::ITexture* atlas = fg.GetPhysicalTexture(data.dynAtlas);
    if (!cmdList || !nvDevice || !atlas)
        return;
    state.dynRendered = false;

    if (state.dynAtlasFirst) {
        cmdList->clearDepthStencilTexture(atlas, nvrhi::AllSubresources, true, 0.0f, false, 0);
        state.dynAtlasFirst = false;
    }

    VSMDynConfig cfg = data.config;
    cfg.geometry = ResolveGeometryResources(fg, cfg.geometryResources);
    if (!cfg.gpuCulling)
        return;
    if (!EnsureDynPagePipelines(data.device, state))
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* dynVsRefl = shaderLoader->GetCachedReflection("vsm_page_pull_dyn", ".vs");
    auto* skinVsRefl = shaderLoader->GetCachedReflection("vsm_page_pull_skinned", ".vs");
    auto* psRefl = shaderLoader->GetCachedReflection("vsm_page", ".ps");
    auto* atRefl = shaderLoader->GetCachedReflection("vsm_page_at", ".ps");
    if (!dynVsRefl || !skinVsRefl || !psRefl || !atRefl)
        return;

    auto vsmCB = VsmParamsCB(cmdList, data.device, state);
    auto* backend = data.device->GetBackend();
    nvrhi::IBindingSet* bindlessTable = backend ? backend->GetBindlessDescriptorTable() : nullptr;


    {
        GPUCullingManager& gc = *cfg.gpuCulling;
        auto srv = [&](nvrhi::IBuffer* b) {
            if (b)
                cmdList->setBufferState(b, nvrhi::ResourceStates::ShaderResource);
        };
        srv(state.dynPageList);
        srv(cfg.geometry.clusterRefs);
        srv(cfg.geometry.instances);
        srv(cfg.geometry.clusterPayload);
        srv(cfg.geometry.clusterVertices);
        srv(cfg.geometry.clusterPages);
        srv(cfg.geometry.materials);
        srv(cfg.geometry.skinnedEntries);
        srv(cfg.geometry.deformedVertices);
        srv(cfg.geometry.skinnedIndices);
        for (u32 i = 0; i < kVSMDynStreamCount; ++i) {
            srv(state.dynPairs[i]);
            cmdList->setBufferState(state.dynArgs[i], nvrhi::ResourceStates::IndirectArgument);
        }
        cmdList->setBufferState(state.dynClearArgs, nvrhi::ResourceStates::IndirectArgument);
        cmdList->setTextureState(atlas, nvrhi::AllSubresources, nvrhi::ResourceStates::DepthWrite);
        cmdList->commitBarriers();
    }

    nvrhi::FramebufferDesc fbDesc;
    fbDesc.setDepthAttachment(atlas);
    auto framebuffer = cache.GetOrCreateFramebuffer(fbDesc, nvDevice);
    if (!framebuffer)
        return;
    const auto& rtDesc = atlas->getDesc();
    const nvrhi::Viewport viewport(0.0f, float(rtDesc.width), 0.0f, float(rtDesc.height), 0.0f, 1.0f);
    const nvrhi::Rect scissor(rtDesc.width, rtDesc.height);

    auto draw = [&](nvrhi::IGraphicsPipeline* pipeline, nvrhi::IBindingSet* bindingSet, nvrhi::IBuffer* args, bool withBindless) {
        nvrhi::GraphicsState gs;
        gs.pipeline = pipeline;
        gs.framebuffer = framebuffer;
        gs.bindings = { bindingSet };
        if (withBindless && bindlessTable)
            gs.addBindingSet(bindlessTable);
        gs.indirectParams = args;
        gs.viewport.addViewport(viewport);
        gs.viewport.addScissorRect(scissor);
        cmdList->setGraphicsState(gs);
        cmdList->drawIndirect(0, 1);
        state.dynRendered = true;
    };
    {
        nvrhi::GraphicsState gs;
        gs.pipeline = state.dynClearPipeline;
        gs.framebuffer = framebuffer;
        gs.indirectParams = state.dynClearArgs;
        gs.viewport.addViewport(viewport);
        gs.viewport.addScissorRect(scissor);
        cmdList->setGraphicsState(gs);
        cmdList->drawIndirect(0, 1);
    }

    GPUCullingManager& gpuCulling = *cfg.gpuCulling;
    if (gpuCulling.GetDynamicClusterRefCount() > 0 && cfg.geometry.clusterRefs && cfg.geometry.instances && cfg.geometry.clusterPayload && cfg.geometry.clusterVertices && cfg.geometry.clusterPages) {
        BindingSetBuilder bsb(*dynVsRefl, *psRefl, nvDevice, "VSM.DynPage");
        bsb.ConstantBuffer("VsmParams", vsmCB)
           .BufferSRV("g_ClusterRefs", cfg.geometry.clusterRefs)
           .BufferSRV("g_ClusterMeta", cfg.geometry.clusterMeta)
           .BufferSRV("g_GeoInstances", cfg.geometry.instances)
           .BufferSRV("g_Pairs", state.dynPairs[0])
           .BufferSRV("g_PageList", state.dynPageList)
           .BufferSRV("g_ClusterPayload", cfg.geometry.clusterPayload)
           .BufferSRV("g_ClusterVertices", cfg.geometry.clusterVertices)
           .BufferSRV("g_ClusterPages", cfg.geometry.clusterPages);
        if (auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.dynPageLayout, nvDevice))
            draw(state.dynPagePipeline, bindingSet, state.dynArgs[0], false);

        BindingSetBuilder atBsb(*dynVsRefl, *atRefl, nvDevice, "VSM.DynPageAT");
        atBsb.ConstantBuffer("VsmParams", vsmCB)
             .BufferSRV("g_ClusterRefs", cfg.geometry.clusterRefs)
             .BufferSRV("g_ClusterMeta", cfg.geometry.clusterMeta)
             .BufferSRV("g_GeoInstances", cfg.geometry.instances)
             .BufferSRV("g_Pairs", state.dynPairs[1])
             .BufferSRV("g_PageList", state.dynPageList)
             .BufferSRV("g_ClusterPayload", cfg.geometry.clusterPayload)
             .BufferSRV("g_ClusterVertices", cfg.geometry.clusterVertices)
             .BufferSRV("g_ClusterPages", cfg.geometry.clusterPages)
             .BufferSRV("g_Materials", cfg.geometry.materials);
        if (auto bindingSet = cache.GetOrCreateBindingSet(atBsb.Build(), state.dynPageATLayout, nvDevice))
            draw(state.dynPageATPipeline, bindingSet, state.dynArgs[1], true);
    }

    nvrhi::IBuffer* skinnedEntries = cfg.geometry.skinnedEntries;
    nvrhi::IBuffer* preVB = cfg.geometry.deformedVertices;
    nvrhi::IBuffer* skinnedIB = cfg.geometry.skinnedIndices;
    if (gpuCulling.GetSkinnedEntryCount() > 0 && skinnedEntries && preVB && skinnedIB) {
        BindingSetBuilder bsb(*skinVsRefl, *atRefl, nvDevice, "VSM.DynSkinPage");
        bsb.ConstantBuffer("VsmParams", vsmCB)
           .BufferSRV("g_Pairs", state.dynPairs[2])
           .BufferSRV("g_Entries", skinnedEntries)
           .BufferSRV("g_PageList", state.dynPageList)
           .BufferSRV("g_SkinnedVB", preVB)
           .BufferSRV("g_SkinnedIB", skinnedIB)
           .BufferSRV("g_Materials", cfg.geometry.materials);
        if (auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.dynSkinPageLayout, nvDevice))
            draw(state.dynSkinPagePipeline, bindingSet, state.dynArgs[2], true);
    }
}

bool EnsureHudPipeline(fg::RenderDevice* device, VSMState& state)
{
    if (state.hudPipeline)
        return true;
    if (state.hudPipelineFailed || !state.pageATPS)
        return false;
    nvrhi::IDevice* nvDevice = device->GetNVRHIDevice();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto& cache = GetPassResourceCache();
    if (!state.hudVS) {
        auto vsResult = shaderLoader->LoadVertexShader("vsm_hud_depth", "main");
        if (vsResult.handle && vsResult.reflection)
            state.hudVS = vsResult.handle;
    }
    auto* vsRefl = shaderLoader->GetCachedReflection("vsm_hud_depth", ".vs");
    auto* atRefl = shaderLoader->GetCachedReflection("vsm_page_at", ".ps");
    if (!state.hudVS || !vsRefl || !atRefl) {
        Msg("! [VSM] hud depth shader failed to load");
        state.hudPipelineFailed = true;
        return false;
    }
    state.hudLayout = cache.GetOrCreateBindingLayoutFromReflection(*vsRefl, *atRefl, nvDevice);
    if (!state.hudLayout) {
        state.hudPipelineFailed = true;
        return false;
    }
    auto* backend = device->GetBackend();
    nvrhi::IBindingLayout* bindlessLayout = backend ? backend->GetBindlessLayout() : nullptr;
    nvrhi::FramebufferInfoEx fbInfo;
    fbInfo.depthFormat = nvrhi::Format::D16;
    nvrhi::GraphicsPipelineDesc desc;
    desc.VS = state.hudVS;
    desc.PS = state.pageATPS;
    desc.inputLayout = nullptr;
    if (bindlessLayout)
        desc.bindingLayouts = { state.hudLayout, bindlessLayout };
    else
        desc.bindingLayouts = { state.hudLayout };
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.renderState.depthStencilState.depthTestEnable = true;
    desc.renderState.depthStencilState.depthWriteEnable = true;
    desc.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::GreaterOrEqual;
    desc.renderState.rasterState.frontCounterClockwise = false;
    desc.renderState.rasterState.cullMode = nvrhi::RasterCullMode::None;
    desc.renderState.rasterState.depthBias = -int(roundf(state.rasterBias));
    desc.renderState.rasterState.slopeScaledDepthBias = -state.rasterSlope;
    desc.renderState.rasterState.depthBiasClamp = 0.0f;
    string128 name;
    xr_sprintf(name, "VSMHud_b%.2f_s%.2f", state.rasterBias, state.rasterSlope);
    state.hudPipeline = cache.GetOrCreatePipeline(name, desc, fbInfo, nvDevice);
    if (!state.hudPipeline) {
        Msg("! [VSM] hud pipeline failed");
        state.hudPipelineFailed = true;
        return false;
    }
    return true;
}

void ExecuteHud(fg::RenderContext* ctx, const FrameGraph& fg, const VSMHudData& data)
{
    VSMState& state = *data.state;
    state.hudRendered = false;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    nvrhi::ITexture* hudMap = fg.GetPhysicalTexture(data.hudMap);
    if (!cmdList || !nvDevice || !hudMap || !data.config.gpuCulling || !ps_r_vsm_hud)
        return;
    VSMDynConfig cfg = data.config;
    cfg.geometry = ResolveGeometryResources(fg, cfg.geometryResources);
    GPUCullingManager& gc = *data.config.gpuCulling;
    const u32 count = gc.GetSkinnedHudEntryCount();
    nvrhi::IBuffer* hudEntries = cfg.geometry.skinnedHudEntries;
    nvrhi::IBuffer* entries = cfg.geometry.skinnedEntries;
    nvrhi::IBuffer* preVB = cfg.geometry.deformedVertices;
    nvrhi::IBuffer* ib = cfg.geometry.skinnedIndices;
    if (count == 0 || !hudEntries || !entries || !preVB || !ib)
        return;
    if (!EnsureHudPipeline(data.device, state))
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* vsRefl = shaderLoader->GetCachedReflection("vsm_hud_depth", ".vs");
    auto* atRefl = shaderLoader->GetCachedReflection("vsm_page_at", ".ps");
    if (!vsRefl || !atRefl)
        return;

    const Fvector4 fit = HudShadowSphere(gc.GetSkinnedHudBounds());
    const float r = fit.w;
    Fvector center;
    center.set(fit.x, fit.y, fit.z);
    const Fvector sunDir = state.sunDir;
    Fvector eye;
    eye.mad(center, sunDir, -(r + kHudBoundsMargin));
    const float depthRange = 2.0f * (r + kHudBoundsMargin);
    Fmatrix view = VSMSunView(sunDir, eye);
    Fmatrix proj;
    proj.build_projection_ortho(2.0f * r, 2.0f * r, 0.0f, depthRange);
    state.hudViewProj.mul(proj, view);
    state.hudTexelWorld = 2.0f * r / float(kVSMHudMapSize);
    state.hudDepthRange = depthRange;

    VsmHudParams hp = {};
    hp.viewProj = state.hudViewProj;
    auto hudCB = cache.GetOrCreateVolatileCB("VSM", "HudParams", sizeof(VsmHudParams), data.device);
    cmdList->writeBuffer(hudCB, &hp, sizeof(hp));


    cmdList->setBufferState(hudEntries, nvrhi::ResourceStates::ShaderResource);
    cmdList->setBufferState(entries, nvrhi::ResourceStates::ShaderResource);
    cmdList->setBufferState(preVB, nvrhi::ResourceStates::ShaderResource);
    cmdList->setBufferState(ib, nvrhi::ResourceStates::ShaderResource);
    cmdList->setBufferState(cfg.geometry.materials, nvrhi::ResourceStates::ShaderResource);
    cmdList->setTextureState(hudMap, nvrhi::AllSubresources, nvrhi::ResourceStates::DepthWrite);
    cmdList->commitBarriers();
    cmdList->clearDepthStencilTexture(hudMap, nvrhi::AllSubresources, true, 0.0f, false, 0);

    nvrhi::FramebufferDesc fbDesc;
    fbDesc.setDepthAttachment(hudMap);
    auto framebuffer = cache.GetOrCreateFramebuffer(fbDesc, nvDevice);
    if (!framebuffer)
        return;

    BindingSetBuilder bsb(*vsRefl, *atRefl, nvDevice, "VSM.Hud");
    bsb.ConstantBuffer("VsmHudParams", hudCB)
       .BufferSRV("g_HudEntries", hudEntries)
       .BufferSRV("g_Entries", entries)
       .BufferSRV("g_SkinnedVB", preVB)
       .BufferSRV("g_SkinnedIB", ib)
       .BufferSRV("g_Materials", cfg.geometry.materials);
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.hudLayout, nvDevice);
    if (!bindingSet)
        return;

    auto* backend = data.device->GetBackend();
    nvrhi::IBindingSet* bindlessTable = backend ? backend->GetBindlessDescriptorTable() : nullptr;
    nvrhi::GraphicsState gs;
    gs.pipeline = state.hudPipeline;
    gs.framebuffer = framebuffer;
    gs.bindings = { bindingSet };
    if (bindlessTable)
        gs.addBindingSet(bindlessTable);
    gs.viewport.addViewport(nvrhi::Viewport(0.0f, float(kVSMHudMapSize), 0.0f, float(kVSMHudMapSize), 0.0f, 1.0f));
    gs.viewport.addScissorRect(nvrhi::Rect(kVSMHudMapSize, kVSMHudMapSize));
    cmdList->setGraphicsState(gs);
    cmdList->draw(nvrhi::DrawArguments().setVertexCount(GPUCullingManager::SKINNED_ENTRY_INDICES).setInstanceCount(count));
    state.hudRendered = true;
}

void ExecuteResolve(fg::RenderContext* ctx, const FrameGraph& fg, const VSMResolveData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    nvrhi::ITexture* depth = fg.GetPhysicalTexture(data.depth);
    nvrhi::ITexture* material = fg.GetPhysicalTexture(data.material);
    nvrhi::ITexture* normal = fg.GetPhysicalTexture(data.normal);
    nvrhi::ITexture* atlas = fg.GetPhysicalTexture(data.atlas);
    nvrhi::ITexture* mask = fg.GetPhysicalTexture(data.mask);
    if (!cmdList || !nvDevice || !depth || !material || !normal || !atlas || !mask || !state.resolvePipeline)
        return;
    nvrhi::ITexture* atlasDyn = data.dynAtlas.is_valid() ? fg.GetPhysicalTexture(data.dynAtlas) : nullptr;
    if (!atlasDyn)
        atlasDyn = state.dynAtlas;
    if (!atlasDyn)
        return;

    ScheduleReadback(cmdList, fg, data);

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* refl = shaderLoader->GetCachedReflection("vsm_resolve", ".cs");
    if (!refl)
        return;

    auto vsmCB = VsmParamsCB(cmdList, data.device, state);

    nvrhi::ITexture* hudTex = data.hudMap.is_valid() ? fg.GetPhysicalTexture(data.hudMap) : nullptr;
    const bool hudOn = hudTex && state.hudRendered && ps_r_vsm_hud;
    if (!hudTex)
        hudTex = cache.GetDummyShadowMap2D(nvDevice);

    const u32 prev = (state.maskSlot + 1) % 2;
    const bool histOK = ps_r_vsm_temporal && state.resolveCount >= 1;
    VsmResolveParams rp = {};
    rp.invViewProj = state.curViewProjValid ? state.curInvViewProj : Device.mInvFullTransform;
    rp.hudViewProj = state.hudViewProj;
    rp.hudParams.set(hudOn ? 1.0f / float(kVSMHudMapSize) : 0.0f, ps_r_vsm_hud_bias, state.hudTexelWorld, 1.0f / std::max(state.hudDepthRange, 1e-3f));
    rp.prevViewProj = state.prevViewProj;
    if (histOK)
        rp.prevHudRasterViewProj = state.prevHudRasterViewProj;
    const bool dynOn = state.dynActive && state.dynRendered;
    rp.prevCamPos.set(state.prevCamPos.x, state.prevCamPos.y, state.prevCamPos.z, dynOn ? float(std::max(ps_r_vsm_debug_dyn, 0)) : 0.0f);
    rp.curCamPos.set(Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, ps_r_vsm_ta_blend_dyn);
    rp.screen.set(float(data.width), float(data.height), 1.0f / float(data.width), 1.0f / float(data.height));
    const float jitterFloor = (state.jitterDeltaPx > 1e-4f) ? (state.jitterDeltaPx + 0.25f) : 0.0f;
    rp.params.set(histOK ? ps_r_vsm_ta_blend : 0.0f, kVSMRejectTol, histOK ? 1.0f : 0.0f, jitterFloor);
    const bool softOn = ps_r_vsm_soft >= 1;
    rp.params2.set(softOn ? ps_r_vsm_soft_clamp : ps_r_vsm_ta_clamp, ps_r_vsm_ta_motion, ps_r_vsm_ta_motion_floor, ps_r_vsm_bias_min);
    rp.params3.set(softOn ? float(ps_r_vsm_soft) : 0.0f, float(ps_r_vsm_soft_search), tanf(deg2rad(ps_r_vsm_soft_angle)), ps_r_vsm_soft_range);
    const float diagSel = (dynOn && ps_r_vsm_debug_dyn > 0) ? 2.0f : (ps_r_vsm_debug == 4 ? 1.0f : 0.0f);
    rp.params4.set(float(state.resolveCount & 63u), histOK ? ps_r_vsm_ta_carry : 0.0f, diagSel, dynOn ? 1.0f : 0.0f);
    auto resolveCB = cache.GetOrCreateVolatileCB("VSM", "ResolveParams", sizeof(VsmResolveParams), data.device);
    cmdList->writeBuffer(resolveCB, &rp, sizeof(rp));

    cmdList->setBufferState(state.dynPageTable, nvrhi::ResourceStates::NonPixelShaderResource);
    auto* staticGlobals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), data.device);
    BindingSetBuilder bsb(*refl, nvDevice, "VSM.Resolve");
    bsb.ConstantBuffer("static_globals", staticGlobals)
       .ConstantBuffer("VsmParams", vsmCB)
       .ConstantBuffer("VsmResolveParams", resolveCB)
       .Texture("g_Depth", depth)
       .Texture("g_Material", material)
       .Texture("g_Normal", normal)
       .Texture("g_Atlas", atlas)
       .BufferSRV("g_PageTable", fg.GetPhysicalBuffer(data.cache.pageTable))
       .Texture("g_History", state.mask[prev])
       .Texture("g_AtlasDyn", atlasDyn)
       .BufferSRV("g_DynPageTable", state.dynPageTable)
       .BufferSRV("g_SlotPivot", fg.GetPhysicalBuffer(data.cache.slotPivot))
       .BufferSRV("g_SlotSun", fg.GetPhysicalBuffer(data.cache.slotSun))
       .Texture("g_HudMap", hudTex)
       .TextureUAV("g_Mask", mask);
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.resolveLayout, nvDevice);
    if (!bindingSet)
        return;

    nvrhi::ComputeState cs;
    cs.pipeline = state.resolvePipeline;
    cs.bindings = { bindingSet };
    cmdList->setComputeState(cs);
    cmdList->dispatch((data.width + 7) / 8, (data.height + 7) / 8, 1);

    state.prevViewProj = state.curViewProjValid ? state.curViewProj : Device.mFullTransform;
    state.prevHudRasterViewProj.mul(state.prevViewProj, HudFovWarp());
    state.prevCamPos = Device.vCameraPosition;
    if (state.resolveCount < 0xFFFF)
        state.resolveCount++;
    state.maskReady = true;
}

void ExecuteFilter(fg::RenderContext* ctx, const FrameGraph& fg, const VSMFilterData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    nvrhi::ITexture* maskIn = fg.GetPhysicalTexture(data.maskIn);
    nvrhi::ITexture* normal = fg.GetPhysicalTexture(data.normal);
    nvrhi::ITexture* maskOut = fg.GetPhysicalTexture(data.maskOut);
    if (!cmdList || !nvDevice || !maskIn || !normal || !maskOut || !state.filterPipeline)
        return;

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* refl = shaderLoader->GetCachedReflection("vsm_filter", ".cs");
    if (!refl)
        return;

    VsmFilterParams fp = {};
    fp.screen.set(float(data.width), float(data.height), 1.0f / float(data.width), 1.0f / float(data.height));
    auto filterCB = cache.GetOrCreateVolatileCB("VSM", "FilterParams", sizeof(VsmFilterParams), data.device);
    cmdList->writeBuffer(filterCB, &fp, sizeof(fp));

    BindingSetBuilder bsb(*refl, nvDevice, "VSM.Filter");
    bsb.ConstantBuffer("VsmFilterParams", filterCB)
       .Texture("g_MaskIn", maskIn)
       .Texture("g_Normal", normal)
       .TextureUAV("g_MaskOut", maskOut);
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.filterLayout, nvDevice);
    if (!bindingSet)
        return;

    nvrhi::ComputeState cs;
    cs.pipeline = state.filterPipeline;
    cs.bindings = { bindingSet };
    cmdList->setComputeState(cs);
    cmdList->dispatch((data.width + 7) / 8, (data.height + 7) / 8, 1);
}

void ExecuteDebugView(fg::RenderContext* ctx, const FrameGraph& fg, const VSMDebugData& data)
{
    VSMState& state = *data.state;
    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    nvrhi::IDevice* nvDevice = data.device->GetNVRHIDevice();
    nvrhi::ITexture* depth = fg.GetPhysicalTexture(data.depth);
    nvrhi::ITexture* material = fg.GetPhysicalTexture(data.material);
    nvrhi::ITexture* output = fg.GetPhysicalTexture(data.output);
    nvrhi::ITexture* mask = data.mask.is_valid() ? fg.GetPhysicalTexture(data.mask) : nullptr;
    if (!cmdList || !nvDevice || !depth || !material || !output || !state.debugPipeline)
        return;
    if (!mask)
        mask = GetPassResourceCache().GetDummyShadowMap2D(nvDevice);

    auto& cache = GetPassResourceCache();
    auto* shaderLoader = GEnv.Render->GetShaderLoader();
    auto* refl = shaderLoader->GetCachedReflection("vsm_debug_view", ".cs");
    if (!refl)
        return;

    auto vsmCB = VsmParamsCB(cmdList, data.device, state);

    VsmDebugParams dp = {};
    dp.invViewProj = state.curViewProjValid ? state.curInvViewProj : Device.mInvFullTransform;
    dp.screen.set(float(data.width), float(data.height), 1.0f / float(data.width), 1.0f / float(data.height));
    dp.mode = u32(ps_r_vsm_debug);
    dp.pad[0] = (state.dynActive && state.dynRendered) ? u32(std::max(ps_r_vsm_debug_dyn, 0)) : 0u;
    auto debugCB = cache.GetOrCreateVolatileCB("VSM", "DebugParams", sizeof(VsmDebugParams), data.device);
    cmdList->writeBuffer(debugCB, &dp, sizeof(dp));

    auto* staticGlobals = cache.GetOrCreateVolatileCB("Frame", "StaticGlobals", sizeof(StaticGlobals), data.device);
    BindingSetBuilder bsb(*refl, nvDevice, "VSM.DebugView");
    bsb.ConstantBuffer("static_globals", staticGlobals)
       .ConstantBuffer("VsmParams", vsmCB)
       .ConstantBuffer("VsmDebugParams", debugCB)
       .Texture("g_Depth", depth)
       .Texture("g_Material", material)
       .BufferSRV("g_Needed", state.needed)
       .BufferSRV("g_PageTable", fg.GetPhysicalBuffer(data.cache.pageTable))
       .BufferSRV("g_SlotDirty", fg.GetPhysicalBuffer(data.cache.slotDirty))
       .Texture("g_Mask", mask)
       .TextureUAV("g_Output", output);
    auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), state.debugLayout, nvDevice);
    if (!bindingSet)
        return;

    nvrhi::ComputeState cs;
    cs.pipeline = state.debugPipeline;
    cs.bindings = { bindingSet };
    cmdList->setComputeState(cs);
    cmdList->dispatch((data.width + 7) / 8, (data.height + 7) / 8, 1);
}

}

bool VSMLoadScreenFrozen()
{
    return ps_r_vsm_load_freeze != 0 && Device.dwPrecacheFrame != 0;
}

void InvalidateVSMCache(VSMState& state)
{
    state.resolveCount = 0;
    state.prevSunValid = false;
    state.physInit = false;
    state.invalidations++;
    state.cachedDemandEpoch = UINT32_MAX;
    state.primeFrames = kVSMPrimeFrames;
    state.primeTraceLeft = kVSMPrimeTraceFrames;
    state.primeTraceIdx = 0;
    state.primeTraceQuiet = 0;
}

void SuspendVSM(nvrhi::IDevice* device, VSMState& state)
{
    state.active = false;
    state.suspended = true;
    state.pivotValid = false;
    if (device)
        ProcessReadback(device, state);
}

Fmatrix VSMSunView(const Fvector& sunDir, const Fvector& eye)
{
    Fvector sd = sunDir;
    if (sd.magnitude() < 1e-4f)
        sd.set(0.0f, -1.0f, 0.0f);
    sd.normalize();
    Fvector up;
    up.set(0.0f, 1.0f, 0.0f);
    if (_abs(sd.y) > 0.99f)
        up.set(0.0f, 0.0f, 1.0f);
    Fmatrix view;
    view.build_camera_dir(eye, sd, up);
    return view;
}

Fmatrix VSMSunView(const Fvector& sunDir)
{
    Fvector eye;
    eye.set(0.0f, 0.0f, 0.0f);
    return VSMSunView(sunDir, eye);
}

static void ComputePageBases(const Fvector& camL, s32 (&pb)[kVSMLevels][2])
{
    for (u32 L = 0; L < kVSMLevels; ++L) {
        const float ext = ps_r_vsm_base * float(1u << L);
        const float pageTexel = ext / float(kVSMPagesAxis);
        pb[L][0] = (s32)floorf((camL.x - 0.5f * ext) / pageTexel);
        pb[L][1] = (s32)floorf((camL.y - 0.5f * ext) / pageTexel);
    }
}

nvrhi::ITexture* ResolveSunMask(const FrameGraph& fg, VirtualResourceHandle mask, nvrhi::IDevice* device)
{
    nvrhi::ITexture* tex = mask.is_valid() ? fg.GetPhysicalTexture(mask) : nullptr;
    return tex ? tex : GetPassResourceCache().GetDummyShadowMap2D(device);
}

float VSMReceiverExtent()
{
    return ps_r_vsm_base * float(1u << (kVSMLevels - 1));
}

void VSMBeginFrame(VSMState& state, const Fvector& camPos, const Fvector& sunDirIn)
{
    state.frame++;
    if (g_pGamePersistent && g_pGamePersistent->Environment().IsThunderboltActive())
        state.boltHeld++;

    Fvector sd = sunDirIn;
    if (sd.magnitude() < 1e-4f)
        sd.set(0.0f, -1.0f, 0.0f);
    sd.normalize();
    if (!state.pivotValid) {
        state.pivot = camPos;
        state.pivotValid = true;
        for (u32 L = 0; L < kVSMLevels; ++L) {
            state.tileBias[L][0] = 0;
            state.tileBias[L][1] = 0;
        }
    }

    float rate = 0.0f;
    if (state.prevSunValid) {
        Fvector cr;
        cr.crossproduct(sd, state.prevSunDir);
        rate = cr.magnitude();
        const float stepDeg = rate * 57.29578f;
        if (stepDeg > state.sunStepMax)
            state.sunStepMax = stepDeg;
        state.sunRate += (rate - state.sunRate) * 0.1f;
    } else {
        state.sunRate = 0.0f;
    }
    state.prevSunDir = sd;
    state.prevSunValid = true;
    state.sunMoving = state.sunRate > 1e-9f;

    const float relabelStep = ps_r_vsm_base;
    Fmatrix view = VSMSunView(sd, state.pivot);
    Fvector camL;
    view.transform_tiny(camL, camPos);
    s32 pbOld[kVSMLevels][2];
    ComputePageBases(camL, pbOld);
    const s32 kx = (s32)floorf(camL.x / relabelStep + 0.5f);
    const s32 ky = (s32)floorf(camL.y / relabelStep + 0.5f);
    const s32 kz = (s32)floorf(camL.z / relabelStep + 0.5f);
    if (kx != 0 || ky != 0 || kz != 0) {
        Fvector right, up, fwd;
        right.set(view._11, view._21, view._31);
        up.set(view._12, view._22, view._32);
        fwd.set(view._13, view._23, view._33);
        Fvector shift;
        shift.mul(right, float(kx) * relabelStep);
        shift.mad(up, float(ky) * relabelStep);
        shift.mad(fwd, float(kz) * relabelStep);
        state.pivot.add(shift);
        view = VSMSunView(sd, state.pivot);
        view.transform_tiny(camL, camPos);
        s32 pbNew[kVSMLevels][2];
        ComputePageBases(camL, pbNew);
        for (u32 L = 0; L < kVSMLevels; ++L) {
            state.tileBias[L][0] += pbOld[L][0] - pbNew[L][0];
            state.tileBias[L][1] += pbOld[L][1] - pbNew[L][1];
        }
        state.relabels++;
    }
    state.sunView = view;

    VsmParams& params = state.params;
    params.view = view;
    ComputePageBases(camL, state.pageBase);
    const float camDist = camL.magnitude();
    for (u32 L = 0; L < kVSMLevels; ++L) {
        const float ext = ps_r_vsm_base * float(1u << L);
        const float texel = ext / float(kVSMVirtualRes);
        const float pageTexel = texel * float(kVSMPageSize);
        params.level[L].set(float(state.pageBase[L][0]) * pageTexel, float(state.pageBase[L][1]) * pageTexel, ext, 0.0f);
        const float reach = camDist + 0.7071f * ext;
        const float drift = reach * state.sunRate;
        float interval = float(kVSMRefreshIntervalMax);
        if (drift > 1e-12f)
            interval = kVSMRefreshTexels * texel / drift;
        if (interval < 1.0f)
            interval = 1.0f;
        if (interval > float(kVSMRefreshIntervalMax))
            interval = float(kVSMRefreshIntervalMax);
        state.refreshInterval[L] = u32(interval);
    }
    params.zparams.set(kVSMZNear, 1.0f / (kVSMZFar - kVSMZNear), ps_r_vsm_bias, ps_r_vsm_bias_dyn);
    state.sunDir = sd;
}

VSMOutput setupVSMPasses(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle material,
    framegraph::VirtualResourceHandle orderAfter,
    framegraph::VirtualResourceHandle skinnedDrawArgs,
    const VSMDrawConfig& config,
    const VSMDynConfig& dynConfig,
    u32 width,
    u32 height,
    VSMState* state,
    VSMFrame& frame,
    xray::profiler::GPUProfiler* gpuProfiler)
{
    VSMOutput out;
    frame = VSMFrame();
    if (state) {
        state->dynActive = false;
        state->binRecorded = false;
        state->dynRendered = false;
        state->hudRendered = false;
        if (state->suspended)
        {
            state->suspended = false;
            InvalidateVSMCache(*state);
        }
    }
    if (!state || !device || !depth.is_valid() || !material.is_valid() || width == 0 || height == 0)
        return out;
    nvrhi::IDevice* nvDevice = device->GetNVRHIDevice();
    if (!nvDevice)
        return out;

    ProcessReadback(nvDevice, *state);
    if (!EnsureResources(nvDevice, *state))
        return out;
    if (!EnsurePairCapacity(nvDevice, *state, config))
        return out;
    if (!EnsureMaskTargets(nvDevice, *state, width, height))
        return out;
    if (state->rasterBias != ps_r_vsm_raster_bias || state->rasterSlope != ps_r_vsm_raster_slope) {
        const bool live = state->rasterBias >= 0.0f;
        state->rasterBias = ps_r_vsm_raster_bias;
        state->rasterSlope = ps_r_vsm_raster_slope;
        state->pagePipeline = nullptr;
        state->pageATPipeline = nullptr;
        state->dynPipelinesReady = false;
        state->dynPagePipeline = nullptr;
        state->dynPageATPipeline = nullptr;
        state->dynSkinPagePipeline = nullptr;
        state->hudPipeline = nullptr;
        if (live)
            InvalidateVSMCache(*state);
    }
    if (state->atMode != (ps_r_vsm_at ? 1 : 0)) {
        if (state->atMode >= 0)
            InvalidateVSMCache(*state);
        state->atMode = ps_r_vsm_at ? 1 : 0;
    }
    {
        const float k = std::max(0.1f, ps_r_vsm_cluster_lod);
        if (state->lastBase != ps_r_vsm_base || state->lastClusterLod != k) {
            if (state->lastBase >= 0.0f)
                InvalidateVSMCache(*state);
            state->lastBase = ps_r_vsm_base;
            state->lastClusterLod = k;
        }
    }
    {
        const bool behind = VSMLoadScreenFrozen();
        if (state->behindLoadScreen && !behind) {
            state->primeFrames = kVSMPrimeFrames;
            state->primeTraceLeft = kVSMPrimeTraceFrames;
            state->primeTraceIdx = 0;
            state->primeTraceQuiet = 0;
        }
        state->behindLoadScreen = behind;
        if (behind) {
            if (state->maskReady) {
                ResourceDesc heldDesc;
                heldDesc.type = ResourceDesc::Type::Texture2D;
                heldDesc.width = width;
                heldDesc.height = height;
                heldDesc.format = nvrhi::Format::RGBA16_FLOAT;
                heldDesc.isImported = true;
                heldDesc.isTransient = false;
                heldDesc.debugName = "rt_VSMMask";
                out.mask = fg.ImportTexture("rt_VSMMask", state->mask[state->maskSlot], heldDesc);
                fg.GetRTRegistry().RegisterRT("rt_VSMMask", out.mask);
            }
            return out;
        }
    }
    LogTelemetry(*state);
    state->active = true;
    state->cachedDemandEnabled = config.residencyStreaming;
    PrepareReadback(nvDevice, *state);
    if (dynConfig.gpuCulling)
        AddGeometryDemand(*dynConfig.gpuCulling, *state);

    auto bufferDesc = [](const char* name, u64 bytes, u32 stride) {
        ResourceDesc d;
        d.type = ResourceDesc::Type::Buffer;
        d.bufferSize = bytes;
        d.structStride = stride;
        d.isUAV = true;
        d.allowUAV = true;
        d.isImported = true;
        d.isTransient = false;
        d.debugName = name;
        return d;
    };
    VirtualResourceHandle neededHandle = fg.ImportBuffer("vsm_needed", state->needed, bufferDesc("vsm_needed", u64(kVSMPageCount) * sizeof(u32), sizeof(u32)));
    VirtualResourceHandle dirtyHandle = fg.ImportBuffer("vsm_dirty_list", state->dirtyList, bufferDesc("vsm_dirty_list", u64(kVSMDirtyListWords) * sizeof(u32), sizeof(u32)));
    VirtualResourceHandle candHandle = fg.ImportBuffer("vsm_cand_list", state->candList, bufferDesc("vsm_cand_list", u64(2) * kVSMDirtyListWords * sizeof(u32) * 4, sizeof(u32) * 4));
    VirtualResourceHandle clearHandle = fg.ImportBuffer("vsm_draw_clear", state->drawClear, bufferDesc("vsm_draw_clear", sizeof(u32) * kVSMCounterWords, 0));
    const auto geometryDirtyHandle = fg.ImportBuffer("vsm_geometry_dirty", state->geometryDirty,
        bufferDesc("vsm_geometry_dirty", u64(kVSMStaticSlots) * sizeof(u32) * 2, sizeof(u32) * 2));
    const auto importCache = [&](const char* name, nvrhi::IBuffer* buffer)
    {
        return fg.ImportBuffer(name, buffer,
            bufferDesc(name, buffer->getDesc().byteSize, buffer->getDesc().structStride));
    };
    VSMCacheResources cacheResources;
    cacheResources.pageTable = importCache("vsm_page_table", state->pageTable);
    cacheResources.pageList = importCache("vsm_page_list", state->pageList);
    cacheResources.physTile = importCache("vsm_phys_tile", state->physTile);
    cacheResources.slotDirty = importCache("vsm_slot_dirty", state->slotDirty);
    cacheResources.slotFrame = importCache("vsm_slot_frame", state->slotFrame);
    cacheResources.slotPivot = importCache("vsm_slot_pivot", state->slotPivot);
    cacheResources.slotSun = importCache("vsm_slot_sun", state->slotSun);
    VirtualResourceHandle argsHandles[kVSMStreamCount];
    {
        static const char* kArgsNames[kVSMStreamCount] = { "vsm_page_args_opaque", "vsm_page_args_terrain", "vsm_page_args_at" };
        for (u32 i = 0; i < kVSMStreamCount; ++i)
            argsHandles[i] = fg.ImportBuffer(kArgsNames[i], state->pageArgs[i], bufferDesc(kArgsNames[i], sizeof(u32) * 4, 0));
    }

    auto& markData = fg.addCallbackPass<VSMMarkData>(
        "VSM Mark",
        [&, depth, orderAfter, neededHandle, width, height, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMMarkData& data) {
            data.state = state;
            data.device = device;
            data.width = width;
            data.height = height;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            data.depth = passBuilder.read(depth, ResourceState::ShaderResource);
            data.material = passBuilder.read(material, ResourceState::ShaderResource);
            if (orderAfter.is_valid())
                data.order = passBuilder.read(orderAfter, ResourceState::ShaderResource);
            data.needed = passBuilder.write(neededHandle, ResourceState::UnorderedAccess);
            data.geometryDirty = passBuilder.readWrite(geometryDirtyHandle, ResourceState::UnorderedAccess);
            data.cache = cacheResources;
            data.cache.physTile = passBuilder.readWrite(cacheResources.physTile, ResourceState::CopyDest);
            data.cache.slotFrame = passBuilder.readWrite(cacheResources.slotFrame, ResourceState::CopyDest);
            data.cache.slotPivot = passBuilder.readWrite(cacheResources.slotPivot, ResourceState::CopyDest);
            data.cache.slotSun = passBuilder.readWrite(cacheResources.slotSun, ResourceState::CopyDest);
            data.cache.slotDirty = passBuilder.readWrite(cacheResources.slotDirty, ResourceState::CopyDest);
        },
        [](const VSMMarkData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteMark(ctx, fg, data);
        });

    auto& residData = fg.addCallbackPass<VSMResidData>(
        "VSM Residency",
        [&, candHandle, clearHandle, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMResidData& data) {
            data.state = state;
            data.device = device;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            passBuilder.asyncCompute();
            data.needed = passBuilder.read(markData.needed, ResourceState::ShaderResource);
            data.candList = passBuilder.write(candHandle, ResourceState::UnorderedAccess);
            data.drawClear = passBuilder.write(clearHandle, ResourceState::UnorderedAccess);
            data.geometryCuts = passBuilder.read(config.geometryResources.shadowCuts, ResourceState::ShaderResource);
            data.geometryDirty = passBuilder.readWrite(markData.geometryDirty, ResourceState::UnorderedAccess);
            data.cache = markData.cache;
            data.cache.pageTable = passBuilder.write(data.cache.pageTable, ResourceState::UnorderedAccess);
            data.cache.pageList = passBuilder.write(data.cache.pageList, ResourceState::UnorderedAccess);
            data.cache.slotDirty = passBuilder.write(data.cache.slotDirty, ResourceState::UnorderedAccess);
            passBuilder.read(data.cache.physTile, ResourceState::ShaderResource);
            passBuilder.read(data.cache.slotFrame, ResourceState::ShaderResource);
            passBuilder.read(data.cache.slotPivot, ResourceState::ShaderResource);
            passBuilder.read(data.cache.slotSun, ResourceState::ShaderResource);
        },
        [](const VSMResidData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteResid(ctx, fg, data);
        });

    auto& binData = fg.addCallbackPass<VSMBinData>(
        "VSM Bin",
        [&, dirtyHandle, argsHandles, config, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMBinData& data) {
            data.state = state;
            data.device = device;
            data.config = config;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            passBuilder.asyncCompute();
            DeclareGeometryReads(passBuilder, config.geometryResources);
            data.candList = passBuilder.readWrite(residData.candList, ResourceState::UnorderedAccess);
            data.drawClear = passBuilder.readWrite(residData.drawClear, ResourceState::UnorderedAccess);
            data.dirtyList = passBuilder.write(dirtyHandle, ResourceState::UnorderedAccess);
            data.geometryDirty = passBuilder.readWrite(residData.geometryDirty, ResourceState::UnorderedAccess);
            data.cache = residData.cache;
            data.cache.pageTable = passBuilder.readWrite(data.cache.pageTable, ResourceState::UnorderedAccess);
            data.cache.physTile = passBuilder.readWrite(data.cache.physTile, ResourceState::UnorderedAccess);
            data.cache.slotFrame = passBuilder.readWrite(data.cache.slotFrame, ResourceState::UnorderedAccess);
            data.cache.slotPivot = passBuilder.readWrite(data.cache.slotPivot, ResourceState::UnorderedAccess);
            data.cache.slotSun = passBuilder.readWrite(data.cache.slotSun, ResourceState::UnorderedAccess);
            data.cache.slotDirty = passBuilder.readWrite(data.cache.slotDirty, ResourceState::UnorderedAccess);
            passBuilder.read(data.cache.pageList, ResourceState::ShaderResource);
            for (u32 i = 0; i < kVSMStreamCount; ++i)
                data.pageArgs[i] = passBuilder.write(argsHandles[i], ResourceState::UnorderedAccess);
        },
        [](const VSMBinData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteBin(ctx, fg, data);
        });

    out.active = true;
    frame.needed = markData.needed;
    frame.dirtyList = binData.dirtyList;
    frame.drawClear = binData.drawClear;
    frame.geometryDirty = binData.geometryDirty;
    frame.cache = binData.cache;
    for (u32 i = 0; i < kVSMStreamCount; ++i)
        frame.pageArgs[i] = binData.pageArgs[i];

    const bool dyn = dynConfig.gpuCulling && state->dynAtlas && state->dynPageTable && state->dynClearArgs
        && (dynConfig.gpuCulling->GetDynamicClusterRefCount() > 0 || dynConfig.gpuCulling->GetSkinnedEntryCount() > 0);
    if (!dyn)
        return out;

    VirtualResourceHandle dynTableHandle = fg.ImportBuffer("vsm_dyn_page_table", state->dynPageTable, bufferDesc("vsm_dyn_page_table", u64(kVSMPageCount) * sizeof(u32), sizeof(u32)));
    VirtualResourceHandle dynArgsHandle = fg.ImportBuffer("vsm_dyn_args", state->dynArgs[0], bufferDesc("vsm_dyn_args", sizeof(u32) * 4, 0));

    auto& allocData = fg.addCallbackPass<VSMDynAllocData>(
        "VSM Dyn Alloc",
        [&, dynTableHandle, dynConfig, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMDynAllocData& data) {
            data.state = state;
            data.device = device;
            data.config = dynConfig;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            passBuilder.asyncCompute();
            data.needed = passBuilder.read(markData.needed, ResourceState::ShaderResource);
            DeclareGeometryReads(passBuilder, dynConfig.geometryResources);
            data.dynTable = passBuilder.write(dynTableHandle, ResourceState::UnorderedAccess);
        },
        [](const VSMDynAllocData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteDynAlloc(ctx, fg, data);
        });

    auto& dynBinData = fg.addCallbackPass<VSMDynBinData>(
        "VSM Dyn Bin",
        [&, skinnedDrawArgs, dynArgsHandle, dynConfig, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMDynBinData& data) {
            data.state = state;
            data.device = device;
            data.config = dynConfig;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            passBuilder.asyncCompute();
            data.dynTable = passBuilder.read(allocData.dynTable, ResourceState::ShaderResource);
            if (skinnedDrawArgs.is_valid())
                data.order = passBuilder.read(skinnedDrawArgs, ResourceState::ShaderResource);
            DeclareGeometryReads(passBuilder, dynConfig.geometryResources);
            data.dynArgs = passBuilder.write(dynArgsHandle, ResourceState::UnorderedAccess);
        },
        [](const VSMDynBinData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteDynBin(ctx, fg, data);
        });

    frame.dynTable = allocData.dynTable;
    frame.dynArgs = dynBinData.dynArgs;
    state->dynActive = true;
    return out;
}

void setupVSMAtlasPasses(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle skinnedDrawArgs,
    const VSMDrawConfig& config,
    const VSMDynConfig& dynConfig,
    VSMState* state,
    VSMFrame& frame,
    xray::profiler::GPUProfiler* gpuProfiler)
{
    if (!state || !device || !state->active || !frame.dirtyList.is_valid())
        return;

    ResourceDesc atlasDesc;
    atlasDesc.type = ResourceDesc::Type::Texture2D;
    atlasDesc.width = kVSMAtlasW * kVSMPageSize;
    atlasDesc.height = kVSMAtlasH * kVSMPageSize;
    atlasDesc.format = nvrhi::Format::D16;
    atlasDesc.isDepthStencil = true;
    atlasDesc.isImported = true;
    atlasDesc.isTransient = false;
    atlasDesc.debugName = "rt_VSMAtlas";
    VirtualResourceHandle atlasHandle = fg.ImportTexture("rt_VSMAtlas", state->atlas, atlasDesc);

    auto& atlasData = fg.addCallbackPass<VSMAtlasData>(
        "VSM Static Atlas",
        [&, atlasHandle, config, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMAtlasData& data) {
            data.state = state;
            data.device = device;
            data.config = config;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            DeclareGeometryReads(passBuilder, config.geometryResources);
            data.atlas = passBuilder.write(atlasHandle, ResourceState::DepthStencilWrite);
            data.dirtyList = passBuilder.read(frame.dirtyList, ResourceState::ShaderResource);
            data.drawClear = passBuilder.read(frame.drawClear, ResourceState::IndirectArgument);
            data.geometryDirty = passBuilder.readWrite(frame.geometryDirty, ResourceState::UnorderedAccess);
            data.cache = frame.cache;
            data.cache.pageTable = passBuilder.readWrite(data.cache.pageTable, ResourceState::UnorderedAccess);
            passBuilder.read(data.cache.pageList, ResourceState::ShaderResource);
            for (u32 i = 0; i < kVSMStreamCount; ++i)
                data.pageArgs[i] = passBuilder.read(frame.pageArgs[i], ResourceState::IndirectArgument);
        },
        [](const VSMAtlasData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteAtlas(ctx, fg, data);
        });

    fg.GetRTRegistry().RegisterRT("rt_VSMAtlas", atlasData.atlas);
    frame.atlas = atlasData.atlas;
    frame.geometryDirty = atlasData.geometryDirty;
    frame.cache = atlasData.cache;

    if (!state->dynActive)
        return;

    ResourceDesc dynAtlasDesc;
    dynAtlasDesc.type = ResourceDesc::Type::Texture2D;
    dynAtlasDesc.width = kVSMAtlasWDyn * kVSMPageSize;
    dynAtlasDesc.height = kVSMAtlasHDyn * kVSMPageSize;
    dynAtlasDesc.format = nvrhi::Format::D16;
    dynAtlasDesc.isDepthStencil = true;
    dynAtlasDesc.isImported = true;
    dynAtlasDesc.isTransient = false;
    dynAtlasDesc.debugName = "rt_VSMAtlasDyn";
    VirtualResourceHandle dynAtlasHandle = fg.ImportTexture("rt_VSMAtlasDyn", state->dynAtlas, dynAtlasDesc);

    auto& dynAtlasData = fg.addCallbackPass<VSMDynAtlasData>(
        "VSM Dyn Atlas",
        [&, dynAtlasHandle, dynConfig, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMDynAtlasData& data) {
            data.state = state;
            data.device = device;
            data.config = dynConfig;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            DeclareGeometryReads(passBuilder, dynConfig.geometryResources);
            data.dynAtlas = passBuilder.write(dynAtlasHandle, ResourceState::DepthStencilWrite);
            data.dynArgs = passBuilder.read(frame.dynArgs, ResourceState::IndirectArgument);
        },
        [](const VSMDynAtlasData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteDynAtlas(ctx, fg, data);
        });

    fg.GetRTRegistry().RegisterRT("rt_VSMAtlasDyn", dynAtlasData.dynAtlas);
    frame.dynAtlas = dynAtlasData.dynAtlas;

    ResourceDesc hudDesc;
    hudDesc.type = ResourceDesc::Type::Texture2D;
    hudDesc.width = kVSMHudMapSize;
    hudDesc.height = kVSMHudMapSize;
    hudDesc.format = nvrhi::Format::D16;
    hudDesc.isDepthStencil = true;
    hudDesc.isImported = true;
    hudDesc.isTransient = false;
    hudDesc.debugName = "rt_VSMHud";
    VirtualResourceHandle hudHandle = fg.ImportTexture("rt_VSMHud", state->hudMap, hudDesc);

    auto& hudData = fg.addCallbackPass<VSMHudData>(
        "VSM HUD Map",
        [&, hudHandle, skinnedDrawArgs, dynConfig, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMHudData& data) {
            data.state = state;
            data.device = device;
            data.config = dynConfig;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            DeclareGeometryReads(passBuilder, dynConfig.geometryResources);
            data.hudMap = passBuilder.write(hudHandle, ResourceState::DepthStencilWrite);
            if (skinnedDrawArgs.is_valid())
                data.order = passBuilder.read(skinnedDrawArgs, ResourceState::ShaderResource);
        },
        [](const VSMHudData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteHud(ctx, fg, data);
        });
    fg.GetRTRegistry().RegisterRT("rt_VSMHud", hudData.hudMap);
    frame.hudMap = hudData.hudMap;
}

framegraph::VirtualResourceHandle setupVSMResolvePasses(
    framegraph::FrameGraph& fg,
    fg::RenderDevice* device,
    framegraph::VirtualResourceHandle depth,
    framegraph::VirtualResourceHandle material,
    framegraph::VirtualResourceHandle normal,
    u32 width,
    u32 height,
    VSMState* state,
    VSMFrame& frame,
    xray::profiler::GPUProfiler* gpuProfiler,
    framegraph::VirtualResourceHandle* outDebugView)
{
    if (outDebugView)
        *outDebugView = VirtualResourceHandle{};
    if (!state || !device || !state->active || !depth.is_valid() || !material.is_valid() || !normal.is_valid() || !frame.atlas.is_valid())
        return VirtualResourceHandle{};

    state->maskSlot = (state->maskSlot + 1) % 2;
    ResourceDesc maskDesc;
    maskDesc.type = ResourceDesc::Type::Texture2D;
    maskDesc.width = width;
    maskDesc.height = height;
    maskDesc.format = nvrhi::Format::RGBA16_FLOAT;
    maskDesc.isUAV = true;
    maskDesc.allowUAV = true;
    maskDesc.isImported = true;
    maskDesc.isTransient = false;
    maskDesc.debugName = "rt_VSMMask";
    VirtualResourceHandle maskHandle = fg.ImportTexture("rt_VSMMask", state->mask[state->maskSlot], maskDesc);
    const auto& readback = state->readback[state->readbackRecording];
    ResourceDesc readbackDesc;
    readbackDesc.type = ResourceDesc::Type::Buffer;
    readbackDesc.bufferSize = readback.buffer->getDesc().byteSize;
    readbackDesc.isImported = true;
    readbackDesc.isTransient = false;
    readbackDesc.debugName = "vsm_readback";
    auto readbackHandle = fg.ImportBuffer("vsm_readback", readback.buffer, readbackDesc);

    auto& resolveData = fg.addCallbackPass<VSMResolveData>(
        "VSM Resolve",
        [&, depth, maskHandle, readbackHandle, width, height, state, gpuProfiler](FrameGraph& builder, PassHandle passHandle, VSMResolveData& data) {
            data.state = state;
            data.device = device;
            data.width = width;
            data.height = height;
            data.gpuProfiler = gpuProfiler;
            RenderPassBuilder passBuilder(builder, passHandle);
            data.depth = passBuilder.read(depth, ResourceState::ShaderResource);
            data.material = passBuilder.read(material, ResourceState::ShaderResource);
            data.normal = passBuilder.read(normal, ResourceState::ShaderResource);
            data.atlas = passBuilder.read(frame.atlas, ResourceState::ShaderResource);
            data.cache = frame.cache;
            passBuilder.read(data.cache.pageTable, ResourceState::ShaderResource);
            passBuilder.read(data.cache.slotPivot, ResourceState::ShaderResource);
            passBuilder.read(data.cache.slotSun, ResourceState::ShaderResource);
            data.readback = passBuilder.write(readbackHandle, ResourceState::CopyDest);
            data.readbackSlot = state->readbackRecording;
            if (state->cachedDemandEnabled)
            {
                passBuilder.read(data.cache.physTile, ResourceState::CopySource);
                data.geometryDirty = passBuilder.read(frame.geometryDirty, ResourceState::CopySource);
            }
            if (state->dynActive) {
                data.dynAtlas = passBuilder.read(frame.dynAtlas, ResourceState::ShaderResource);
                data.dynTable = passBuilder.read(frame.dynTable, ResourceState::ShaderResource);
            }
            if (frame.hudMap.is_valid())
                data.hudMap = passBuilder.read(frame.hudMap, ResourceState::ShaderResource);
            data.mask = passBuilder.write(maskHandle, ResourceState::UnorderedAccess);
        },
        [](const VSMResolveData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            ExecuteResolve(ctx, fg, data);
        });
    VirtualResourceHandle finalMask = resolveData.mask;
    if (ps_r_vsm_soft >= 1 && ps_r_vsm_debug < 2 && state->filterPipeline) {
        ResourceDesc filtDesc;
        filtDesc.type = ResourceDesc::Type::Texture2D;
        filtDesc.width = width;
        filtDesc.height = height;
        filtDesc.format = nvrhi::Format::RGBA16_FLOAT;
        filtDesc.isUAV = true;
        filtDesc.allowUAV = true;
        filtDesc.isTransient = true;
        filtDesc.debugName = "rt_VSMMaskFiltered";
        VirtualResourceHandle filtHandle = fg.CreateTexture("rt_VSMMaskFiltered", filtDesc);

        auto& filterData = fg.addCallbackPass<VSMFilterData>(
            "VSM Filter",
            [&, normal, filtHandle, width, height, state, resolveData](FrameGraph& builder, PassHandle passHandle, VSMFilterData& data) {
                data.state = state;
                data.device = device;
                data.width = width;
                data.height = height;
                RenderPassBuilder passBuilder(builder, passHandle);
                data.maskIn = passBuilder.read(resolveData.mask, ResourceState::ShaderResource);
                data.normal = passBuilder.read(normal, ResourceState::ShaderResource);
                data.maskOut = passBuilder.write(filtHandle, ResourceState::UnorderedAccess);
            },
            [](const VSMFilterData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
                ExecuteFilter(ctx, fg, data);
            });
        finalMask = filterData.maskOut;
    }
    fg.GetRTRegistry().RegisterRT("rt_VSMMask", finalMask);

    if (ps_r_vsm_debug >= 2) {
        ResourceDesc viewDesc;
        viewDesc.type = ResourceDesc::Type::Texture2D;
        viewDesc.width = width;
        viewDesc.height = height;
        viewDesc.format = nvrhi::Format::RGBA8_UNORM;
        viewDesc.isUAV = true;
        viewDesc.allowUAV = true;
        viewDesc.isTransient = true;
        viewDesc.debugName = "rt_VSMDebug";
        VirtualResourceHandle viewHandle = fg.CreateTexture("rt_VSMDebug", viewDesc);

        auto& debugData = fg.addCallbackPass<VSMDebugData>(
            "VSM Debug View",
            [&, depth, viewHandle, width, height, state, resolveData](FrameGraph& builder, PassHandle passHandle, VSMDebugData& data) {
                data.state = state;
                data.device = device;
                data.width = width;
                data.height = height;
                RenderPassBuilder passBuilder(builder, passHandle);
                data.depth = passBuilder.read(depth, ResourceState::ShaderResource);
                data.material = passBuilder.read(material, ResourceState::ShaderResource);
                data.dirtyList = passBuilder.read(frame.dirtyList, ResourceState::ShaderResource);
                data.cache = frame.cache;
                passBuilder.read(frame.needed, ResourceState::ShaderResource);
                passBuilder.read(data.cache.pageTable, ResourceState::ShaderResource);
                passBuilder.read(data.cache.slotDirty, ResourceState::ShaderResource);
                data.mask = passBuilder.read(resolveData.mask, ResourceState::ShaderResource);
                data.output = passBuilder.write(viewHandle, ResourceState::UnorderedAccess);
            },
            [](const VSMDebugData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
                ExecuteDebugView(ctx, fg, data);
            });
        if (outDebugView)
            *outDebugView = debugData.output;
    }

    return finalMask;
}

}
