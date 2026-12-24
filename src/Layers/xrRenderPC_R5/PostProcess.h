#pragma once

#include "Layers/xrRenderDX12/HW12.h"
#include "Layers/xrRenderDX12/Pictures.h"

namespace xray::render::RENDER_NAMESPACE
{
// The end of the frame on HW12: out of the last ones it is made smooth and as big as the window, then come the glow of
// what is bright, the exposure, and the finished picture for the screen.
class CPostProcess
{
public:
    // params in post.h. CRenderTarget::phase_post knows what the game wants, the rest is filled here.
    struct SParams
    {
        Fvector2 size;
        float threshold;
        float has_distortion;
        Fvector4 weights[4];
        Fvector4 focus;
        float focus_kernel;
        float adaptation;
        float middle_gray;
        float adapts;
        float low_luminance;
        float noise_level;
        float is_double;
        float sharpness;
        Fvector4 color;
        Fvector4 gray;
        Fvector4 brightness;
        Fvector4 noise_place;
        Fvector4 first_place;
        Fvector4 second_place;
        Fmatrix unproject;
        Fmatrix previous;
        Fvector eye;
        u32 is_fresh;
        Fvector2 jitter;
        u32 is_smooth;
        u32 has_motion;
        Fvector eye_previous;
        u32 has_air;
        Fvector2 window;
        float contrast;
        float glow_share;
        u32 has_drops;
        float cm_influence;
        float cm_interpolate;
        float mblur;
        u32 cm_pictures[2];
    };

    CPostProcess();

    void Create();
    void Destroy();
    // The window has another size, or the scene.
    void Reset();

    // In every frame the scene is drawn shifted by another part of a pixel, and the frames together show what lies
    // between the pixels. No matrix of the game knows of it.
    bool IsSmoothEnabled() const;
    float GetMipBias() const;   // which levels the textures of the scene are taken from
    Fvector2 GetJitter() const; // of this frame, in pixels
    // For who works on the pixels of the shifted scene: from them back to the way from the eye, and a projection that
    // leads to them. Places of the world are too coarse for that: beside a wall its pixels lie closer to each other
    // than those can tell.
    Fmatrix GetUnproject() const;
    Fmatrix GetJittered(const Fmatrix& project) const;

    // The picture of the scene, and the same divided by HDR for the glow: the rays put it together there. Both are
    // common between the passes.
    ID3D12Resource* GetImage() const { return m_image.Get(); }

    // What CForward has collected is drawn into the picture, then it goes to the screen.
    void Render(SParams& params);

    ID3D12Resource* GetExposure() const { return m_exposure.Get(); } // common between the passes as well
    ID3D12Resource* GetDistance(u32 frame) const
    {
        return m_history_distance[frame % 2].Get();
    } // from the eye, in even frames and in odd ones
    u32 GetNoiseWidth() const { return m_noise ? u32(m_noise->GetDesc().Width) : 1; }
    u32 GetNoiseHeight() const { return m_noise ? m_noise->GetDesc().Height : 1; }
    // The number of this texture for cm_pictures, u32(-1) if there is none. A new one is loaded, outside of the passes.
    u32 GetColorMap(const shared_str& name);

private:
    template <class T>
    using ComPtr = CHW12::ComPtr<T>;

    enum
    {
        PASS_AIR,
        PASS_SMOOTH,
        PASS_BRIGHT,
        PASS_BLUR,
        PASS_BLUR_DOWN,
        PASS_ADAPT,
        PASS_ADAPT_LAST,
        PASS_MIX,
        PASSES
    };
    enum
    {
        READ = 15,
        WRITTEN = 8,
        VIEWS = READ + WRITTEN,
        MAX_COLOR_MAPS = 64
    }; // descriptors, as in ROOT of post.h, once for even frames and once for odd ones; behind them the colour maps

    bool CreatePasses();
    bool CreateTargets();
    bool LoadNoise();
    void CreateViews();

    ComPtr<ID3D12RootSignature> m_root;
    ComPtr<ID3D12PipelineState> m_passes[PASSES];
    ComPtr<ID3D12DescriptorHeap> m_descriptors;
    ComPtr<ID3D12Resource> m_params[CHW12::FRAMES];
    ComPtr<ID3D12Resource> m_noise;
    CPictures m_color_maps;
    ComPtr<ID3D12Resource> m_history[2];          // the smooth picture of the last frame and of this one
    ComPtr<ID3D12Resource> m_history_distance[2]; // and how far from the eye it all was
    u32 m_history_frame;                          // Device.dwFrame of the last one
    Fmatrix m_history_view;                       // Device.mFullTransform of that frame
    Fvector m_history_eye;
    ComPtr<ID3D12Resource> m_depth; // of CDeferred: with another one the views are made anew
    ComPtr<ID3D12Resource> m_rough; // the frame with the light in the air
    ComPtr<ID3D12Resource> m_glow;
    ComPtr<ID3D12Resource> m_glow_between;
    ComPtr<ID3D12Resource> m_luminance;

    // shared with the rays and with CForward
    ComPtr<ID3D12Resource> m_image;
    ComPtr<ID3D12Resource> m_distortion;
    ComPtr<ID3D12Resource> m_drops; // the rain alone, as it comes over the smooth picture
    ComPtr<ID3D12Resource> m_exposure;
};
} // namespace xray::render::RENDER_NAMESPACE
