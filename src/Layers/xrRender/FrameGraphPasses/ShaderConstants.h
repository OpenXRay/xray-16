#pragma once

#include "xrCore/xrCore.h"
#include "xrCore/_vector3d.h"
#include "xrCore/_matrix.h"
#include "Layers/xrRender/ColorSpace.h"
#include "Layers/xrRender/xrRender_console.h"
#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"

extern ECORE_API float ps_r2_sun_lumscale_hemi;
extern ENGINE_API int ps_fg_pbr_diffuse_mode;
extern ENGINE_API Fvector4 ps_dev_param_1;
extern ENGINE_API Fvector4 ps_dev_param_2;
extern ENGINE_API Fvector4 ps_dev_param_3;
extern ENGINE_API Fvector4 ps_dev_param_4;
extern ECORE_API int ps_r_cluster_debug;
extern ECORE_API int ps_r_sun_shadow_debug;
extern ENGINE_API float psHUD_FOV;
extern ENGINE_API Fvector3 ps_r_foliage_sss_tint;
extern ENGINE_API float ps_r_foliage_sss_sigma;
extern ENGINE_API float ps_r_foliage_sss_blade;
extern ENGINE_API float ps_r_foliage_sss_tuft;
extern ENGINE_API float ps_r_foliage_sss_tree;
extern ENGINE_API float ps_r_foliage_sss_ambient;
extern ENGINE_API float ps_r_foliage_sss_forward;
namespace xray::render {
    namespace fg {
        extern float r__dtex_range;
    }
}

namespace xray::render::fg::passes {

constexpr u32 TEX_SLOT_DIFFUSE   = 0;
constexpr u32 TEX_SLOT_BUMP      = 1;
constexpr u32 TEX_SLOT_BUMP_X    = 2;
constexpr u32 TEX_SLOT_DETAIL    = 3;

constexpr u32 TEX_SLOT_PBR       = 4;

struct alignas(16) PerObjectConstants {
    Fmatrix m_xform;
    Fmatrix m_xform_v;
    Fvector4 consts;
    Fvector4 c_scale;
    Fvector4 c_bias;
    Fvector4 wind;
    Fvector4 wave;
    Fvector2 c_sun;
    float padding[2];
    float padding2[8];
};
static_assert(sizeof(PerObjectConstants) == 256, "PerObjectConstants must be 256 bytes");

struct alignas(16) DynamicTransforms {
    Fmatrix m_WVP;
    Fmatrix m_WV;
    Fmatrix m_W;
    Fvector4 L_material;
    Fvector4 hemi_cube_pos_faces;
    Fvector4 hemi_cube_neg_faces;
};

struct alignas(16) ShaderParams {
    float m_AlphaRef;
    float padding[3];
    Fvector4 dt_params;
};

struct alignas(16) StaticGlobals {
    Fmatrix m_V;
    Fmatrix m_P;
    Fmatrix m_VP;

    Fvector4 timers;
    Fvector4 fog_plane;
    Fvector4 fog_params;
    Fvector4 fog_color;

    Fvector4 L_ambient;
    Fvector3 L_sun_color;
    float pbr_diffuse_mode;
    Fvector3 L_sun_dir_w;
    float padding2;
    Fvector4 L_hemi_color;

    Fvector3 eye_position;
    float padding3;

    Fvector4 pos_decompression_params;
    Fvector4 pos_decompression_params2;

    Fvector4 parallax;
    Fvector4 screen_res;

    Fmatrix m_InvVP;

    Fmatrix shadow_matrices[4];
    Fvector4 cascade_splits;

    Fvector4 cluster_params;
    Fvector4 cluster_scales;

    Fvector4 camera_direction;

    Fvector4 dev_param_1;
    Fvector4 dev_param_2;
    Fvector4 dev_param_3;
    Fvector4 dev_param_4;

    Fvector4 foliage_sss;
    Fvector4 foliage_params;
    Fvector4 foliage_params2;
    Fvector4 sky_ibl;
    Fvector4 sky_probe_origin;
    Fvector4 sky_probe_dims;

    Fmatrix m_HudWarp;
    Fmatrix m_HudUnwarp;

    Fvector4 water_params;
    Fvector4 wet_params;
};
static_assert(sizeof(StaticGlobals) == 1104, "StaticGlobals must be 1104 bytes");
Fmatrix HudFovWarp(const Fmatrix& view);
Fmatrix HudFovUnwarp(const Fmatrix& view);
Fmatrix HudFovWarp();
Fmatrix HudFovUnwarp();

using GlobalConstants = StaticGlobals;

inline void FillGlobalConstants(GlobalConstants& cb) {
    cb.m_V = Device.mView;
    cb.m_P = Device.mProject;
    cb.m_VP.mul(Device.mProject, Device.mView);

    cb.timers.set(
        Device.fTimeGlobal,
        Device.fTimeDelta,
        _sin(Device.fTimeGlobal),
        _cos(Device.fTimeGlobal)
    );

    cb.fog_plane.set(0.0f, 1.0f, 0.0f, 0.0f);
    if (g_pGamePersistent)
    {
        const auto& env = g_pGamePersistent->Environment().CurrentEnv;
        cb.fog_params.set(env.fog_near, env.fog_far, ps_r_fog_density, 1.0f);
        const Fvector fogLinear = SrgbToLinear(Fvector().set(env.fog_color.x, env.fog_color.y, env.fog_color.z));
        cb.fog_color.set(fogLinear.x, fogLinear.y, fogLinear.z, 1.0f);
    }
    else
    {
        cb.fog_params.set(0.0f, 1000.0f, 0.001f, 0.0f);
        cb.fog_color.set(0.5f, 0.5f, 0.6f, 1.0f);
    }

    cb.L_ambient.set(0.2f, 0.2f, 0.2f, 1.0f);
    cb.L_sun_color.set(1.0f, 0.95f, 0.9f);
    cb.pbr_diffuse_mode = (float)ps_fg_pbr_diffuse_mode;
    cb.L_sun_dir_w.set(0.577f, -0.577f, 0.577f);
    cb.L_hemi_color.set(0.3f, 0.4f, 0.5f, ps_r2_sun_lumscale_hemi);

    cb.eye_position = Device.vCameraPosition;

    const float VertTan = -1.0f * tanf(deg2rad(Device.fFOV / 2.0f));
    const float HorzTan = -VertTan / Device.fASPECT;

    cb.pos_decompression_params.set(HorzTan, VertTan, (2.0f * HorzTan) / (float)Device.dwWidth, (2.0f * VertTan) / (float)Device.dwHeight);
    cb.pos_decompression_params2.set((float)Device.dwWidth, (float)Device.dwHeight, 1.0f / (float)Device.dwWidth, 1.0f / (float)Device.dwHeight);

    const bool steepParallax = ps_r2_ls_flags.test(R2FLAG_STEEP_PARALLAX) && ps_r2_df_parallax_h > 0.0001f;
    cb.parallax.set(
        ps_r2_df_parallax_h,
        -0.5f * ps_r2_df_parallax_h,
        steepParallax ? 1.0f : 0.0f,
        ps_r2_df_parallax_range);

    cb.screen_res.set(
        (float)Device.dwWidth,
        (float)Device.dwHeight,
        1.0f / (float)Device.dwWidth,
        1.0f / (float)Device.dwHeight
    );

    cb.padding2 = 0.0f;
    cb.padding3 = 0.0f;
    cb.m_HudWarp = HudFovWarp();
    cb.m_HudUnwarp = HudFovUnwarp();

    cb.m_InvVP.invert_44(cb.m_VP);

    for (int i = 0; i < 4; i++)
        cb.shadow_matrices[i].identity();
    cb.cascade_splits.set(0.0f, 0.0f, 0.0f, 0.0f);

    cb.cluster_params.set(16.0f, 16.0f, 24.0f, 0.0f);
    cb.cluster_scales.set(0.1f, 500.0f, 1.0f, 1.0f);

    cb.camera_direction.set(Device.vCameraDirection.x, Device.vCameraDirection.y,
                            Device.vCameraDirection.z, 0.0f);

    cb.dev_param_1 = ps_dev_param_1;
    cb.dev_param_2 = ps_dev_param_2;
    cb.dev_param_3 = ps_dev_param_3;
    cb.dev_param_4 = ps_dev_param_4;
    cb.dev_param_4.x = float(ps_r_cluster_debug);
    cb.dev_param_3.y = float(ps_r_sun_shadow_debug);

    const Fvector foliageTint = SrgbToLinear(Fvector().set(ps_r_foliage_sss_tint.x, ps_r_foliage_sss_tint.y, ps_r_foliage_sss_tint.z));
    cb.foliage_sss.set(foliageTint.x, foliageTint.y, foliageTint.z, ps_r_foliage_sss_sigma);
    cb.foliage_params.set(ps_r_foliage_sss_blade, ps_r_foliage_sss_tuft, ps_r_foliage_sss_tree, ps_r_foliage_sss_ambient);
    cb.foliage_params2.set(ps_r_foliage_sss_forward,
        ps_r2_ls_flags.test(R2FLAG_SUN_DETAILS) ? 1.0f : 0.0f,
        ps_r2_ls_flags.test(R2FLAG_DETAIL_BUMP) ? 1.0f : 0.0f, 0.f);
    cb.sky_ibl.set(0.f, 0.f, 0.f, 0.f);
    cb.sky_probe_origin.set(0.f, 0.f, 0.f, 0.f);
    cb.sky_probe_dims.set(0.f, 0.f, 0.f, 0.f);

    const float waterIntensity = g_pGamePersistent
        ? g_pGamePersistent->Environment().CurrentEnv.m_fWaterIntensity : 1.0f;
    cb.water_params.set(
        waterIntensity,
        float(ps_r_water_reflection),
        ps_r2_ls_flags.test(R2FLAG_SOFT_WATER) ? 1.0f : 0.0f,
        ps_r2_ls_flags_ext.test(R3FLAGEXT_SSR_JITTER) ? 1.0f : 0.0f);

    // Dynamic wet surfaces (r3_dynamic_wet_surfaces): smoothly accumulate wetness during rain and dry gradually after
    static float s_wetness = 0.0f;
    static u32 s_wetFrame = 0;
    const bool wetEnabled = ps_r2_ls_flags.test(R3FLAG_DYN_WET_SURF) != 0;
    const float rainDensity = g_pGamePersistent
        ? std::clamp(g_pGamePersistent->Environment().CurrentEnv.rain_density, 0.0f, 1.0f) : 0.0f;
    if (Device.dwFrame != s_wetFrame)
    {
        s_wetFrame = Device.dwFrame;
        const float dt = std::clamp(Device.fTimeDelta, 0.0f, 0.25f);
        if (!wetEnabled)
            s_wetness = 0.0f;
        else if (rainDensity > 0.01f)
            s_wetness = std::min(1.0f, s_wetness + dt * (0.045f + 0.14f * rainDensity));
        else
            s_wetness = std::max(0.0f, s_wetness - dt * 0.025f);
    }
    const float wetNear = std::max(ps_r3_dyn_wet_surf_near, 1.0f);
    const float wetFar = std::max(ps_r3_dyn_wet_surf_far, wetNear + 1.0f);
    cb.wet_params.set(wetEnabled ? s_wetness : 0.0f, wetEnabled ? rainDensity : 0.0f, wetNear, wetFar);
}

inline void FillDynamicTransforms(DynamicTransforms& cb, Fmatrix m_W = Fidentity) {
    cb.m_W = m_W;
    cb.m_WV.mul_43(Device.mView, m_W);
    cb.m_WVP.mul(Device.mProject, cb.m_WV);

    cb.L_material.set(0.01903f, 0.74998f, 0.0f, 0.25f);
    cb.hemi_cube_pos_faces.set(0.08034f, 0.42066f, 0.13277f, 0.0f);
    cb.hemi_cube_neg_faces.set(0.19919f, 0.00392f, 0.09922f, 0.0f);
}

struct SunLightData {
    Fvector color;
    Fvector direction;
};

inline void FillSunConstants(StaticGlobals& cb, const SunLightData& sun) {
    const auto& desc = g_pGamePersistent->Environment().CurrentEnv;

    cb.L_sun_color.set(sun.color);

    cb.L_sun_dir_w.set(
        sun.direction.x,
        sun.direction.y,
        sun.direction.z
    );

    const Fvector ambient = SrgbToLinear(Fvector().set(desc.ambient.x, desc.ambient.y, desc.ambient.z));
    cb.L_ambient.set(
        ambient.x * ps_r2_sun_lumscale_amb,
        ambient.y * ps_r2_sun_lumscale_amb,
        ambient.z * ps_r2_sun_lumscale_amb,
        1.0f);

    const Fvector hemi = SrgbToLinear(Fvector().set(desc.hemi_color.x, desc.hemi_color.y, desc.hemi_color.z));
    cb.L_hemi_color.set(hemi.x * 2.0f, hemi.y * 2.0f, hemi.z * 2.0f, ps_r2_sun_lumscale_hemi);
}

void GetSunLightData(SunLightData& outSun);
const Fvector& SunDirVisual();
void ResetSunDirVisual();
constexpr float kHudBoundsMargin = 0.05f;
void MergeBoundingSphere(Fvector4& acc, const Fvector4& b);
Fvector4 HudShadowSphere(const Fvector4& sphere);

// Rebinds the world camera to the internal render target: jittered projection and render resolution.
inline void ApplyRenderView(StaticGlobals& cb, const Fmatrix& project, const Fmatrix& viewProj, u32 width, u32 height) {
    cb.m_P = project;
    cb.m_VP = viewProj;
    cb.m_InvVP.invert_44(cb.m_VP);
    const float w = float(std::max(width, 1u));
    const float h = float(std::max(height, 1u));
    cb.pos_decompression_params.z = 2.0f * cb.pos_decompression_params.x / w;
    cb.pos_decompression_params.w = 2.0f * cb.pos_decompression_params.y / h;
    cb.pos_decompression_params2.set(w, h, 1.0f / w, 1.0f / h);
    cb.screen_res.set(w, h, 1.0f / w, 1.0f / h);
}

inline StaticGlobals BuildStaticGlobals() {
    StaticGlobals sg = {};
    FillGlobalConstants(sg);
    SunLightData sunData;
    GetSunLightData(sunData);
    FillSunConstants(sg, sunData);
    return sg;
}

}
