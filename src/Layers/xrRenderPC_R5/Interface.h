#pragma once

#include "Layers/xrRenderDX12/HW12.h"
#include "Layers/xrRenderDX12/Pictures.h"
#include "Layers/xrRender/FVF.h"

namespace xray::render::RENDER_NAMESPACE
{
class CTexture;

// What lies over the picture, drawn by HW12 straight into the screen: the menu, the indicators, the letters, the
// console, the loading screen, the windows of the editor. It is collected in the order that the game draws it in, until
// somebody needs the screen: the end of the frame, or a screenshot.
class CInterface
{
public:
    // Where it goes. The menu has two windows of its own, the second one bends the first: AddMenu.
    enum ETarget
    {
        SCREEN,
        MENU,
        BEND,
        TARGETS
    };

    CInterface();

    void Create();
    void Destroy();

    // Over all that was added before. If it lies in the world, as tracers do, what stands before it hides it.
    void Add(const SHostDraw& draw);
    void Add(const ImDrawData& data);
    // The menu, with what is in its two windows, over the screen. All that comes after it goes there again.
    void AddMenu();
    // Of all that is added from now on.
    void SetTarget(ETarget target);
    void Render();

    // How a pass of DX11 mixes with what is there.
    static D3D11_RENDER_TARGET_BLEND_DESC GetBlend(const SPass& pass);

private:
    template <class T>
    using ComPtr = CHW12::ComPtr<T>;

    enum
    {
        PASS_SET,
        PASS_OVER,
        PASS_ADD,
        PASS_ALPHA_ADD,
        PASS_MUL,
        PASS_MUL_2X,
        PASS_LINES,
        PASS_MENU,
        PASSES
    };
    // How it is drawn, as in interface.h.
    enum
    {
        LETTERS = 1,
        INVERTED = 2,
        FADED = 4,
        PLAIN = 8,
        FILM = 16,
        CLAMPED = 32,
        BENT = 64,
        DOUBLED = 128,
        FOURFOLD = 256,
        IN_WORLD = 512
    };
    enum
    {
        WINDOWS = 2,
        FILMS = 32,
        FILM_VIEWS = CHW12::FRAMES + 1,
        FIRST_DEPTH = WINDOWS + FILMS * FILM_VIEWS,
        FIRST_PICTURE = FIRST_DEPTH + CHW12::FRAMES,
        MAX_PICTURES = 1024
    }; // descriptors, in this order

    struct SDraw;
    struct SBatch
    {
        ETarget target;
        u32 pass;
        u32 base; // descriptor of the texture
        u32 mode;
        Irect scissor;
        u32 first; // corner
        u32 count;
    };
    // A texture that something plays in: CFilm. One of ImGui is a film as well: a letter comes into it when it is first
    // needed. They come and go, so the last ones take the descriptors of those that have ended.
    struct SFilm
    {
        ComPtr<ID3D12Resource> picture; // the last one
        u32 first; // of its descriptors, the frames that the GPU is busy with still look at the last ones
        u32 shown; // pictures so far
        u32 frame; // Device.dwFrame that it was drawn in
    };

    ID3D12Resource* GetTarget(ETarget target) const;
    bool FindLook(const SHostDraw& draw, SBatch& batch); // false if HW12 cannot draw it
    // The descriptor of the picture to show now, u32(-1) if there is none yet.
    u32 GetPicture(CTexture& texture);
    u32 GetPicture(const SFilm& film) const;
    u32 GetFilm(CTexture& texture);
    u32 GetFilm(ImTextureData& texture);
    SFilm& ReserveFilm(const void* texture); // keeps the one of this texture if there is one
    void SetPicture(SFilm& film, ID3D12Resource* picture);
    bool CreateWindows();
    void AddCorners(const xr_vector<FVF::TL>& corners, D3DPRIMITIVETYPE type);
    void AddBatch(SBatch& batch, u32 first); // with the corners from there on
    void Draw(const SBatch& batch);

    ComPtr<ID3D12RootSignature> m_root;
    ComPtr<ID3D12PipelineState> m_passes[PASSES];
    ComPtr<ID3D12DescriptorHeap> m_descriptors;
    CPictures m_pictures;
    xr_map<const void*, SFilm> m_films; // by the texture
    ComPtr<ID3D12Resource> m_windows[WINDOWS]; // MENU and BEND

    ETarget m_target;
    xr_vector<SBatch> m_batches;
    xr_vector<FVF::TL> m_corners; // triangles, and pairs of the lines
};
} // namespace xray::render::RENDER_NAMESPACE
