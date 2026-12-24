#include "stdafx.h"
#include "xrEngine/IGame_Persistent.h"

namespace xray::render::RENDER_NAMESPACE
{
CRenderTarget::CRenderTarget()
{
    f_luminance_adapt = 0.5f;

    im_noise_time = 0.f;
    im_noise_shift_w = 0;
    im_noise_shift_h = 0;

    param_blur = 0.f;
    param_gray = 0.f;
    param_noise = 0.f;
    param_duality_h = 0.f;
    param_duality_v = 0.f;
    param_noise_fps = 25.f;
    param_noise_scale = 1.f;
    param_color_base = color_rgba(127, 127, 127, 0);
    param_color_gray = color_rgba(85, 85, 85, 0);
    param_color_add.set(0.f, 0.f, 0.f);
    param_color_map_influence = 0.f;
    param_color_map_interpolate = 0.f;
}

void CRenderTarget::u_calc_tc_noise(u32 W, u32 H, Fvector2& p0, Fvector2& p1)
{
    const u32 tw = iCeil(float(W) * param_noise_scale + EPS_S);
    const u32 th = iCeil(float(H) * param_noise_scale + EPS_S);
    VERIFY2(tw && th, "Noise scale can't be zero in any way");

    // calculate shift from FPSes
    im_noise_time -= Device.fTimeDelta;
    if (im_noise_time < 0)
    {
        im_noise_shift_w = ::Random.randI(tw ? tw : 1);
        im_noise_shift_h = ::Random.randI(th ? th : 1);
        while (im_noise_time < 0)
            im_noise_time += 1 / param_noise_fps;
    }

    p0.set((float(im_noise_shift_w) + .5f) / tw, (float(im_noise_shift_h) + .5f) / th);
    p1.set(p0.x + float(Device.dwWidth / tw) + 1, p0.y + float(Device.dwHeight / th) + 1);
}

void CRenderTarget::u_calc_tc_duality_ss(Fvector2& r0, Fvector2& r1, Fvector2& l0, Fvector2& l1)
{
    // Calculate ordinary TCs from blur
    const Fvector2 half = { .5f / Device.dwWidth, .5f / Device.dwHeight };
    const Fvector2 p0 = { half.x * (1.f + param_blur), half.y * (1.f + param_blur) };
    const Fvector2 p1 = { p0.x + 1.f, p0.y + 1.f };

    // Calculate Duality TC
    const float shift_u = param_duality_h * .5f;
    const float shift_v = param_duality_v * .5f;

    r0.set(p0.x, p0.y);
    r1.set(p1.x - shift_u, p1.y - shift_v);
    l0.set(p0.x + shift_u, p0.y + shift_v);
    l1.set(p1.x, p1.y);
}

static Fvector4 GetColor(u32 color, float w)
{
    return Fvector4().set(color_get_R(color) / 255.f, color_get_G(color) / 255.f, color_get_B(color) / 255.f, w);
}

void CRenderTarget::phase_post()
{
    CPostProcess::SParams params = {};
    params.threshold = ps_r2_ls_bloom_threshold;

    Fvector3 dof;
    g_pGamePersistent->GetCurrentDof(dof);
    params.focus.set(dof.x, dof.y, dof.z, ps_r2_dof_sky);
    params.focus_kernel = RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_DOF) ? ps_r2_dof_kernel_size : 0.f;

    // The rays bring as little light into a room as there really is: the eye gets used to the dark further than with
    // R4. A day stays as bright as it was.
    const float usual = ps_r2_ls_flags.test(R2FLAG_TONEMAP) ? ps_r2_tonemap_amount : 0.f;
    const float amount = usual > 0.f ? 1.f - (1.f - usual) / 1.8f : 0.f;
    const float day = .4f;
    f_luminance_adapt = .9f * f_luminance_adapt + .1f * Device.fTimeDelta * ps_r2_tonemap_adaptation;
    clamp(f_luminance_adapt, 0.f, 1.f); // the frame after a loading takes seconds
    params.adaptation = f_luminance_adapt;
    params.middle_gray =
        (1.f + (ps_r2_tonemap_middlegray - 1.f) * usual) * (1.f - amount * (1.f - day)) / (1.f - usual * (1.f - day));
    // but it does not make a bright day of a rainy one
    params.middle_gray *= 1.f - .25f * _min(g_pGamePersistent->Environment().CurrentEnv.rain_density * 3.f, 1.f);
    params.adapts = amount;
    params.low_luminance = 1.f + (ps_r2_tonemap_low_lum - 1.f) * amount;

    const u32 noise_width = RImplementation.Post.GetNoiseWidth();
    const u32 noise_height = RImplementation.Post.GetNoiseHeight();
    Fvector2 n0, n1, r0, r1, l0, l1;
    u_calc_tc_duality_ss(r0, r1, l0, l1);
    u_calc_tc_noise(noise_width, noise_height, n0, n1);
    params.first_place.set(r0.x, r0.y, r1.x - r0.x, r1.y - r0.y);
    params.second_place.set(l0.x, l0.y, l1.x - l0.x, l1.y - l0.y);
    params.noise_place.set(n0.x, n0.y, n1.x - n0.x, n1.y - n0.y);
    // as many pixels of the noise as fall into one of the frame
    params.noise_level = _max(0.f,
        log2f(_max(params.noise_place.z * noise_width / Device.dwWidth,
            params.noise_place.w * noise_height / Device.dwHeight)));
    params.is_double = param_duality_h > 0.001f || param_duality_v > 0.001f ? 1.f : 0.f;

    params.color = GetColor(param_color_base, 1.f - clampr(param_noise, 0.f, 1.f));
    params.gray = GetColor(param_color_gray, 1.f - clampr(param_gray, 0.f, 1.f));
    params.brightness.set(param_color_add.x, param_color_add.y, param_color_add.z, 0.f);

    // a map that is missing leaves the picture to the other one, or as it is
    const u32 first = RImplementation.Post.GetColorMap(param_color_maps[0]);
    const u32 second = RImplementation.Post.GetColorMap(param_color_maps[1]);
    params.cm_influence = first != u32(-1) ? param_color_map_influence : 0.f;
    params.cm_interpolate = second != u32(-1) ? param_color_map_interpolate : 0.f;
    params.cm_pictures[0] = first;
    params.cm_pictures[1] = second != u32(-1) ? second : first;

    RImplementation.Post.Render(params);
}
} // namespace xray::render::RENDER_NAMESPACE
