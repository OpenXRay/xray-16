#pragma once

namespace xray::render::RENDER_NAMESPACE
{
// What the game wants done to the finished picture, for CPostProcess. The targets themselves belong to the classes that
// draw into them.
class CRenderTarget
{
public:
    CRenderTarget();

    void set_blur(float f) { param_blur = f; }
    void set_gray(float f) { param_gray = f; }
    void set_duality_h(float f) { param_duality_h = _abs(f); }
    void set_duality_v(float f) { param_duality_v = _abs(f); }
    void set_noise(float f) { param_noise = f; }
    void set_noise_scale(float f) { param_noise_scale = f; }
    void set_noise_fps(float f) { param_noise_fps = _abs(f) + EPS_S; }
    void set_color_base(u32 f) { param_color_base = f; }
    void set_color_gray(u32 f) { param_color_gray = f; }
    void set_color_add(const Fvector& f) { param_color_add = f; }
    void set_cm_influence(float f) { param_color_map_influence = f; }
    void set_cm_interpolate(float f) { param_color_map_interpolate = f; }
    void set_cm_textures(const shared_str& tex0, const shared_str& tex1)
    {
        param_color_maps[0] = tex0;
        param_color_maps[1] = tex1;
    }

    // For the shared code: the size of the window, and no targets of D3D11.
    u32 get_width(CBackend& /*cmd_list*/) const { return Device.dwWidth; }
    u32 get_height(CBackend& /*cmd_list*/) const { return Device.dwHeight; }
    ID3DRenderTargetView* get_base_rt() const { return nullptr; }
    ID3DDepthStencilView* get_base_zb() const { return nullptr; }

    void phase_post(); // the end of the frame, to the screen

private:
    void u_calc_tc_noise(u32 W, u32 H, Fvector2& p0, Fvector2& p1); // size of the texture
    void u_calc_tc_duality_ss(Fvector2& r0, Fvector2& r1, Fvector2& l0, Fvector2& l1);

    float f_luminance_adapt;

    float im_noise_time;
    u32 im_noise_shift_w;
    u32 im_noise_shift_h;

    float param_blur;
    float param_gray;
    float param_duality_h;
    float param_duality_v;
    float param_noise;
    float param_noise_scale;
    float param_noise_fps;
    u32 param_color_base;
    u32 param_color_gray;
    Fvector param_color_add;
    float param_color_map_influence;
    float param_color_map_interpolate;
    shared_str param_color_maps[2];
};
} // namespace xray::render::RENDER_NAMESPACE
