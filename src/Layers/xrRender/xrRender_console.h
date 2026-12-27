#pragma once

extern ENGINE_API int ps_r__Supersample;

namespace xray::render::fg
{
// Common
extern ECORE_API u32 ps_r_sun_shafts; //=	0;
extern ECORE_API const xr_token qsun_shafts_token[];

extern ECORE_API u32 ps_r2_smapsize;
extern ECORE_API const xr_token qsmapsize_token[];

extern ECORE_API u32 ps_r_ssao; //	=	0;
extern ECORE_API const xr_token qssao_token[];

extern ECORE_API u32 ps_r_ssao_mode;
extern ECORE_API const xr_token qssao_mode_token[];

enum
{
    ssao_mode_off,
    ssao_mode_default,
    ssao_mode_hdao,
    ssao_mode_hbao,
    ssao_mode_gtao,
};

extern ECORE_API u32 ps_r_sun_quality; //	=	0;
extern ECORE_API u32 ps_r_water_reflection; //	=	0;
extern ECORE_API const xr_token qsun_quality_token[];
extern ECORE_API const xr_token qwater_reflection_quality_token[];

extern ECORE_API u32 ps_r3_msaa; //	=	0;
extern ECORE_API const xr_token qmsaa_token[];

extern ECORE_API u32 ps_r3_msaa_atest; //=	0;
extern ECORE_API const xr_token qmsaa__atest_token[];

extern ECORE_API u32 ps_r3_minmax_sm; //	=	0;
extern ECORE_API const xr_token qminmax_sm_token[];

extern ECORE_API int ps_r__LightSleepFrames;

extern ECORE_API float ps_r__Detail_l_ambient;
extern ECORE_API float ps_r__Detail_l_aniso;
extern ECORE_API float ps_r__Detail_density;
extern ECORE_API float ps_r__Detail_height;
extern int ps_r__detail_gpu;
extern float ps_current_detail_height;
extern float ps_current_detail_density;

extern ECORE_API float ps_r__Tree_SBC; // scale bias correct

extern ECORE_API float ps_r__WallmarkTTL;
extern ECORE_API float ps_r__WallmarkSHIFT;
extern ECORE_API float ps_r__WallmarkSHIFT_V;
extern ECORE_API int ps_r_gpu_particle_debug_collision;

extern ECORE_API float ps_r__GLOD_ssa_start;
extern ECORE_API float ps_r__GLOD_ssa_end;
extern ECORE_API float ps_r__LOD;
//.extern ECORE_API	float		ps_r__LOD_Power		;
extern ECORE_API float ps_r__ssaDISCARD;
extern ECORE_API float ps_r__ssaDONTSORT;
extern ECORE_API float ps_r__ssaHZBvsTEX;
extern ECORE_API int ps_r__tf_Anisotropic;
extern ECORE_API float ps_r__tf_Mipbias;

extern ECORE_API int ps_r__clear_models_on_unload;

enum
{
    RFLAG_ACTOR_SHADOW = 1 << 0,
};

extern ECORE_API Flags32 ps_r__common_flags;

// R1
extern ECORE_API float ps_r1_ssaLOD_A;
extern ECORE_API float ps_r1_ssaLOD_B;
extern ECORE_API float ps_r1_lmodel_lerp;
extern ECORE_API float ps_r1_dlights_clip;
extern ECORE_API float ps_r1_pps_u;
extern ECORE_API float ps_r1_pps_v;
extern ECORE_API int ps_r1_force_geomx;

// R1-specific
extern ECORE_API int ps_r1_GlowsPerFrame; // r1-only
extern ECORE_API Flags32 ps_r1_flags; // r1-only

extern ECORE_API float ps_r1_fog_luminance; // 1.f r1-only
extern ECORE_API int ps_r1_SoftwareSkinning; // r1-only

enum
{
    R1FLAG_DLIGHTS = (1 << 0),
    R1FLAG_FFP = (1 << 1), // don't use shaders, only fixed-function pipeline or software processing
    R1FLAG_FFP_LIGHTMAPS = (1 << 2),
};

// R2
extern ECORE_API bool ps_r2_sun_static;
extern ECORE_API bool ps_r2_advanced_pp; // advanced post process and effects

extern ECORE_API float ps_r2_ssaLOD_A;
extern ECORE_API float ps_r2_ssaLOD_B;

// R2-specific
extern ECORE_API Flags32 ps_r2_ls_flags; // r2-only
extern ECORE_API Flags32 ps_r2_ls_flags_ext;
extern ECORE_API float ps_r2_df_parallax_h; // r2-only
extern ECORE_API float ps_r2_df_parallax_range; // r2-only
extern ECORE_API float ps_r2_gmaterial; // r2-only
extern ECORE_API float ps_r2_ls_dsm_kernel; // r2-only
extern ECORE_API float ps_r2_ls_psm_kernel; // r2-only
extern ECORE_API float ps_r2_ls_ssm_kernel; // r2-only
extern ECORE_API Fvector ps_r2_aa_barier; // r2-only
extern ECORE_API Fvector ps_r2_aa_weight; // r2-only
extern ECORE_API float ps_r2_aa_kernel; // r2-only
extern ECORE_API float ps_r2_mblur; // .5f
extern ECORE_API int ps_r2_GI_depth; // 1..5
extern ECORE_API int ps_r2_GI_photons; // 8..256
extern ECORE_API float ps_r2_GI_clip; // EPS
extern ECORE_API float ps_r2_GI_refl; // .9f
extern ECORE_API float ps_r2_ls_depth_scale; // 1.0f
extern ECORE_API float ps_r2_ls_depth_bias; // -0.0001f
extern ECORE_API float ps_r2_ls_squality; // 1.0f
extern ECORE_API float ps_r2_sun_near; // 10.0f
extern ECORE_API float ps_r2_sun_near_border; // 1.0f
extern ECORE_API float ps_r2_sun_far;
extern ECORE_API float ps_r2_sun_tsm_projection; // 0.2f
extern ECORE_API float ps_r2_sun_tsm_bias; // 0.0001f
extern ECORE_API float ps_r2_sun_depth_far_scale; // 1.00001f
extern ECORE_API float ps_r2_sun_depth_far_bias; // -0.0001f
extern ECORE_API float ps_r2_sun_depth_near_scale; // 1.00001f
extern ECORE_API float ps_r2_sun_depth_near_bias; // -0.0001f
extern ECORE_API float ps_r2_sun_lumscale; // 0.5f
extern ECORE_API float ps_r2_sun_lumscale_hemi; // 1.0f
extern ECORE_API float ps_r2_sun_lumscale_amb; // 1.0f
extern ECORE_API float ps_r2_zfill; // .1f

extern ECORE_API float ps_r2_dhemi_sky_scale; // 1.5f
extern ECORE_API float ps_r2_dhemi_light_scale; // 1.f
extern ECORE_API float ps_r2_dhemi_light_flow; // .1f
extern ECORE_API int ps_r2_dhemi_count; // 5
extern ECORE_API float ps_r2_slight_fade; // 1.f
extern ECORE_API int ps_r2_wait_sleep;
extern ECORE_API int ps_r2_wait_timeout;

//	x - min (0), y - focus (1.4), z - max (100)
extern ECORE_API Fvector3 ps_r2_dof;
extern ECORE_API float ps_r2_dof_sky; //	distance to sky
extern ECORE_API float ps_r2_dof_kernel_size; //	7.0f

extern ECORE_API float ps_r3_dyn_wet_surf_near; // 10.0f
extern ECORE_API float ps_r3_dyn_wet_surf_far; // 30.0f
extern ECORE_API int ps_r3_dyn_wet_surf_sm_res; // 256

extern ECORE_API int ps_r4_debug_gpu_culling;
extern ECORE_API int ps_r4_skeleton_wallmark_mode;

enum { FG_RENDER_DX12 = 0, FG_RENDER_VULKAN = 1, FG_RENDER_METAL = 2 };
extern ECORE_API u32 ps_fg_render_mode;
extern ECORE_API int ps_fg_hot_reload_shaders;
extern ECORE_API int ps_fg_retina;

enum
{
    R2FLAG_SUN = (1 << 0),
    R2FLAG_SUN_FOCUS = (1 << 1),
    R2FLAG_SUN_TSM = (1 << 2),
    R2FLAG_SUN_DETAILS = (1 << 3),
    R2FLAG_AA = (1 << 5),
    R2FLAG_GI = (1 << 6),
    R2FLAG_GLOBALMATERIAL = (1 << 8),
    R2FLAG_ZFILL = (1 << 9),
    R2FLAG_R1LIGHTS = (1 << 10),
    R2FLAG_SUN_IGNORE_PORTALS = (1 << 11),

    //	R2FLAG_SUN_STATIC			= (1<<12),

    R2FLAG_EXP_SPLIT_SCENE = (1 << 13),
    R2FLAG_EXP_DONT_TEST_UNSHADOWED = (1 << 14),
    R2FLAG_EXP_DONT_TEST_SHADOWED = (1 << 15),

    R2FLAG_USE_NVDBT = (1 << 16),
    R2FLAG_USE_NVSTENCIL = (1 << 17),

    R2FLAG_EXP_MT_CALC = (1 << 18),

    R2FLAG_SOFT_WATER = (1 << 19), //	Igor: need restart
    R2FLAG_SOFT_PARTICLES = (1 << 20), //	Igor: need restart
    R2FLAG_VOLUMETRIC_LIGHTS = (1 << 21),
    R2FLAG_STEEP_PARALLAX = (1 << 22),
    R2FLAG_DOF = (1 << 23),

    R1FLAG_DETAIL_TEXTURES = (1 << 24),

    R2FLAG_DETAIL_BUMP = (1 << 25),

    R3FLAG_DYN_WET_SURF = (1 << 26),
    R3FLAG_VOLUMETRIC_SMOKE = (1 << 27),

    // R3FLAG_MSAA					= (1<<28),
    R3FLAG_MSAA_HYBRID = (1 << 28),
    R3FLAG_MSAA_OPT = (1 << 29),
    R3FLAG_GBUFFER_OPT = (1 << 30),
    R3FLAG_USE_DX10_1 = (1 << 31),
    // R3FLAG_MSAA_ALPHATEST		= (1<<31),
};

enum
{
    R2FLAGEXT_SSAO_BLUR = (1 << 0),
    R2FLAGEXT_SSAO_OPT_DATA = (1 << 1),
    R2FLAGEXT_SSAO_HALF_DATA = (1 << 2),
    R2FLAGEXT_SSAO_HBAO = (1 << 3),
    R2FLAGEXT_SSAO_HDAO = (1 << 4),
    R2FLAGEXT_ENABLE_TESSELLATION = (1 << 5),
    R2FLAGEXT_WIREFRAME = (1 << 6),
    R_FLAGEXT_HOM_DEPTH_DRAW = (1 << 7),
    R2FLAGEXT_SUN_ZCULLING = (1 << 8),
    R2FLAGEXT_SUN_OLD = (1 << 9),
    R3FLAGEXT_SSR_HALF_DEPTH = (1 << 10),
    R3FLAGEXT_SSR_JITTER = (1 << 11),
};

extern ECORE_API int   ps_r_cluster_tris;
extern ECORE_API int   ps_r_cluster_merge;
extern ECORE_API int   ps_r_cluster_cache;
extern ECORE_API int   ps_r_cluster_debug;
extern ECORE_API float ps_r_cluster_lod;
extern ECORE_API float ps_r_cluster_fade;
extern ECORE_API int   ps_r_geo_paging;
extern ECORE_API int   ps_r_geo_page_budget;
extern ECORE_API int   ps_r_geo_page_reads;
extern ECORE_API int   ps_r_geo_page_upload;
extern ECORE_API int   ps_r_geo_page_stats;
extern ECORE_API float ps_r_ssa_px;

extern ECORE_API int   ps_r_sun_shadow_debug;
extern ECORE_API u32   ps_r_tonemap;
extern ECORE_API int   ps_r_exposure_auto;
extern ECORE_API float ps_r_exposure_compensation;
extern ECORE_API float ps_r_exposure_min_ev;
extern ECORE_API float ps_r_exposure_max_ev;
extern ECORE_API float ps_r_exposure_speed_up;
extern ECORE_API float ps_r_exposure_speed_down;
extern ECORE_API float ps_r_bloom_intensity;
extern ECORE_API int   ps_r_mfx;
extern ECORE_API float ps_r_mfx_scale;
extern ECORE_API int   ps_r_mfx_denoise;
extern ECORE_API int   ps_r_mfx_framegen;
extern ECORE_API int   ps_r_mfx_flip;
extern ECORE_API int   ps_r_upscaler;
extern ECORE_API int   ps_r_upscaler_quality;
extern ECORE_API int   ps_r_dlss_rr;
extern ECORE_API int   ps_r_dlss_fg;
extern ECORE_API int   ps_r_dlss_auto_exposure;
extern ECORE_API float ps_r_dlss_sharpness;
extern ECORE_API int   ps_r_dlss_flip;
extern ECORE_API int   ps_r_rt_di;
extern ECORE_API int   ps_r_rt_reflections;
extern ECORE_API int   ps_r_rt_ao;
extern ECORE_API int   ps_r_rt_volumetrics;
extern ECORE_API int   ps_r_rt_foliage_opacity;
extern ECORE_API int   ps_r_hdr_output;
extern ECORE_API int   ps_r_volumetric_fog;
extern ECORE_API int   ps_r_volumetric_lights;
extern ECORE_API float ps_r_fog_density;
extern ECORE_API int   ps_r_local_ibl;
extern ECORE_API float ps_r_hdr_paper_white;
extern ECORE_API float ps_r_hdr_peak;
extern ECORE_API float ps_r_sky_energy;
extern ECORE_API float ps_r_sky_ground_albedo;
extern ECORE_API int   ps_r_sky_ibl;
extern ECORE_API int   ps_r_vis_debug;
extern ECORE_API int   ps_r_mesh_shaders;
extern ECORE_API int   ps_r_vis_sw;
extern ECORE_API float ps_r_vis_sw_px;
extern ECORE_API float ps_r_vis_sw_near;
extern ECORE_API int   ps_r_vis_sw_grass;
extern ECORE_API int   ps_r_vsm_debug;
extern ECORE_API float ps_r_sky_probe_spacing;
extern ECORE_API int   ps_r_sky_probe_rays;
extern ECORE_API int   ps_r_sky_probe_budget;
extern ECORE_API int   ps_r_sky_probe_max;
extern ECORE_API float ps_r_sky_probe_ray_distance;
extern ECORE_API float ps_r_sky_probe_backface;
extern ECORE_API int   ps_r_sky_static_probes;
extern ECORE_API int   ps_r_sky_probe_debug;
extern ECORE_API int   ps_r_sky_probe_capture;
extern ECORE_API int   ps_r_sky_probe_debug_freeze;
extern ECORE_API float ps_r_sky_probe_debug_range;
extern ECORE_API float ps_r_sky_probe_debug_radius;
extern ECORE_API float ps_r_vsm_base;
extern ECORE_API int   ps_r_vsm_mark_half;
extern ECORE_API float ps_r_vsm_bias;
extern ECORE_API float ps_r_vsm_bias_dyn;
extern ECORE_API float ps_r_vsm_bias_min;
extern ECORE_API int   ps_r_vsm_soft;
extern ECORE_API int   ps_r_vsm_soft_search;
extern ECORE_API float ps_r_vsm_soft_angle;
extern ECORE_API float ps_r_vsm_soft_range;
extern ECORE_API float ps_r_vsm_soft_clamp;
extern ECORE_API int   ps_r_vsm_cache;
extern ECORE_API int   ps_r_vsm_refresh_budget;
extern ECORE_API float ps_r_vsm_cluster_lod;
extern ECORE_API float ps_r_vsm_raster_bias;
extern ECORE_API float ps_r_vsm_raster_slope;
extern ECORE_API int   ps_r_vsm_at;
extern ECORE_API int   ps_r_vsm_temporal;
extern ECORE_API float ps_r_vsm_ta_blend;
extern ECORE_API float ps_r_vsm_ta_clamp;
extern ECORE_API float ps_r_vsm_ta_motion;
extern ECORE_API float ps_r_vsm_ta_motion_floor;
extern ECORE_API float ps_r_vsm_ta_carry;
extern ECORE_API int   ps_r_vsm_dirty_budget;
extern ECORE_API float ps_r_vsm_ta_blend_dyn;
extern ECORE_API int   ps_r_vsm_debug_dyn;
extern ECORE_API int   ps_r_vsm_load_freeze;
extern ECORE_API int   ps_r_vsm_hud;
extern ECORE_API float ps_r_vsm_hud_bias;

extern ECORE_API int   ps_r_local_shadow_spots;
extern ECORE_API int   ps_r_local_shadow_points;
extern ECORE_API float ps_r_local_shadow_bias;
extern ECORE_API float ps_r_local_shadow_hud_bias;
extern ECORE_API int   ps_r_local_shadow_debug;
extern ECORE_API int   ps_r_local_shadow_pairs_budget;
extern ECORE_API float ps_r_local_shadow_range;
extern ECORE_API float ps_r_local_shadow_min_px;
extern ECORE_API float ps_r_local_shadow_texel_ratio;

extern ECORE_API int   ps_r_smoke_trail_enabled;
extern ECORE_API float ps_r_smoke_max_emit_rate;
extern ECORE_API float ps_r_smoke_point_lifetime;
extern ECORE_API float ps_r_smoke_max_width;
extern ECORE_API float ps_r_smoke_gravity;
extern ECORE_API float ps_r_smoke_buoyancy;
extern ECORE_API float ps_r_smoke_turbulence;

extern ECORE_API int   ps_r_taa;
extern ECORE_API float ps_r_taa_sharpness;
extern ECORE_API float ps_r_ao_intensity;
extern ECORE_API float ps_r_ao_radius;

extern void xrRender_initconsole();
}
