#pragma once

#include "xrCore/xr_types.h"
#include <algorithm>

namespace xray::render::fg
{
class RenderDevice;

enum class UpscalerBackend : u8
{
    Off = 0,
    Auto = 1,
    DLSS = 2,
    MetalFX = 3,
    FSR = 4, // Reserved for future AMD FidelityFX Super Resolution
};

enum class UpscalerQuality : u8
{
    UltraPerformance = 0, // 3.0x
    Performance = 1,      // 2.0x
    Balanced = 2,         // 1.724x (~0.58)
    Quality = 3,          // 1.5x (~0.67)
    Native = 4,           // 1.0x (DLAA / Native AA)
};

enum class RTDenoiserBackend : u8
{
    SVGF = 0,
    DLSS_RR = 1,
    MetalFX = 2,
};

inline float UpscalerScaleForQuality(int quality)
{
    switch (std::clamp(quality, 0, 4))
    {
    case int(UpscalerQuality::UltraPerformance): return 3.0f;
    case int(UpscalerQuality::Performance):      return 2.0f;
    case int(UpscalerQuality::Balanced):         return 1.7241379f;
    case int(UpscalerQuality::Quality):          return 1.5f;
    case int(UpscalerQuality::Native):           return 1.0f;
    default:                                     return 1.5f;
    }
}

inline const char* UpscalerBackendName(UpscalerBackend backend)
{
    switch (backend)
    {
    case UpscalerBackend::Off:     return "Off";
    case UpscalerBackend::Auto:    return "Auto";
    case UpscalerBackend::DLSS:    return "DLSS";
    case UpscalerBackend::MetalFX: return "MetalFX";
    case UpscalerBackend::FSR:     return "FSR";
    default:                       return "Off";
    }
}

inline const char* RTDenoiserBackendName(RTDenoiserBackend backend)
{
    switch (backend)
    {
    case RTDenoiserBackend::SVGF:    return "SVGF";
    case RTDenoiserBackend::DLSS_RR: return "DLSS-RR";
    case RTDenoiserBackend::MetalFX: return "MetalFX";
    default:                         return "SVGF";
    }
}
}
