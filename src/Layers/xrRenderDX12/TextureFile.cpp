#include "stdafx.h"
#include "TextureFile.h"

namespace xray::render::RENDER_NAMESPACE
{
void fix_texture_name(pstr fn);
int get_texture_load_lod(LPCSTR fn);

CTextureFile::CTextureFile()
{
    count = 0;
    m_reader = nullptr;
}

CTextureFile::~CTextureFile()
{
    if (m_reader)
        FS.r_close(m_reader);
}

bool CTextureFile::Open(const shared_str& name, u32 max_size)
{
    VERIFY(!m_reader);
    string_path path, file_name;
    xr_strcpy(file_name, name.c_str());
    fix_texture_name(file_name);
    if (!FS.exist(path, "$game_textures$", file_name, ".dds") && !FS.exist(path, "$level$", file_name, ".dds") &&
        !FS.exist(path, "$game_saves$", file_name, ".dds"))
        return false;
    m_reader = FS.r_open(path);
    const u8* data = (const u8*)m_reader->pointer();
    const size_t size = m_reader->length();
    DirectX::TexMetadata about;
    if (FAILED(DirectX::GetMetadataFromDDSMemory(data, size, DirectX::DDS_FLAGS_NONE, about)) || about.arraySize != 1 ||
        about.mipLevels > 16)
        return false;
    const int finest = get_texture_load_lod(path); // the levels before it are left out, if any other is there

    if (DirectX::IsCompressed(about.format))
    {
        // as it lies in the file, from the smallest level at its end to the first one that is small enough
        size_t end = size;
        for (int i = int(about.mipLevels) - 1; i >= 0; --i)
        {
            DirectX::Image level = {};
            level.width = _max(size_t(1), about.width >> i);
            level.height = _max(size_t(1), about.height >> i);
            level.format = about.format;
            if (FAILED(DirectX::ComputePitch(level.format, level.width, level.height, level.rowPitch,
                level.slicePitch)) ||
                level.slicePitch > end)
                return false;
            end -= level.slicePitch;
            level.pixels = const_cast<u8*>(data + end);
            const bool whole =
                level.width % 4 == 0 && level.height % 4 == 0; // the first level must be, the GPU wants it so
            if (count && (i < finest || !whole || level.width > max_size || level.height > max_size))
                break;
            if (!whole)
                continue;
            for (u32 k = count++; k; --k)
                levels[k] = levels[k - 1];
            levels[0] = level;
        }
        return count > 0;
    }

    if (FAILED(DirectX::LoadFromDDSMemory(data, size, DirectX::DDS_FLAGS_NONE, nullptr, m_plain)))
        return false;
    for (size_t i = 0; i < about.mipLevels; ++i)
    {
        const DirectX::Image& level = *m_plain.GetImage(i, 0, 0);
        if (i + 1 == about.mipLevels || (int(i) >= finest && level.width <= max_size && level.height <= max_size))
            levels[count++] = level;
    }
    return true;
}

CTexture* CTextureFile::GetTexture(const SPass& pass, pcstr constant)
{
    const ref_constant place = pass.constants ? pass.constants->get(constant) : ref_constant();
    for (u32 i = 0; place && pass.T && i < pass.T->size(); ++i)
        if ((*pass.T)[i].first == place->samp.index && (*pass.T)[i].second)
            return (*pass.T)[i].second._get();
    return nullptr;
}

shared_str CTextureFile::GetName(const SPass& pass, pcstr constant)
{
    const CTexture* texture = GetTexture(pass, constant);
    return texture ? texture->cName : shared_str();
}

HRESULT CTextureFile::Unpack(const DirectX::Image& image, DirectX::ScratchImage& plain)
{
    if (DirectX::IsCompressed(image.format))
        return DirectX::Decompress(image, DXGI_FORMAT_R8G8B8A8_UNORM, plain);
    if (image.format == DXGI_FORMAT_R8G8B8A8_UNORM)
        return plain.InitializeFromImage(image);
    return DirectX::Convert(image, DXGI_FORMAT_R8G8B8A8_UNORM, DirectX::TEX_FILTER_DEFAULT,
        DirectX::TEX_THRESHOLD_DEFAULT, plain);
}

bool CTextureFile::GetColor(const DirectX::Image& image, Fvector& color)
{
    DirectX::ScratchImage plain;
    if (FAILED(Unpack(image, plain)))
        return false;
    const DirectX::Image& pixels = *plain.GetImage(0, 0, 0);
    color.set(0.f, 0.f, 0.f);
    for (size_t y = 0; y < pixels.height; ++y)
        for (size_t x = 0; x < pixels.width; ++x)
        {
            const u8* pixel = pixels.pixels + y * pixels.rowPitch + x * 4;
            color.add(Fvector().set(pixel[0], pixel[1], pixel[2]));
        }
    color.div(255.f * float(pixels.width * pixels.height));
    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
