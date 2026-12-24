#pragma once

#include <DirectXTex.h>

namespace xray::render::RENDER_NAMESPACE
{
// A texture of the game as its file has it, for HW12: the levels that are not wider or higher than asked, nor finer
// than texture_lod wants them, packed as they are. They live as long as this does.
class CTextureFile
{
public:
    CTextureFile();
    ~CTextureFile();

    // The name as the shaders and the particles give it, with an extension or without.
    bool Open(const shared_str& name, u32 max_size);

    static HRESULT Unpack(const DirectX::Image& image, DirectX::ScratchImage& plain);
    // Of the image on the average, the smallest level will do. False if it cannot be unpacked, the colour stays then.
    static bool GetColor(const DirectX::Image& image, Fvector& color);
    // Which texture a shader of DX11 reads there, as s_base; nullptr or empty if there is none.
    static CTexture* GetTexture(const SPass& pass, pcstr constant);
    static shared_str GetName(const SPass& pass, pcstr constant);

    DirectX::Image levels[16];
    u32 count;

private:
    CTextureFile(const CTextureFile&);
    void operator=(const CTextureFile&);

    IReader* m_reader;
    DirectX::ScratchImage m_plain; // if it was not packed
};
} // namespace xray::render::RENDER_NAMESPACE
