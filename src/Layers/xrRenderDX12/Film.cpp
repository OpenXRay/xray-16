#include "stdafx.h"
#include "Film.h"

#include "xrEngine/tntQAVI.h"
#include "xrEngine/xrTheora_Surface.h"

namespace xray::render::RENDER_NAMESPACE
{
void fix_texture_name(pstr fn);

CFilm::CFilm(CTexture& texture) : m_texture(texture)
{
    m_shown = u32(-1);
    m_color.set(0.f, 0.f, 0.f);
}

ref_texture CFilm::Find(const shared_str& name)
{
    string_path file_name, path;
    xr_strcpy(file_name, name.size() ? name.c_str() : "");
    fix_texture_name(file_name);
    ref_texture texture;
    for (cpcstr extension : { ".ogm", ".avi", ".seq" }) // as CTexture::Load
        if (!texture && FS.exist(path, "$game_textures$", file_name, extension))
            texture.create(file_name);
    return texture;
}

void CFilm::AddPicture(const shared_str& name)
{
    xr_unique_ptr<CTextureFile> file = xr_make_unique<CTextureFile>();
    if (!file->Open(name, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION))
    {
        Msg("! DX12: the texture %s cannot be read", name.c_str());
        return;
    }
    const CTextureFile& first = m_files.empty() ? *file : *m_files.front();
    if (file->count != first.count || file->levels[0].format != first.levels[0].format ||
        file->levels[0].width != first.levels[0].width || file->levels[0].height != first.levels[0].height)
    {
        Msg("! DX12: %s is left out of %s: it is not as large as the first picture there, or packed in another way",
            name.c_str(), m_texture.cName.c_str());
        return;
    }
    m_files.push_back(std::move(file));
}

// Half as wide and half as high, each pixel is the mean of four. All the numbers of a colour are worked on at once;
// one mean is rounded down and the next one up, or every level would be darker than the last one.
static void Shrink(const DirectX::Image& from, const DirectX::Image& to)
{
    const auto mean_below = [](u32 a, u32 b) { return (a & b) + (((a ^ b) & 0xfefefefe) >> 1); };
    const auto mean_above = [](u32 a, u32 b) { return (a | b) - (((a ^ b) & 0xfefefefe) >> 1); };
    for (size_t y = 0; y < to.height; ++y)
    {
        const u32* upper = reinterpret_cast<const u32*>(from.pixels + _min(y * 2, from.height - 1) * from.rowPitch);
        const u32* lower = reinterpret_cast<const u32*>(from.pixels + _min(y * 2 + 1, from.height - 1) * from.rowPitch);
        u32* pixels = reinterpret_cast<u32*>(to.pixels + y * to.rowPitch);
        for (size_t x = 0; x < to.width; ++x)
        {
            const size_t left = _min(x * 2, from.width - 1), right = _min(x * 2 + 1, from.width - 1);
            pixels[x] = mean_above(mean_below(upper[left], upper[right]), mean_below(lower[left], lower[right]));
        }
    }
}

// As CTexture::apply_theora and apply_avi, but with smaller levels: without them the picture would flicker from afar.
bool CFilm::Decode()
{
    CTheoraSurface* video = m_texture.pTheora;
    CAviPlayerCustom* avi = m_texture.pAVI;
    u8* pixels = nullptr;
    if (video)
    {
        if (!video->Update(m_texture.m_play_time != u32(-1) ? m_texture.m_play_time : Device.dwTimeContinual))
            return false;
    }
    else if (!avi || !avi->GetFrame(&pixels))
        return false;

    if (!m_pixels.GetImageCount() &&
        FAILED(m_pixels.Initialize2D(DXGI_FORMAT_B8G8R8A8_UNORM, video ? video->Width(false) : avi->m_dwWidth,
            video ? video->Height(false) : avi->m_dwHeight, 1, 0)))
        return false;
    const DirectX::Image* levels = m_pixels.GetImages();
    if (video)
    {
        // it may be smaller than the picture: then its edges go on there, or the smaller levels would get dark ones
        const size_t whole = levels[0].width, width = video->Width(true), height = video->Height(true);
        u32* rows = reinterpret_cast<u32*>(levels[0].pixels);
        int end = 0;
        video->DecompressFrame(rows, u32(whole - width), end);
        for (size_t y = 0; y < height; ++y)
            std::fill(rows + y * whole + width, rows + (y + 1) * whole, rows[y * whole + width - 1]);
        for (size_t y = height; y < levels[0].height; ++y)
            CopyMemory(rows + y * whole, rows + (height - 1) * whole, levels[0].rowPitch);
    }
    else
        CopyMemory(levels[0].pixels, pixels, levels[0].slicePitch);
    for (size_t i = 1; i < m_pixels.GetImageCount(); ++i)
        Shrink(levels[i - 1], levels[i]);
    const u32 mean = *reinterpret_cast<const u32*>(levels[m_pixels.GetImageCount() - 1].pixels);
    m_color.set(color_get_R(mean) / 255.f, color_get_G(mean) / 255.f, color_get_B(mean) / 255.f);
    return true;
}

void CFilm::SetPicture(const DirectX::Image* levels, u32 count)
{
    if (m_picture)
        HW12.FillTexture(levels, count, HW12.GetTemporary(), m_picture.Get());
    else
        HW12.CreateTexture(levels, count, 1, HW12.GetTemporary(), m_picture);
}

ID3D12Resource* CFilm::Update()
{
    if (m_files.empty())
    {
        if (Decode())
            SetPicture(m_pixels.GetImages(), u32(m_pixels.GetImageCount()));
        return m_picture.Get();
    }
    // as CTexture::apply_seq
    const u32 count = u32(m_files.size());
    u32 number = Device.dwTimeContinual / m_texture.seqMSPF % (m_texture.flags.seqCycles ? count * 2 : count);
    if (number >= count)
        number = count * 2 - 1 - number;
    if (number != m_shown)
    {
        m_shown = number;
        const CTextureFile& file = *m_files[number];
        SetPicture(file.levels, file.count);
        CTextureFile::GetColor(file.levels[file.count - 1], m_color);
    }
    return m_picture.Get();
}
} // namespace xray::render::RENDER_NAMESPACE
