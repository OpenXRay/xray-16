#include "stdafx.h"
#include "NgxDLSS.h"
#include "UpscalerCommon.h"
#include "Layers/xrRender/Backend/VulkanBackend.h"

#if defined(XRAY_USE_DLSS)

#include <nvrhi/vulkan.h>
#include <vulkan/vulkan.h>
#include <cstring>
#include <string>
#include <vector>
#if defined(XR_PLATFORM_LINUX)
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>
#endif

#include "nvsdk_ngx.h"
#include "nvsdk_ngx_defs_dlssg.h"
#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_vk.h"
#include "nvsdk_ngx_helpers_dlssd_vk.h"
#include "nvsdk_ngx_helpers_dlssg_vk.h"

namespace xray::render::fg
{
namespace
{
constexpr const char* kNgxProjectId = "a0f57b54-1daf-4934-90ae-c4035c19df04";
constexpr unsigned long long kNgxApplicationId = 231313132ull;

bool g_ngxReady = false;
bool g_dlssAvailable = false;
bool g_rrAvailable = false;
bool g_fgAvailable = false;
bool g_rrForcedFallbackToSR = false;

VkDevice g_vkDevice = VK_NULL_HANDLE;
NVSDK_NGX_Parameter* g_params = nullptr;
NVSDK_NGX_Handle* g_srHandle = nullptr;
NVSDK_NGX_Handle* g_rrHandle = nullptr;
NVSDK_NGX_Handle* g_fgHandle = nullptr;

u32 g_featRenderW = 0, g_featRenderH = 0, g_featDisplayW = 0, g_featDisplayH = 0;
int g_featQuality = -1;
int g_featCreateFlags = -1;
bool g_featIsRR = false;
bool g_featJustCreated = false;

u32 g_fgDisplayW = 0, g_fgDisplayH = 0, g_fgRenderW = 0, g_fgRenderH = 0;
u32 g_fgFormat = 0;

std::wstring g_appDataPathW;
std::vector<std::wstring> g_searchPathsW;
std::vector<const wchar_t*> g_searchPathPtrs;
NVSDK_NGX_FeatureCommonInfo g_featureInfo{};

std::wstring Utf8ToWide(const xr_string& path)
{
#if defined(XR_PLATFORM_WINDOWS)
    if (path.empty())
        return L".";
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring out(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1)
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, out.data(), n);
    return out.empty() ? L"." : out;
#else
    std::wstring out;
    out.reserve(path.size());
    for (unsigned char c : path)
        out.push_back(static_cast<wchar_t>(c));
    return out.empty() ? L"." : out;
#endif
}

xr_string NormalizeFsPath(xr_string path)
{
    for (char& c : path)
    {
        if (c == '\\')
            c = '/';
    }
    while (!path.empty() && (path.back() == '/' || path.back() == '\\'))
        path.pop_back();
    return path;
}

xr_string ResolveNgxAppDataPath()
{
    xr_string path;
    if (auto* p = FS.get_path("$app_data_root$"))
        path = NormalizeFsPath(p->m_Path);
    if (path.empty())
    {
#if defined(XR_PLATFORM_LINUX)
        char cwd[PATH_MAX] = {};
        if (getcwd(cwd, sizeof(cwd)))
            path = cwd;
#endif
    }
    if (path.empty() && Core.ApplicationPath[0])
        path = NormalizeFsPath(Core.ApplicationPath);
    if (path.empty())
        path = ".";
    path += "/ngx";
#if defined(XR_PLATFORM_LINUX)
    mkdir(path.c_str(), 0755);
#endif
    return path;
}

void CollectDllSearchPaths()
{
    g_searchPathsW.clear();
    g_searchPathPtrs.clear();
    auto addPath = [&](const xr_string& p)
    {
        xr_string n = NormalizeFsPath(p);
        if (n.empty())
            return;
        std::wstring w = Utf8ToWide(n);
        for (const auto& existing : g_searchPathsW)
        {
            if (existing == w)
                return;
        }
        g_searchPathsW.push_back(std::move(w));
    };

#if defined(XR_PLATFORM_LINUX)
    char exePath[PATH_MAX] = {};
    const ssize_t n = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (n > 0)
    {
        exePath[n] = 0;
        char* slash = strrchr(exePath, '/');
        if (slash)
        {
            *slash = 0;
            addPath(xr_string(exePath));
        }
    }
    char cwd[PATH_MAX] = {};
    if (getcwd(cwd, sizeof(cwd)))
        addPath(xr_string(cwd));
#endif
    if (Core.ApplicationPath[0])
        addPath(xr_string(Core.ApplicationPath));
#if defined(XRAY_DLSS_RUNTIME_DIR)
    addPath(xr_string(XRAY_DLSS_RUNTIME_DIR));
#endif

    g_searchPathPtrs.reserve(g_searchPathsW.size());
    for (const auto& w : g_searchPathsW)
        g_searchPathPtrs.push_back(w.c_str());

    std::memset(&g_featureInfo, 0, sizeof(g_featureInfo));
    g_featureInfo.PathListInfo.Path = g_searchPathPtrs.data();
    g_featureInfo.PathListInfo.Length = static_cast<unsigned int>(g_searchPathPtrs.size());
    g_featureInfo.LoggingInfo.LoggingCallback = nullptr;
    g_featureInfo.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
}

NVSDK_NGX_PerfQuality_Value MapQuality(int q)
{
    switch (std::clamp(q, 0, 4))
    {
    case int(UpscalerQuality::UltraPerformance): return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    case int(UpscalerQuality::Performance):      return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    case int(UpscalerQuality::Balanced):         return NVSDK_NGX_PerfQuality_Value_Balanced;
    case int(UpscalerQuality::Quality):          return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    case int(UpscalerQuality::Native):           return NVSDK_NGX_PerfQuality_Value_DLAA;
    default:                                     return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    }
}

bool MakeResourceVK(nvrhi::ITexture* tex, bool readWrite, NVSDK_NGX_Resource_VK& out)
{
    if (!tex)
        return false;
    const auto img = tex->getNativeObject(nvrhi::ObjectTypes::VK_Image);
    const auto view = tex->getNativeView(nvrhi::ObjectTypes::VK_ImageView);
    if (!img.integer || !view.integer)
        return false;
    const nvrhi::Format fmt = tex->getDesc().format;
    VkImageSubresourceRange range{};
    range.aspectMask = (fmt == nvrhi::Format::D32 ||
        fmt == nvrhi::Format::D16 ||
        fmt == nvrhi::Format::D24S8 ||
        fmt == nvrhi::Format::D32S8)
        ? VK_IMAGE_ASPECT_DEPTH_BIT
        : VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1;
    range.layerCount = 1;
    out = NVSDK_NGX_Create_ImageView_Resource_VK(
        reinterpret_cast<VkImageView>(view.integer),
        reinterpret_cast<VkImage>(img.integer),
        range,
        static_cast<VkFormat>(nvrhi::vulkan::convertFormat(fmt)),
        tex->getDesc().width,
        tex->getDesc().height,
        readWrite);
    return true;
}

void CopyTo44(float dst[4][4], const float src[16])
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            dst[r][c] = src[r * 4 + c];
}

void WaitGpuIdle()
{
    if (GEnv.Backend)
        GEnv.Backend->WaitForIdle();
}

void DestroyUpscaleFeatures()
{
    if ((g_srHandle || g_rrHandle) && g_params)
    {
        WaitGpuIdle();
        if (g_srHandle)
        {
            NVSDK_NGX_VULKAN_ReleaseFeature(g_srHandle);
            g_srHandle = nullptr;
        }
        if (g_rrHandle)
        {
            NVSDK_NGX_VULKAN_ReleaseFeature(g_rrHandle);
            g_rrHandle = nullptr;
        }
    }
    g_featRenderW = g_featRenderH = g_featDisplayW = g_featDisplayH = 0;
    g_featQuality = -1;
    g_featCreateFlags = -1;
    g_featIsRR = false;
    g_featJustCreated = false;
}

void DestroyFgFeature()
{
    if (g_fgHandle && g_params)
    {
        WaitGpuIdle();
        NVSDK_NGX_VULKAN_ReleaseFeature(g_fgHandle);
        g_fgHandle = nullptr;
    }
    g_fgDisplayW = g_fgDisplayH = g_fgRenderW = g_fgRenderH = 0;
    g_fgFormat = 0;
}

void SetPresetHints()
{
    if (!g_params)
        return;
    // DLSS 4 Transformer preset K for SR/DLAA, preset D for Ray Reconstruction
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_DLSS_Hint_Render_Preset_K);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, NVSDK_NGX_DLSS_Hint_Render_Preset_K);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_DLSS_Hint_Render_Preset_K);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, NVSDK_NGX_DLSS_Hint_Render_Preset_K);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_DLSS_Hint_Render_Preset_K);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality, NVSDK_NGX_DLSS_Hint_Render_Preset_K);

    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_DLAA, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Quality, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Performance, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraPerformance, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D);
    NVSDK_NGX_Parameter_SetUI(g_params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraQuality, NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D);
}

bool EnsureUpscaleFeature(nvrhi::ICommandList* cmd, const DLSSUpscaleEvalParams& params, bool wantRR)
{
    if (!g_ngxReady || !g_params || !cmd || !g_vkDevice)
        return false;

    const bool configChanged =
        g_featRenderW != params.renderWidth || g_featRenderH != params.renderHeight ||
        g_featDisplayW != params.displayWidth || g_featDisplayH != params.displayHeight ||
        g_featQuality != params.quality;
    if (configChanged && g_featRenderW != 0)
        g_rrForcedFallbackToSR = false;
    if (wantRR && (!g_rrAvailable || g_rrForcedFallbackToSR))
        wantRR = false;

    // Motion vectors are always supplied at render resolution (view.width x view.height);
    // NGX DLSS Ray Reconstruction requires MVLowRes even at 1:1 native DLAA.
    int createFlags =
        NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
        NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
        NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    if (params.autoExposure || !params.exposure)
        createFlags |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;

    if (g_featRenderW == params.renderWidth && g_featRenderH == params.renderHeight &&
        g_featDisplayW == params.displayWidth && g_featDisplayH == params.displayHeight &&
        g_featQuality == params.quality && g_featIsRR == wantRR &&
        g_featCreateFlags == createFlags &&
        (wantRR ? g_rrHandle != nullptr : g_srHandle != nullptr))
        return true;

    DestroyUpscaleFeatures();

    auto* vkCmd = reinterpret_cast<VkCommandBuffer>(cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer).integer);
    if (!vkCmd)
        return false;

    SetPresetHints();

    if (wantRR)
    {
        NVSDK_NGX_DLSSD_Create_Params rrCreate{};
        rrCreate.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
        rrCreate.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
        rrCreate.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
        rrCreate.InWidth = params.renderWidth;
        rrCreate.InHeight = params.renderHeight;
        rrCreate.InTargetWidth = params.displayWidth;
        rrCreate.InTargetHeight = params.displayHeight;
        rrCreate.InPerfQualityValue = MapQuality(params.quality);
        rrCreate.InFeatureCreateFlags = createFlags;

        const NVSDK_NGX_Result res = NGX_VULKAN_CREATE_DLSSD_EXT1(
            g_vkDevice, vkCmd, 1, 1, &g_rrHandle, g_params, &rrCreate);
        if (NVSDK_NGX_FAILED(res) || !g_rrHandle)
        {
            Msg("! [DLSS] Ray Reconstruction CreateFeature failed 0x%08x — falling back to DLSS SR", static_cast<u32>(res));
            g_rrHandle = nullptr;
            g_rrForcedFallbackToSR = true;
            wantRR = false;
        }
        else
        {
            Msg("* [DLSS] Ray Reconstruction feature created: %ux%u -> %ux%u (quality=%d)",
                params.renderWidth, params.renderHeight, params.displayWidth, params.displayHeight, params.quality);
        }
    }

    if (!wantRR)
    {
        NVSDK_NGX_DLSS_Create_Params create{};
        create.Feature.InWidth = params.renderWidth;
        create.Feature.InHeight = params.renderHeight;
        create.Feature.InTargetWidth = params.displayWidth;
        create.Feature.InTargetHeight = params.displayHeight;
        create.Feature.InPerfQualityValue = MapQuality(params.quality);
        create.InFeatureCreateFlags = createFlags;

        const NVSDK_NGX_Result res = NGX_VULKAN_CREATE_DLSS_EXT1(
            g_vkDevice, vkCmd, 1, 1, &g_srHandle, g_params, &create);
        if (NVSDK_NGX_FAILED(res) || !g_srHandle)
        {
            Msg("! [DLSS] Super Resolution CreateFeature failed 0x%08x", static_cast<u32>(res));
            g_srHandle = nullptr;
            return false;
        }
        Msg("* [DLSS] Super Resolution feature created: %ux%u -> %ux%u (quality=%d)",
            params.renderWidth, params.renderHeight, params.displayWidth, params.displayHeight, params.quality);
    }

    g_featRenderW = params.renderWidth;
    g_featRenderH = params.renderHeight;
    g_featDisplayW = params.displayWidth;
    g_featDisplayH = params.displayHeight;
    g_featQuality = params.quality;
    g_featCreateFlags = createFlags;
    g_featIsRR = wantRR;
    g_featJustCreated = true;
    return true;
}

bool EnsureFgFeature(nvrhi::ICommandList* cmd, const DLSSFrameGenEvalParams& params, u32 vkFormat)
{
    if (!g_ngxReady || !g_params || !g_fgAvailable || !cmd)
        return false;
    if (g_fgHandle &&
        g_fgDisplayW == params.displayWidth && g_fgDisplayH == params.displayHeight &&
        g_fgRenderW == params.renderWidth && g_fgRenderH == params.renderHeight &&
        g_fgFormat == vkFormat)
        return true;

    DestroyFgFeature();

    auto* vkCmd = reinterpret_cast<VkCommandBuffer>(cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer).integer);
    if (!vkCmd)
        return false;

    NVSDK_NGX_DLSSG_Create_Params create{};
    create.Width = params.displayWidth;
    create.Height = params.displayHeight;
    create.NativeBackbufferFormat = vkFormat;
    create.RenderWidth = params.renderWidth;
    create.RenderHeight = params.renderHeight;
    create.DynamicResolutionScaling = false;

    NVSDK_NGX_Parameter_SetUI(g_params, "Enable.OFA", 1);
    NVSDK_NGX_Parameter_SetUI(g_params, "DLSSG.EnableInterp", 1);

    const NVSDK_NGX_Result res = NGX_VK_CREATE_DLSSG(vkCmd, 1, 1, &g_fgHandle, g_params, &create);
    if (NVSDK_NGX_FAILED(res) || !g_fgHandle)
    {
        Msg("! [DLSS] Frame Generation CreateFeature failed 0x%08x", static_cast<u32>(res));
        g_fgHandle = nullptr;
        return false;
    }

    g_fgDisplayW = params.displayWidth;
    g_fgDisplayH = params.displayHeight;
    g_fgRenderW = params.renderWidth;
    g_fgRenderH = params.renderHeight;
    g_fgFormat = vkFormat;
    Msg("* [DLSS] Frame Generation feature created: %ux%u (render %ux%u)",
        g_fgDisplayW, g_fgDisplayH, g_fgRenderW, g_fgRenderH);
    return true;
}
} // namespace

void NgxDLSS_GetRequiredInstanceExtensions(xr_vector<const char*>& outExts)
{
    unsigned int instCount = 0, devCount = 0;
    const char** instExts = nullptr;
    const char** devExts = nullptr;
    if (NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_RequiredExtensions(&instCount, &instExts, &devCount, &devExts)))
    {
        for (unsigned int i = 0; i < instCount; ++i)
            outExts.push_back(instExts[i]);
    }
}

void NgxDLSS_GetRequiredDeviceExtensions(void* /*instance*/, void* /*physicalDevice*/, xr_vector<const char*>& outExts)
{
    unsigned int instCount = 0, devCount = 0;
    const char** instExts = nullptr;
    const char** devExts = nullptr;
    if (NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_RequiredExtensions(&instCount, &instExts, &devCount, &devExts)))
    {
        for (unsigned int i = 0; i < devCount; ++i)
            outExts.push_back(devExts[i]);
    }
    // DLSS Frame Generation uses NVIDIA Optical Flow when supported by the GPU/driver.
    outExts.push_back("VK_NV_optical_flow");
}

bool NgxDLSS_Initialize(const DLSSVulkanInitInfo& info)
{
    if (!info.instance || !info.physicalDevice || !info.device)
        return false;
    if (g_ngxReady)
        return g_dlssAvailable;

    g_vkDevice = reinterpret_cast<VkDevice>(info.device);
    const xr_string appData = ResolveNgxAppDataPath();
    g_appDataPathW = Utf8ToWide(appData);
    CollectDllSearchPaths();

    auto pfnGetInstProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(info.getInstanceProcAddr);
    auto pfnGetDevProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(info.getDeviceProcAddr);

    NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_Init(
        kNgxApplicationId,
        g_appDataPathW.c_str(),
        reinterpret_cast<VkInstance>(info.instance),
        reinterpret_cast<VkPhysicalDevice>(info.physicalDevice),
        g_vkDevice,
        pfnGetInstProc,
        pfnGetDevProc,
        g_searchPathPtrs.empty() ? nullptr : &g_featureInfo,
        NVSDK_NGX_Version_API);

    if (NVSDK_NGX_FAILED(res))
    {
        res = NVSDK_NGX_VULKAN_Init_with_ProjectID(
            kNgxProjectId,
            NVSDK_NGX_ENGINE_TYPE_CUSTOM,
            "1.6.0",
            g_appDataPathW.c_str(),
            reinterpret_cast<VkInstance>(info.instance),
            reinterpret_cast<VkPhysicalDevice>(info.physicalDevice),
            g_vkDevice,
            pfnGetInstProc,
            pfnGetDevProc,
            g_searchPathPtrs.empty() ? nullptr : &g_featureInfo,
            NVSDK_NGX_Version_API);
    }

    if (NVSDK_NGX_FAILED(res))
    {
        Msg("* [DLSS] NGX Vulkan init unavailable (0x%08x)", static_cast<u32>(res));
        g_vkDevice = VK_NULL_HANDLE;
        return false;
    }

    res = NVSDK_NGX_VULKAN_GetCapabilityParameters(&g_params);
    if (NVSDK_NGX_FAILED(res) || !g_params)
    {
        Msg("! [DLSS] NGX GetCapabilityParameters failed");
        NVSDK_NGX_VULKAN_Shutdown1(g_vkDevice);
        g_vkDevice = VK_NULL_HANDLE;
        return false;
    }

    int dlssSupported = 0, rrSupported = 0, fgSupported = 0;
    NVSDK_NGX_Parameter_GetI(g_params, NVSDK_NGX_Parameter_SuperSampling_Available, &dlssSupported);
    NVSDK_NGX_Parameter_GetI(g_params, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &rrSupported);
    NVSDK_NGX_Parameter_GetI(g_params, NVSDK_NGX_Parameter_FrameGeneration_Available, &fgSupported);
    if (!fgSupported)
        NVSDK_NGX_Parameter_GetI(g_params, NVSDK_NGX_Parameter_FrameInterpolation_Available, &fgSupported);

    g_dlssAvailable = dlssSupported != 0;
    g_rrAvailable = rrSupported != 0;
    g_fgAvailable = fgSupported != 0;
    g_ngxReady = true;

    Msg("* [DLSS] NGX Vulkan initialized: SR=%d RR=%d FG=%d (dllPaths=%u)",
        int(g_dlssAvailable), int(g_rrAvailable), int(g_fgAvailable), static_cast<u32>(g_searchPathPtrs.size()));
    return g_dlssAvailable;
}

void NgxDLSS_Shutdown()
{
    DestroyFgFeature();
    DestroyUpscaleFeatures();
    if (g_params || g_ngxReady)
        WaitGpuIdle();
    if (g_params)
    {
        NVSDK_NGX_VULKAN_DestroyParameters(g_params);
        g_params = nullptr;
    }
    if (g_ngxReady && g_vkDevice)
        NVSDK_NGX_VULKAN_Shutdown1(g_vkDevice);
    g_vkDevice = VK_NULL_HANDLE;
    g_ngxReady = false;
    g_dlssAvailable = g_rrAvailable = g_fgAvailable = false;
    g_rrForcedFallbackToSR = false;
}

void NgxDLSS_ReleaseFeatures()
{
    DestroyFgFeature();
    DestroyUpscaleFeatures();
    g_rrForcedFallbackToSR = false;
}

void NgxDLSS_ReleaseUpscale()
{
    DestroyUpscaleFeatures();
    g_rrForcedFallbackToSR = false;
}

void NgxDLSS_ReleaseFrameGen()
{
    DestroyFgFeature();
}

bool NgxDLSS_IsSupported(DLSSFeature feature)
{
    if (!g_ngxReady)
        return false;
    switch (feature)
    {
    case DLSSFeature::SuperResolution:   return g_dlssAvailable;
    case DLSSFeature::RayReconstruction: return g_rrAvailable && !g_rrForcedFallbackToSR;
    case DLSSFeature::FrameGeneration:   return g_fgAvailable;
    default:                             return false;
    }
}

bool NgxDLSS_EvaluateUpscale(nvrhi::ICommandList* cmd, const DLSSUpscaleEvalParams& params, bool* outUsedRR)
{
    if (outUsedRR)
        *outUsedRR = false;
    if (!g_ngxReady || !cmd || !params.color || !params.depth || !params.motionVectors || !params.output)
        return false;

    const bool hasGuides = params.diffuseAlbedo && params.specularAlbedo && params.normals;
    const bool wantRR = params.enableRR && hasGuides && g_rrAvailable && !g_rrForcedFallbackToSR;
    if (!EnsureUpscaleFeature(cmd, params, wantRR))
        return false;

    const bool reset = params.reset || g_featJustCreated;
    g_featJustCreated = false;

    // Transition all textures to the states NGX expects before invoking Vulkan directly
    cmd->setTextureState(params.color, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cmd->setTextureState(params.depth, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cmd->setTextureState(params.motionVectors, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cmd->setTextureState(params.output, nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess);
    if (params.exposure)
        cmd->setTextureState(params.exposure, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    if (g_featIsRR)
    {
        if (params.diffuseAlbedo) cmd->setTextureState(params.diffuseAlbedo, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        if (params.specularAlbedo) cmd->setTextureState(params.specularAlbedo, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        if (params.normals) cmd->setTextureState(params.normals, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        if (params.roughness) cmd->setTextureState(params.roughness, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        if (params.diffuseHitDistance) cmd->setTextureState(params.diffuseHitDistance, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        if (params.specularHitDistance) cmd->setTextureState(params.specularHitDistance, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    }
    cmd->commitBarriers();

    auto* vkCmd = reinterpret_cast<VkCommandBuffer>(cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer).integer);
    if (!vkCmd)
        return false;

    NVSDK_NGX_Resource_VK color{}, depth{}, mv{}, out{}, exposure{};
    if (!MakeResourceVK(params.color, false, color) ||
        !MakeResourceVK(params.depth, false, depth) ||
        !MakeResourceVK(params.motionVectors, false, mv) ||
        !MakeResourceVK(params.output, true, out))
        return false;
    const bool hasExposure = params.exposure && MakeResourceVK(params.exposure, false, exposure);

    bool ok = false;
    if (g_featIsRR && g_rrHandle)
    {
        NVSDK_NGX_Resource_VK diffAlb{}, specAlb{}, normals{}, diffHit{}, specHit{};
        if (MakeResourceVK(params.diffuseAlbedo, false, diffAlb) &&
            MakeResourceVK(params.specularAlbedo, false, specAlb) &&
            MakeResourceVK(params.normals, false, normals))
        {
            const bool hasDiffHit = params.diffuseHitDistance && MakeResourceVK(params.diffuseHitDistance, false, diffHit);
            const bool hasSpecHit = params.specularHitDistance && MakeResourceVK(params.specularHitDistance, false, specHit);

            NVSDK_NGX_VK_DLSSD_Eval_Params eval{};
            eval.pInColor = &color;
            eval.pInOutput = &out;
            eval.pInDepth = &depth;
            eval.pInMotionVectors = &mv;
            eval.pInDiffuseAlbedo = &diffAlb;
            eval.pInSpecularAlbedo = &specAlb;
            eval.pInNormals = &normals;
            // InRoughnessMode = Packed: roughness lives in normals.w, so point pInRoughness at normals
            eval.pInRoughness = &normals;
            if (hasDiffHit)
                eval.pInDiffuseHitDistance = &diffHit;
            if (hasSpecHit)
                eval.pInSpecularHitDistance = &specHit;
            eval.pInWorldToViewMatrix = const_cast<float*>(params.worldToView);
            eval.pInViewToClipMatrix = const_cast<float*>(params.viewToClip);
            eval.InJitterOffsetX = params.jitterX;
            eval.InJitterOffsetY = params.jitterY;
            eval.InRenderSubrectDimensions = { params.renderWidth, params.renderHeight };
            eval.InReset = reset ? 1 : 0;
            eval.InMVScaleX = static_cast<float>(params.renderWidth) * params.mvSign;
            eval.InMVScaleY = static_cast<float>(params.renderHeight) * params.mvSign;
            eval.InFrameTimeDeltaInMsec = params.frameTimeMs;
            eval.InPreExposure = 1.0f;
            eval.InExposureScale = 1.0f;
            if (hasExposure)
                eval.pInExposureTexture = &exposure;

            const NVSDK_NGX_Result res = NGX_VULKAN_EVALUATE_DLSSD_EXT(vkCmd, g_rrHandle, g_params, &eval);
            if (NVSDK_NGX_SUCCEED(res))
            {
                ok = true;
                if (outUsedRR)
                    *outUsedRR = true;
            }
            else
            {
                Msg("! [DLSS] Ray Reconstruction Evaluate failed 0x%08x — falling back to SR", static_cast<u32>(res));
                g_rrForcedFallbackToSR = true;
            }
        }
    }
    else if (g_srHandle)
    {
        NVSDK_NGX_VK_DLSS_Eval_Params eval{};
        eval.Feature.pInColor = &color;
        eval.Feature.pInOutput = &out;
        eval.Feature.InSharpness = params.sharpness;
        eval.pInDepth = &depth;
        eval.pInMotionVectors = &mv;
        eval.InJitterOffsetX = params.jitterX;
        eval.InJitterOffsetY = params.jitterY;
        eval.InRenderSubrectDimensions = { params.renderWidth, params.renderHeight };
        eval.InReset = reset ? 1 : 0;
        eval.InMVScaleX = static_cast<float>(params.renderWidth) * params.mvSign;
        eval.InMVScaleY = static_cast<float>(params.renderHeight) * params.mvSign;
        eval.InPreExposure = 1.0f;
        eval.InExposureScale = 1.0f;
        if (hasExposure)
            eval.pInExposureTexture = &exposure;

        const NVSDK_NGX_Result res = NGX_VULKAN_EVALUATE_DLSS_EXT(vkCmd, g_srHandle, g_params, &eval);
        if (NVSDK_NGX_SUCCEED(res))
            ok = true;
        else
            Msg("! [DLSS] Super Resolution Evaluate failed 0x%08x", static_cast<u32>(res));
    }

    cmd->clearState();
    return ok;
}

bool NgxDLSS_EvaluateFrameGen(nvrhi::ICommandList* cmd, const DLSSFrameGenEvalParams& params)
{
    if (!g_ngxReady || !g_fgAvailable || !cmd || !params.colorWithUI || !params.depth ||
        !params.motionVectors || !params.outputInterp || !params.outputReal)
        return false;

    const u32 vkFormat = static_cast<u32>(nvrhi::vulkan::convertFormat(params.colorWithUI->getDesc().format));
    if (!EnsureFgFeature(cmd, params, vkFormat))
        return false;

    // Copy colorWithUI -> outputReal first: NGX DLSSG treats pOutputRealFrame as optional
    // (only written for debug overlays) and does not populate it from pBackbuffer on its own.
    cmd->setTextureState(params.colorWithUI, nvrhi::AllSubresources, nvrhi::ResourceStates::CopySource);
    cmd->setTextureState(params.outputReal, nvrhi::AllSubresources, nvrhi::ResourceStates::CopyDest);
    cmd->commitBarriers();
    cmd->copyTexture(params.outputReal, nvrhi::TextureSlice(), params.colorWithUI, nvrhi::TextureSlice());

    cmd->setTextureState(params.colorWithUI, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cmd->setTextureState(params.depth, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cmd->setTextureState(params.motionVectors, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    if (params.hudlessColor)
        cmd->setTextureState(params.hudlessColor, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    cmd->setTextureState(params.outputInterp, nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess);
    cmd->setTextureState(params.outputReal, nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess);
    cmd->commitBarriers();

    NVSDK_NGX_Resource_VK color{}, depth{}, mv{}, hudless{}, interp{}, real{};
    if (!MakeResourceVK(params.colorWithUI, false, color) ||
        !MakeResourceVK(params.depth, false, depth) ||
        !MakeResourceVK(params.motionVectors, false, mv) ||
        !MakeResourceVK(params.outputInterp, true, interp) ||
        !MakeResourceVK(params.outputReal, true, real))
        return false;
    const bool hasHudless = params.hudlessColor && MakeResourceVK(params.hudlessColor, false, hudless);

    auto* vkCmd = reinterpret_cast<VkCommandBuffer>(cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer).integer);
    if (!vkCmd || !g_fgHandle)
        return false;

    NVSDK_NGX_Parameter_SetUI(g_params, "DLSSG.EnableInterp", 1);
    NVSDK_NGX_Parameter_SetI(g_params, "DLSSG.NumFrames", 1);
    NVSDK_NGX_Parameter_SetUI(g_params, "DLSSG.IsRecording", 1);

    NVSDK_NGX_VK_DLSSG_Eval_Params eval{};
    eval.pBackbuffer = &color;
    eval.pDepth = &depth;
    eval.pMVecs = &mv;
    if (hasHudless)
        eval.pHudless = &hudless;
    eval.pOutputInterpFrame = &interp;
    eval.pOutputRealFrame = &real;

    NVSDK_NGX_DLSSG_Opt_Eval_Params opt{};
    opt.multiFrameCount = 1;
    opt.multiFrameIndex = 1;
    CopyTo44(opt.cameraViewToClip, params.viewToClip);
    CopyTo44(opt.clipToCameraView, params.clipToView);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            opt.clipToLensClip[i][j] = (i == j) ? 1.0f : 0.0f;
    CopyTo44(opt.clipToPrevClip, params.clipToPrevClip);
    CopyTo44(opt.prevClipToClip, params.prevClipToClip);
    opt.jitterOffset[0] = params.jitterX;
    opt.jitterOffset[1] = params.jitterY;
    // Per nvsdk_ngx_params_dlssg.h: mvecScale normalizes MVs into [-1, 1] UV range.
    // Our motion vectors (prevUV - currUV) are already in normalized UV space!
    opt.mvecScale[0] = params.mvSign;
    opt.mvecScale[1] = params.mvSign;
    opt.cameraPos[0] = params.cameraPos[0];
    opt.cameraPos[1] = params.cameraPos[1];
    opt.cameraPos[2] = params.cameraPos[2];
    opt.cameraUp[0] = params.cameraUp[0];
    opt.cameraUp[1] = params.cameraUp[1];
    opt.cameraUp[2] = params.cameraUp[2];
    opt.cameraRight[0] = params.cameraRight[0];
    opt.cameraRight[1] = params.cameraRight[1];
    opt.cameraRight[2] = params.cameraRight[2];
    opt.cameraFwd[0] = params.cameraFwd[0];
    opt.cameraFwd[1] = params.cameraFwd[1];
    opt.cameraFwd[2] = params.cameraFwd[2];
    opt.cameraNear = params.cameraNear;
    opt.cameraFar = params.cameraFar;
    opt.cameraFOV = params.cameraFOV;
    opt.cameraAspectRatio = params.cameraAspect;
    {
        const auto fmt = params.colorWithUI->getDesc().format;
        opt.colorBuffersHDR =
            fmt == nvrhi::Format::RGBA16_FLOAT || fmt == nvrhi::Format::RGBA32_FLOAT ||
            fmt == nvrhi::Format::RGB32_FLOAT || fmt == nvrhi::Format::RG16_FLOAT;
    }
    opt.depthInverted = true;
    opt.cameraMotionIncluded = true;
    opt.reset = params.reset;
    opt.motionVectorsDilated = false;
    opt.mvecsSubrectSize = { params.renderWidth, params.renderHeight };
    opt.depthSubrectSize = { params.renderWidth, params.renderHeight };
    opt.backbufferSubrectSize = { params.displayWidth, params.displayHeight };
    if (hasHudless)
        opt.hudLessSubrectSize = { params.displayWidth, params.displayHeight };

    const NVSDK_NGX_Result res = NGX_VK_EVALUATE_DLSSG(vkCmd, g_fgHandle, g_params, &eval, &opt);
    cmd->clearState();
    if (NVSDK_NGX_FAILED(res))
    {
        Msg("! [DLSS] Frame Generation Evaluate failed 0x%08x", static_cast<u32>(res));
        return false;
    }
    return true;
}

} // namespace xray::render::fg

#else

namespace xray::render::fg
{
void NgxDLSS_GetRequiredInstanceExtensions(xr_vector<const char*>&) {}
void NgxDLSS_GetRequiredDeviceExtensions(void*, void*, xr_vector<const char*>&) {}
bool NgxDLSS_Initialize(const DLSSVulkanInitInfo&) { return false; }
void NgxDLSS_Shutdown() {}
void NgxDLSS_ReleaseFeatures() {}
void NgxDLSS_ReleaseUpscale() {}
void NgxDLSS_ReleaseFrameGen() {}
bool NgxDLSS_IsSupported(DLSSFeature) { return false; }
bool NgxDLSS_EvaluateUpscale(nvrhi::ICommandList*, const DLSSUpscaleEvalParams&, bool* outUsedRR)
{
    if (outUsedRR) *outUsedRR = false;
    return false;
}
bool NgxDLSS_EvaluateFrameGen(nvrhi::ICommandList*, const DLSSFrameGenEvalParams&) { return false; }
} // namespace xray::render::fg

#endif
