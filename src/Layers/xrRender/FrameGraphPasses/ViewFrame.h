#pragma once

#include "xrCore/xrCore.h"

namespace xray::render::fg::passes
{
struct ViewFrame
{
    Fmatrix view = Fidentity;
    Fmatrix project = Fidentity;
    Fmatrix unjitteredProject = Fidentity;
    Fmatrix viewProj = Fidentity;
    Fmatrix invViewProj = Fidentity;
    Fmatrix unjitteredViewProj = Fidentity;
    Fmatrix unjitteredInvViewProj = Fidentity;
    Fmatrix prevView = Fidentity;
    Fmatrix prevProject = Fidentity;
    Fmatrix prevViewProj = Fidentity;
    Fmatrix prevUnjitteredViewProj = Fidentity;
    Fvector cameraPos = {};
    float prevDetailTime = 0.0f;
    u32 frameIndex = 0;
    u32 width = 0;
    u32 height = 0;
    // Render size above is the internal resolution; display size is the presented one (when any upscaler is active).
    u32 displayWidth = 0;
    u32 displayHeight = 0;
    float jitterX = 0.0f; // projection jitter, render pixels, screen y-down (0 when native / no upscaler)
    float jitterY = 0.0f;
    float jitterDeltaPx = 0.0f; // frame-to-frame render-pixel jitter delta (0 when native / no upscaler)
    bool jitterActive = false;  // projection jitter active (either native TAA or an external upscaler)
    bool taaActive = false;     // native TAA active (decoupled from upscalers)
    bool upscaled = false;
    bool hasPrevFrameData = false;
};
}
