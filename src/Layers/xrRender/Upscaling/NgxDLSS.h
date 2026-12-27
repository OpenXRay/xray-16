#pragma once

#include "xrCore/xrCore.h"
#include <nvrhi/nvrhi.h>

namespace xray::render::fg
{
enum class DLSSFeature : u8
{
    SuperResolution = 0,
    RayReconstruction = 1,
    FrameGeneration = 2,
};

struct DLSSVulkanInitInfo
{
    void* instance = nullptr;
    void* physicalDevice = nullptr;
    void* device = nullptr;
    void* getInstanceProcAddr = nullptr;
    void* getDeviceProcAddr = nullptr;
};

struct DLSSUpscaleEvalParams
{
    nvrhi::ITexture* color = nullptr;
    nvrhi::ITexture* depth = nullptr;
    nvrhi::ITexture* motionVectors = nullptr;
    nvrhi::ITexture* output = nullptr;
    nvrhi::ITexture* exposure = nullptr;

    // Optional Ray Reconstruction guide buffers (all at render resolution)
    nvrhi::ITexture* diffuseAlbedo = nullptr;
    nvrhi::ITexture* specularAlbedo = nullptr;
    nvrhi::ITexture* normals = nullptr;
    nvrhi::ITexture* roughness = nullptr;
    nvrhi::ITexture* diffuseHitDistance = nullptr;
    nvrhi::ITexture* specularHitDistance = nullptr;

    u32 renderWidth = 0;
    u32 renderHeight = 0;
    u32 displayWidth = 0;
    u32 displayHeight = 0;
    int quality = 3; // UpscalerQuality
    float jitterX = 0.0f;
    float jitterY = 0.0f;
    float mvSign = 1.0f;
    float sharpness = 0.0f;
    float frameTimeMs = 16.667f;
    bool reset = false;
    bool enableRR = false;
    bool autoExposure = true;

    float worldToView[16] = {};
    float viewToClip[16] = {};
};

struct DLSSFrameGenEvalParams
{
    nvrhi::ITexture* colorWithUI = nullptr;
    nvrhi::ITexture* hudlessColor = nullptr;
    nvrhi::ITexture* depth = nullptr;
    nvrhi::ITexture* motionVectors = nullptr;
    nvrhi::ITexture* outputInterp = nullptr;
    nvrhi::ITexture* outputReal = nullptr;

    u32 renderWidth = 0;
    u32 renderHeight = 0;
    u32 displayWidth = 0;
    u32 displayHeight = 0;
    float jitterX = 0.0f;
    float jitterY = 0.0f;
    float mvSign = 1.0f;
    bool reset = false;

    float viewToClip[16] = {};
    float clipToView[16] = {};
    float clipToPrevClip[16] = {};
    float prevClipToClip[16] = {};
    float cameraPos[3] = {};
    float cameraUp[3] = {};
    float cameraRight[3] = {};
    float cameraFwd[3] = {};
    float cameraNear = 0.001f;
    float cameraFar = 1000.0f;
    float cameraFOV = 1.0f;
    float cameraAspect = 16.0f / 9.0f;
};

void NgxDLSS_GetRequiredInstanceExtensions(xr_vector<const char*>& outExts);
void NgxDLSS_GetRequiredDeviceExtensions(void* instance, void* physicalDevice, xr_vector<const char*>& outExts);
bool NgxDLSS_Initialize(const DLSSVulkanInitInfo& info);
void NgxDLSS_Shutdown();
void NgxDLSS_ReleaseFeatures();
void NgxDLSS_ReleaseUpscale();
void NgxDLSS_ReleaseFrameGen();

bool NgxDLSS_IsSupported(DLSSFeature feature);
bool NgxDLSS_EvaluateUpscale(nvrhi::ICommandList* cmd, const DLSSUpscaleEvalParams& params, bool* outUsedRR = nullptr);
bool NgxDLSS_EvaluateFrameGen(nvrhi::ICommandList* cmd, const DLSSFrameGenEvalParams& params);
}
