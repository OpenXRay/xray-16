#pragma once

#include "HW12.h"
#include "TextureFile.h"

namespace xray::render::RENDER_NAMESPACE
{
// What plays in a CTexture: a video, .ogm or .avi, or pictures that follow each other, .seq. All that show it, the
// interface, the walls and the rays, share one picture. The next one is copied into it, so their descriptors stay.
class CFilm
{
public:
    explicit CFilm(CTexture& texture);

    // One more of a .seq.
    void AddPicture(const shared_str& name);
    // Brings the picture to this moment and gives it back, it is always the same one; nullptr if the film has not begun
    // yet. Only who draws it calls this, or what nobody sees would be decoded as well. The list has to be open.
    ID3D12Resource* Update();
    const Fvector& GetColor() const { return m_color; } // of the picture on the average

    // The texture of this name if something plays in it, or else an empty one. Who keeps a descriptor of its picture
    // has to keep this as well: the film ends with its texture.
    static ref_texture Find(const shared_str& name);

private:
    bool Decode(); // the next picture of a video into m_pixels, false if it is not time for it
    void SetPicture(const DirectX::Image* levels, u32 count);

    CTexture& m_texture; // the one with the player, it owns this
    xr_vector<xr_unique_ptr<CTextureFile>> m_files; // of a .seq, all of the same size
    u32 m_shown; // which of them
    DirectX::ScratchImage m_pixels; // of a video, with all the smaller levels
    CHW12::ComPtr<ID3D12Resource> m_picture;
    Fvector m_color;
};
} // namespace xray::render::RENDER_NAMESPACE
