#include "stdafx.h"

#include "xrCore/Media/Image.hpp"
#include "xrEngine/xrImage_Resampler.h"

#include <DirectXTex.h>
#include <wincodec.h>

// As xrRenderDX11/dx11r_screenshot.cpp, of the screen of HW12.
namespace xray::render::RENDER_NAMESPACE
{
constexpr size_t GAMESAVE_SIZE = 128;

static void Write(pcstr folder, pcstr name, const void* data, size_t size)
{
    if (IWriter* file = folder ? FS.w_open(folder, name) : FS.w_open(name))
    {
        file->w(data, size);
        FS.w_close(file);
    }
}

void CRender::Screenshot(ScreenshotMode mode /*= SM_NORMAL*/, pcstr name /*= nullptr*/)
{
    Interface.Render(); // it has to be in the picture as well

    DirectX::ScratchImage image;
    if (!HW12.CaptureTexture(HW12.GetScreen(), image))
    {
        Log("! Failed to make a screenshot: couldn't capture the screen");
        return;
    }
    const DirectX::Image& screen = *image.GetImage(0, 0, 0);
    DirectX::Blob saved;

    switch (mode)
    {
    case IRender::SM_FOR_GAMESAVE:
    {
        DirectX::ScratchImage resized, compressed;
        if (SUCCEEDED(Resize(screen, GAMESAVE_SIZE, GAMESAVE_SIZE, DirectX::TEX_FILTER_BOX, resized)) &&
            SUCCEEDED(Compress(*resized.GetImage(0, 0, 0), DXGI_FORMAT_BC1_UNORM,
                DirectX::TEX_COMPRESS_DEFAULT | DirectX::TEX_COMPRESS_PARALLEL, 0.0f, compressed)) &&
            SUCCEEDED(SaveToDDSMemory(*compressed.GetImage(0, 0, 0), DirectX::DDS_FLAGS_FORCE_DX9_LEGACY, saved)))
        {
            Write(nullptr, name, saved.GetBufferPointer(), saved.GetBufferSize());
        }
        break;
    }
    case IRender::SM_NORMAL:
    {
        string64 time;
        string_path file_name;
        cpcstr level = g_pGameLevel ? g_pGameLevel->name().c_str() : "mainmenu";
        xr_sprintf(file_name, "ss_%s_%s_(%s).jpg", Core.UserName, timestamp(time), level);
        if (SUCCEEDED(SaveToWICMemory(screen, DirectX::WIC_FLAGS_NONE, GUID_ContainerFormatJpeg, saved)))
            Write("$screenshots$", file_name, saved.GetBufferPointer(), saved.GetBufferSize());

        if (strstr(Core.Params, "-ss_tga"))
        {
            xr_sprintf(file_name, "ssq_%s_%s_(%s).tga", Core.UserName, timestamp(time), level);
            if (SUCCEEDED(SaveToTGAMemory(screen, saved)))
                Write("$screenshots$", file_name, saved.GetBufferPointer(), saved.GetBufferSize());
        }
        break;
    }
    case IRender::SM_FOR_LEVELMAP:
    case IRender::SM_FOR_CUBEMAP:
    {
        VERIFY(name);
        string_path file_name;
        strconcat(file_name, name, ".tga");

        // Swap r and b, but don't kill alpha
        u32* pixels = reinterpret_cast<u32*>(screen.pixels);
        for (size_t i = 0; i < screen.width * screen.height; ++i)
        {
            const u32 p = pixels[i];
            pixels[i] = color_argb(color_get_A(p), color_get_B(p), color_get_G(p), color_get_R(p));
        }
        const u32 size = u32(screen.height);
        xr_vector<u32> square(size * size);
        imf_Process(square.data(), size, size, pixels, u32(screen.width), u32(screen.height), imf_lanczos3);
        if (IWriter* file = FS.w_open("$screenshots$", file_name))
        {
            XRay::Media::Image img{ size, size, square.data(), XRay::Media::ImageDataFormat::RGBA8 };
            img.SaveTGA(*file, true);
            FS.w_close(file);
        }
        break;
    }
    }
}
} // namespace xray::render::RENDER_NAMESPACE
