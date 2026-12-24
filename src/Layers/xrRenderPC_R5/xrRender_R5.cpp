#include "stdafx.h"

#include "Layers/xrRender/dxRenderFactory.h"
#include "Layers/xrRender/dxUIRender.h"
#include "Layers/xrRender/dxDebugRender.h"
#include "Layers/xrRender/D3DUtils.h"

#include "Include/xrRender/xrRender.h"
#include "xrEngine/XR_IOConsole.h"

namespace xray::render::RENDER_NAMESPACE
{
constexpr pcstr RENDERER_R5_MODE = "renderer_r5"; // id 7

class R5RendererModule final : public RendererModule
{
    xr_vector<std::pair<pcstr, int>> modes;

    // DirectX 12, and a GPU that traces rays from compute shaders.
    static bool IsSupported()
    {
        ZoneScoped;

        // the renderer is linked with d3d12.dll, but loads it only when it is used
        const auto library = XRay::LoadModule("d3d12");
        const auto compiler = XRay::LoadModule("dxcompiler"); // of the shaders, it lies beside the game
        if (!library->IsLoaded() || !compiler->IsLoaded())
            return false;

        CHW12::ComPtr<IDXGIFactory1> factory;
        CHW12::ComPtr<IDXGIAdapter1> adapter;
        CHW12::ComPtr<ID3D12Device> device;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapters1(0, &adapter)) ||
            FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            return false;

        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
            options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
    }

public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        // don't duplicate
        if (modes.empty() && IsSupported())
            modes.emplace_back(RENDERER_R5_MODE, 7);
        return modes;
    }

    bool CheckGameRequirements() override
    {
        // if the chosen renderer cannot run, the engine takes any other one: this one has to be asked for
        if (xr_strcmp(Console->GetString("renderer"), RENDERER_R5_MODE) != 0)
            return false;
        // its own shaders include some of those of R3
        if (!FS.exist("$game_shaders$", RImplementation.getShaderPath()) || !FS.exist("$game_shaders$", "r5" DELIMITER))
        {
            Log("~ No shaders found for xrRender_R5");
            return false;
        }
        return true;
    }

    void SetupEnv(pcstr /*mode*/) override
    {
        ZoneScoped;

        ps_r2_sun_static = false;
        ps_r2_advanced_pp = true;

        GEnv.Render = &RImplementation;
        GEnv.RenderFactory = &RenderFactoryImpl;
        GEnv.DU = &DUImpl;
        GEnv.UIRender = &UIRenderImpl;
#ifdef DEBUG
        GEnv.DRender = &DebugRenderImpl;
        rdebug_render->Register();
#endif
        xrRender_initconsole();
        r5_initconsole();
    }

    void ClearEnv() override
    {
        modes.clear();

        if (GEnv.Render == &RImplementation)
        {
            GEnv.Render = nullptr;
            GEnv.RenderFactory = nullptr;
            GEnv.DU = nullptr;
            GEnv.UIRender = nullptr;
            GEnv.DRender = nullptr;
#ifdef DEBUG
            rdebug_render->Unregister();
#endif
        }
    }
} static s_r5_module;

RendererModule* GetRendererModule()
{
    return &s_r5_module;
}
} // namespace xray::render::RENDER_NAMESPACE
