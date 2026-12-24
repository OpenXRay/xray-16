#pragma once

#include "Layers/xrRender/HWCaps.h"
#include "Layers/xrRender/stats_manager.h"

#include "HostDevice.h"

#include <SDL.h>

namespace xray::render::RENDER_NAMESPACE
{
// CHW of R5, instead of dx11HW.h: what the shared code knows of the GPU and of the window. HW12 does the work.
class CHW
{
public:
    void CreateD3D();
    void DestroyD3D();

    void CreateDevice(SDL_Window* sdlWnd);
    void DestroyDevice();

    void Reset();

    void SetPrimaryAttributes(u32& windowFlags);

    std::pair<u32, u32> GetSurfaceSize() const;
    DeviceState GetDeviceState();

public:
    void BeginScene();
    void EndScene();
    void Present();

public:
    CHostContext* get_context(u32 context_id)
    {
        VERIFY(context_id < R__NUM_CONTEXTS);
        return &m_contexts[context_id];
    }

public:
    static constexpr auto IMM_CTX_ID = R__NUM_PARALLEL_CONTEXTS;

    CHWCaps Caps;

    CHostDevice* pDevice = nullptr; // not nullptr while there is a device

    IDXGIFactory1* m_pFactory = nullptr;
    IDXGIAdapter1* m_pAdapter = nullptr;

    u32 m_SceneWidth = 0; // of the scene: the window, or less
    u32 m_SceneHeight = 0;

    // What the shaders of the game are compiled for, not what the GPU can do.
    static constexpr D3D_FEATURE_LEVEL FeatureLevel = D3D_FEATURE_LEVEL_11_1;
    static constexpr bool DoublePrecisionFloatShaderOps = false;
    static constexpr bool SAD4ShaderInstructions = false;
    static constexpr bool ExtendedDoublesShaderInstructions = false;
    static constexpr auto D3DCompile = &::D3DCompile;

    stats_manager stats_manager;

private:
    void UpdateSize();

    DXGI_SWAP_CHAIN_DESC m_ChainDesc{};
    CHostDevice m_device;
    CHostContext m_contexts[R__NUM_CONTEXTS];
};

extern ECORE_API CHW HW;
} // namespace xray::render::RENDER_NAMESPACE
