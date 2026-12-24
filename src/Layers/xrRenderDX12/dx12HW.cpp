#include "stdafx.h"
#include "HW12.h"

#include <SDL_syswm.h>

#pragma comment(lib, "dxgi.lib")

namespace xray::render::RENDER_NAMESPACE
{
CHW HW;

// Instead of dx11HWCaps.cpp. These are the answers of any GPU that this renderer can run on.
void CHWCaps::Update()
{
    geometry_profile = "vs_5_0";
    geometry_major = 5;
    geometry_minor = 0;
    geometry.dwRegisters = 256;
    geometry.dwInstructions = 256;
    geometry.bVTF = TRUE;
    geometry.dwClipPlanes = 6;
    geometry.dwVertexCache = 24;

    raster_profile = "ps_5_0";
    raster_major = 5;
    raster_minor = 0;
    raster.dwInstructions = 256;
    raster.dwStages = 15; // 16 do not fit into the field
    raster.dwMRT_count = 4;
    raster.b_MRT_mixdepth = TRUE;
    raster.bNonPow2 = TRUE;
    raster.bCubemap = TRUE;

    bStencil = TRUE;
    bScissor = TRUE;
    soInc = D3DSTENCILOP_INCRSAT;
    soDec = D3DSTENCILOP_DECRSAT;
    dwMaxStencilValue = 255;

    iGPUNum = 1;
}

void CHW::CreateD3D()
{
    R_CHK(CreateDXGIFactory1(IID_PPV_ARGS(&m_pFactory)));
    // the exported NvOptimusEnablement and its like put the fast one first
    R_CHK(m_pFactory->EnumAdapters1(0, &m_pAdapter));
}

void CHW::DestroyD3D()
{
    _RELEASE(m_pAdapter);
    _RELEASE(m_pFactory);
}

void CHW::CreateDevice(SDL_Window* sdlWnd)
{
    ZoneScoped;

    CreateD3D();

    DXGI_ADAPTER_DESC1 adapter{};
    R_CHK(m_pAdapter->GetDesc1(&adapter));
    Msg("* GPU [vendor:%X]-[device:%X]: %S", adapter.VendorId, adapter.DeviceId, adapter.Description);
    Caps.id_vendor = adapter.VendorId;
    Caps.id_device = adapter.DeviceId;
    Caps.fTarget = D3DFMT_A8R8G8B8;
    Caps.fDepth = D3DFMT_D24S8;

    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    R_ASSERT2(SDL_GetWindowWMInfo(sdlWnd, &info), SDL_GetError());

    m_ChainDesc.BufferDesc.Width = Device.dwWidth;
    m_ChainDesc.BufferDesc.Height = Device.dwHeight;
    m_ChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    m_ChainDesc.OutputWindow = info.info.win.window;
    CHECK_OR_EXIT(HW12.CreateDevice() && HW12.CreateSwapChain(m_ChainDesc),
        "The renderer R5 needs DirectX 12 with ray tracing (DXR 1.1). Please start the game with another one.");
    pDevice = &m_device;
    UpdateSize();

    Msg("*   Texture memory: %d M", adapter.DedicatedVideoMemory / (1024 * 1024));
}

void CHW::DestroyDevice()
{
    pDevice = nullptr;
    HW12.DestroyDevice();
    DestroyD3D();
}

void CHW::Reset()
{
    ZoneScoped;

    m_ChainDesc.BufferDesc.Width = Device.dwWidth;
    m_ChainDesc.BufferDesc.Height = Device.dwHeight;
    CHECK_OR_EXIT(HW12.ResizeSwapChain(Device.dwWidth, Device.dwHeight),
        "DirectX 12 could not resize the window, see the log.");
    UpdateSize();
}

void CHW::UpdateSize()
{
    const DXGI_MODE_DESC& window = m_ChainDesc.BufferDesc;
    CHECK_OR_EXIT(HW12.CreateScreen(window.Width, window.Height),
        "DirectX 12 could not prepare the screen, see the log.");
    m_SceneWidth = window.Width;
    m_SceneHeight = window.Height;
    if (m_SceneHeight > u32(ps_r5_scene_height)) // CPostProcess makes the window full again
    {
        m_SceneWidth = (m_SceneWidth * ps_r5_scene_height / m_SceneHeight + 1) / 2 * 2;
        m_SceneHeight = ps_r5_scene_height / 2 * 2;
    }
}

void CHW::SetPrimaryAttributes(u32& /*windowFlags*/) {}

std::pair<u32, u32> CHW::GetSurfaceSize() const
{
    return { m_ChainDesc.BufferDesc.Width, m_ChainDesc.BufferDesc.Height };
}

DeviceState CHW::GetDeviceState()
{
    return DeviceState::Normal;
}

void CHW::BeginScene() {}
void CHW::EndScene() {}

void CHW::Present()
{
    HW12.Present();
}
} // namespace xray::render::RENDER_NAMESPACE
