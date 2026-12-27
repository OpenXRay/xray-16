#include "stdafx.h"
#pragma hdrstop

#include "Layers/xrRender/xrRender_console.h"
#include "Layers/xrRender/ModelPool.h"
#include "xrCore/xr_token.h"
#include "xrAnimation/OzzMotionLibrary.h"

#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

#if RENDER != R_R1
#include "Layers/xrRender/r__pixel_calculator.h"
#endif

#if defined(USE_DX11)
#endif


#if RENDER == R_R4
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/ResourceManager/FGResourceManager.h"
#include "Layers/xrRender/r_FrameGraphRenderer.h"
#include "Layers/xrRender/FrameGraphPasses/SkyVisibilityPassSetup.h"
#include "Layers/xrRender/Shaders/SlangCompilerTest.h"
#include "Layers/xrRender/PBRConverter/PBRTextureConverter.h"
#endif

extern ENGINE_API int dm_debug_trails;
extern ENGINE_API float ps_r3_grass_interaction_displacement;
extern ENGINE_API float ps_r3_grass_interaction_radius_scale;
extern ENGINE_API float ps_r3_grass_interaction_frequency;
extern ENGINE_API float ps_r3_grass_interaction_damping;
extern ENGINE_API int ps_r3_grass_interaction_debug;
extern ENGINE_API Fvector3 ps_r_foliage_sss_tint;
extern ENGINE_API float ps_r_foliage_sss_sigma;
extern ENGINE_API float ps_r_foliage_sss_blade;
extern ENGINE_API float ps_r_foliage_sss_tuft;
extern ENGINE_API float ps_r_foliage_sss_tree;
extern ENGINE_API float ps_r_foliage_sss_ambient;
extern ENGINE_API float ps_r_foliage_sss_forward;

namespace xray::render::fg
{
u32 ps_Preset = 2;
const xr_token qpreset_token[] =
{
    { "Minimum", 0 },
    { "Low", 1 },
    { "Default", 2 },
    { "High", 3 },
    { "Extreme", 4 },
    { nullptr, 0 }
};

u32 ps_r2_smapsize = 2048;
const xr_token qsmapsize_token[] =
{
#if !defined(MASTER_GOLD) || RENDER == R_R1
    { "256", 256 }, // Too bad for R2+
    { "512", 512 }, // But works
#endif
    { "1024", 1024 },
    { "1032", 1032 },
    { "1536", 1536 },
    { "2048", 2048 },
    { "2560", 2560 },
    { "3072", 3072 },
    { "3584", 3584 },
    { "4096", 4096 }, // XXX: runtime check for maximum smap-size on OpenGL
    { "5120", 5120 },
    { "6144", 6144 },
    { "7168", 7168 },
    { "8192", 8192 },
    { "9216", 9216 },
    { "10240", 10240 },
    { "11264", 11264 },
    { "12288", 12288 },
    { "13312", 13312 },
    { "14336", 14336 },
    { "15360", 15360 },
    { "16384", 16384 },
    { nullptr, 0 }
};

u32 ps_r_ssao_mode = ssao_mode_gtao;
const xr_token qssao_mode_token[] =
{
    { "disabled", ssao_mode_off },
    { "default",  ssao_mode_default },
    { "hdao",     ssao_mode_hdao },
    { "hbao",     ssao_mode_hbao },
    { "gtao",     ssao_mode_gtao },
    { nullptr,    0 }
};

u32 ps_r_sun_shafts = 2;
const xr_token qsun_shafts_token[] = {{"st_opt_off", 0}, {"st_opt_low", 1}, {"st_opt_medium", 2}, {"st_opt_high", 3}, {nullptr, 0}};

u32 ps_r_ssao = 3;
const xr_token qssao_token[] = {{"st_opt_off", 0}, {"st_opt_low", 1}, {"st_opt_medium", 2}, {"st_opt_high", 3},
    {"st_opt_ultra", 4},
{nullptr, 0}};

u32 ps_r_sun_quality = 1; // = 0;
const xr_token qsun_quality_token[] = {{"st_opt_low", 0}, {"st_opt_medium", 1}, {"st_opt_high", 2},
#if defined(USE_DX11) // TODO: OGL: fix ultra and extreme settings
    {"st_opt_ultra", 3}, {"st_opt_extreme", 4},
#endif // USE_DX11
    {nullptr, 0}};

u32 ps_r_water_reflection = 3;
const xr_token qwater_reflection_quality_token[] =
{
    { "st_opt_off", 0 },
    { "st_opt_low", 1 },
    { "st_opt_medium", 2 },
    { "st_opt_high", 3 },
    { "st_opt_ultra", 4 },
    { nullptr, -1 }
};

u32 ps_r3_msaa = 0; // = 0;
const xr_token qmsaa_token[] = {{"st_opt_off", 0}, {"2x", 1}, {"4x", 2}, {"8x", 3},
    {nullptr, 0}};

u32 ps_r3_msaa_atest = 0; // = 0;
const xr_token qmsaa__atest_token[] = {
    {"st_opt_off", 0}, {"st_opt_atest_msaa_dx10_0", 1}, {"st_opt_atest_msaa_dx10_1", 2}, {nullptr, 0}};

u32 ps_r3_minmax_sm = 3; // = 0;
const xr_token qminmax_sm_token[] = {{"off", 0}, {"on", 1}, {"auto", 2}, {"autodetect", 3}, {nullptr, 0}};

// “Off”
// “DX10.0 style [Standard]”
// “DX10.1 style [Higher quality]”

// Common
extern int psSkeletonUpdate;
extern float r__dtex_range;

Flags32 ps_r__common_flags = { RFLAG_ACTOR_SHADOW }; // All renders

//int ps_r__Supersample = 1;
int ps_r__LightSleepFrames = 10;

float ps_r__Detail_l_ambient = 0.9f;
float ps_r__Detail_l_aniso = 0.25f;
float ps_r__Detail_density = 0.3f;
float ps_r__Detail_height = 1.f;
float ps_r__Detail_rainbow_hemi = 0.75f;

float ps_r__Tree_SBC = 1.5f; // scale bias correct

float ps_r__WallmarkTTL = 50.f;
float ps_r__WallmarkSHIFT = 0.0001f;
float ps_r__WallmarkSHIFT_V = 0.0001f;
int ps_r4_skeleton_wallmark_mode = 0;
int ps_r_gpu_particle_debug_collision = 0;

float ps_r__GLOD_ssa_start = 256.f;
float ps_r__GLOD_ssa_end = 64.f;
float ps_r__LOD = 0.75f;
//float ps_r__LOD_Power = 1.5f;
float ps_r__ssaDISCARD = 3.5f; // RO
float ps_r__ssaDONTSORT = 32.f; // RO
float ps_r__ssaHZBvsTEX = 96.f; // RO

int ps_r__tf_Anisotropic = 8;
float ps_r__tf_Mipbias = 0.0f;

int ps_r__clear_models_on_unload = 0; // Alundaio

// R1
float ps_r1_ssaLOD_A = 64.f;
float ps_r1_ssaLOD_B = 48.f;
Flags32 ps_r1_flags = {R1FLAG_DLIGHTS}; // r1-only
float ps_r1_lmodel_lerp = 0.1f;
float ps_r1_dlights_clip = 40.f;
float ps_r1_pps_u = 0.f;
float ps_r1_pps_v = 0.f;
int ps_r1_force_geomx = 0;

// R1-specific
int ps_r1_GlowsPerFrame = 16; // r1-only
float ps_r1_fog_luminance = 1.1f; // r1-only
int ps_r1_SoftwareSkinning = 0; // r1-only

// R2
bool ps_r2_sun_static = false;
bool ps_r2_advanced_pp = true; // advanced post process and effects

float ps_r2_ssaLOD_A = 64.f;
float ps_r2_ssaLOD_B = 48.f;

// R2-specific
Flags32 ps_r2_ls_flags = {R2FLAG_SUN | R2FLAG_SUN_DETAILS
    //| R2FLAG_SUN_IGNORE_PORTALS
    | R2FLAG_EXP_DONT_TEST_UNSHADOWED | R2FLAG_USE_NVSTENCIL | R2FLAG_EXP_SPLIT_SCENE | R2FLAG_EXP_MT_CALC |
    R3FLAG_DYN_WET_SURF | R3FLAG_VOLUMETRIC_SMOKE
    //| R3FLAG_MSAA
    //| R3FLAG_MSAA_OPT
    | R3FLAG_GBUFFER_OPT | R2FLAG_DETAIL_BUMP | R2FLAG_DOF | R2FLAG_SOFT_PARTICLES | R2FLAG_SOFT_WATER |
    R2FLAG_STEEP_PARALLAX | R2FLAG_SUN_FOCUS | R2FLAG_SUN_TSM | R2FLAG_VOLUMETRIC_LIGHTS};

Flags32 ps_r2_ls_flags_ext = {
    /*R2FLAGEXT_SSAO_OPT_DATA |*/ R2FLAGEXT_SSAO_HALF_DATA | R2FLAGEXT_ENABLE_TESSELLATION | R3FLAGEXT_SSR_HALF_DEPTH |
    R3FLAGEXT_SSR_JITTER};

float ps_r2_df_parallax_h = 0.02f;
float ps_r2_df_parallax_range = 75.f;
float ps_r2_ls_dsm_kernel = .7f; // r2-only
float ps_r2_ls_psm_kernel = .7f; // r2-only
float ps_r2_ls_ssm_kernel = .7f; // r2-only
Fvector ps_r2_aa_barier = {.8f, .1f, 0}; // r2-only
Fvector ps_r2_aa_weight = {.25f, .25f, 0}; // r2-only
float ps_r2_aa_kernel = .5f; // r2-only
float ps_r2_mblur = .0f; // .5f
int ps_r2_GI_depth = 1; // 1..5
int ps_r2_GI_photons = 16; // 8..64
float ps_r2_GI_clip = EPS_L; // EPS
float ps_r2_GI_refl = .9f; // .9f
float ps_r2_ls_depth_scale = 1.00001f; // 1.00001f
float ps_r2_ls_depth_bias = -0.0003f; // -0.0001f
float ps_r2_ls_squality = 1.0f; // 1.00f
float ps_r2_sun_tsm_projection = 0.3f; // 0.18f
float ps_r2_sun_tsm_bias = -0.2f;
float ps_r2_sun_near = 20.f; // 12.0f
float ps_r2_sun_near_border = 0.75f; // 1.0f
float ps_r2_sun_far = 100.f; // 180.f
float ps_r2_sun_depth_far_scale = 1.00000f; // 1.00001f
float ps_r2_sun_depth_far_bias = -0.00002f; // -0.0000f
float ps_r2_sun_depth_near_scale = 1.0000f; // 1.00001f
float ps_r2_sun_depth_near_bias = 0.00001f; // -0.00005f
float ps_r2_sun_lumscale = 1.0f; // 1.0f
float ps_r2_sun_lumscale_hemi = 1.0f; // 1.0f
float ps_r2_sun_lumscale_amb = 1.0f;
float ps_r2_gmaterial = 2.2f; //
float ps_r2_zfill = 0.25f; // .1f

float ps_r2_dhemi_sky_scale = 0.08f; // 1.5f
float ps_r2_dhemi_light_scale = 0.2f;
float ps_r2_dhemi_light_flow = 0.1f;
int ps_r2_dhemi_count = 5; // 5
int ps_r2_wait_sleep = 0;
int ps_r2_wait_timeout = 500;

float ps_r2_lt_smooth = 1.f; // 1.f
float ps_r2_slight_fade = 0.5f; // 1.f

//  x - min (0), y - focus (1.4), z - max (100)
Fvector3 ps_r2_dof = Fvector3().set(-1.25f, 1.4f, 600.f);
float ps_r2_dof_sky = 30; //    distance to sky
float ps_r2_dof_kernel_size = 5.0f; //  7.0f

float ps_r3_dyn_wet_surf_near = 5.f; // 10.0f
float ps_r3_dyn_wet_surf_far = 20.f; // 30.0f
int ps_r3_dyn_wet_surf_sm_res = 256; // 256

int ps_r4_debug_gpu_culling = 0;

#if defined(XR_PLATFORM_WINDOWS)
u32 ps_fg_render_mode = FG_RENDER_DX12;
#elif defined(XR_PLATFORM_APPLE)
u32 ps_fg_render_mode = FG_RENDER_METAL;
#else
u32 ps_fg_render_mode = FG_RENDER_VULKAN;
#endif

int ps_fg_hot_reload_shaders = 0;
int ps_fg_retina = 1;
const xr_token fg_render_mode_token[] = {
    {"dx12", FG_RENDER_DX12},
#if !defined(XR_PLATFORM_APPLE)
    {"vulkan", FG_RENDER_VULKAN},
#endif
#if defined(XRAY_USE_METAL)
    {"metal", FG_RENDER_METAL},
#endif
    {nullptr, 0}
};

int   ps_r_cluster_tris  = 256;
int   ps_r_cluster_merge = 1;
int   ps_r_cluster_cache = 1;
int   ps_r_cluster_debug = 0;
float ps_r_cluster_lod   = 4.0f;
float ps_r_cluster_fade  = 0.25f;
int   ps_r_geo_paging      = 1;
int   ps_r_geo_page_budget = 96;
int   ps_r_geo_page_reads  = 48;
int   ps_r_geo_page_upload = 6144;
int   ps_r_geo_page_stats  = 0;
float ps_r_ssa_px        = 2.0f;

int   ps_r_sun_shadow_debug    = 0;
u32   ps_r_tonemap             = 1;
const xr_token r_tonemap_token[] = {{"none", 0}, {"neutral", 1}, {"agx", 2}, {"aces", 3}, {nullptr, 0}};
int   ps_r_exposure_auto       = 1;
float ps_r_exposure_compensation = 0.0f;
float ps_r_exposure_min_ev     = -1.5f;
float ps_r_exposure_max_ev     = 2.5f;
float ps_r_exposure_speed_up   = 1.0f;
float ps_r_exposure_speed_down = 3.0f;
float ps_r_bloom_intensity     = 0.04f;
int   ps_r_mfx                 = 1; // MetalFX temporal upscaling
float ps_r_mfx_scale           = 1.5f; // display size / render size
int   ps_r_mfx_denoise         = 1; // MetalFX denoiser replaces the RTGI SVGF filter
int   ps_r_mfx_framegen        = 0; // MetalFX frame interpolation
int   ps_r_mfx_flip            = 0; // debug: 1 flip jitter X, 2 flip jitter Y, 4 negate motion
int   ps_r_upscaler            = 1; // 0=Off, 1=Auto (DLSS/MetalFX/FSR), 2=DLSS, 3=MetalFX, 4=FSR
int   ps_r_upscaler_quality    = 3; // 0=UltraPerf, 1=Perf, 2=Balanced, 3=Quality, 4=Native/DLAA
int   ps_r_dlss_rr             = 1; // NVIDIA DLSS Ray Reconstruction (denoiser + upscaler when RT active)
int   ps_r_dlss_fg             = 0; // NVIDIA DLSS Frame Generation
int   ps_r_dlss_auto_exposure  = 1; // Let DLSS estimate exposure internally
float ps_r_dlss_sharpness      = 0.0f;
int   ps_r_dlss_flip           = 0; // Debug: 1 flip jitter X, 2 flip jitter Y, 4 negate MV
int   ps_r_rt_di               = 0; // RT Direct Illumination & shadows (replaces raster DeferredLight DI)
int   ps_r_rt_reflections      = 0; // RT PBR & Water reflections (replaces raster water SSR & specular IBL)
int   ps_r_rt_ao               = 0; // RT Ambient Occlusion (replaces raster SSAO/HBAO/GTAO)
int   ps_r_rt_volumetrics      = 0; // RT Volumetric Fog & Sunshafts visibility (replaces VSM for volumetrics)
int   ps_r_rt_foliage_opacity  = 2; // 0=Exact alpha-test, 1=Stochastic, 2=Auto (Hardware OMM + Stochastic)
int   ps_r_taa                 = 1; // Native TAA (independent of upscalers)
float ps_r_taa_sharpness       = 0.25f;
float ps_r_ao_intensity        = 1.0f;
float ps_r_ao_radius           = 1.25f;
int   ps_r_hdr_output          = 0;
int   ps_r_volumetric_fog      = 1;
int   ps_r_volumetric_lights   = 1;
float ps_r_fog_density         = 1.0f;
int   ps_r_local_ibl           = 1;
float ps_r_hdr_paper_white     = 1.0f;
float ps_r_hdr_peak            = 0.0f;
float ps_r_sky_energy          = 1.5f;
float ps_r_sky_ground_albedo   = 0.25f;
int   ps_r_sky_ibl             = 1;
int   ps_r_vis_debug           = 0;
int   ps_r_mesh_shaders        = 0;
int   ps_r_vis_sw              = 1;
float ps_r_vis_sw_px           = 64.0f;
float ps_r_vis_sw_near         = 0.5f;
int   ps_r_vis_sw_grass        = 1;
int   ps_r_vsm_debug           = 0;
float ps_r_sky_probe_spacing   = 3.0f;
int   ps_r_sky_probe_rays      = 128;
int   ps_r_sky_probe_budget    = 16384;
int   ps_r_sky_probe_max       = 8388608;
float ps_r_sky_probe_ray_distance = 1000.0f;
float ps_r_sky_probe_backface  = 0.25f;
int   ps_r_sky_static_probes   = 0;
int   ps_r_sky_probe_debug     = 0;
int   ps_r_sky_probe_capture   = 0;
int   ps_r_sky_probe_debug_freeze = 0;
float ps_r_sky_probe_debug_range = 40.0f;
float ps_r_sky_probe_debug_radius = 0.15f;
float ps_r_vsm_base            = 24.0f;
int   ps_r_vsm_mark_half       = 1;
float ps_r_vsm_bias            = 0.0003f;
float ps_r_vsm_bias_dyn        = 0.00002f;
float ps_r_vsm_bias_min        = 0.00003f;
int   ps_r_vsm_soft            = 10;
int   ps_r_vsm_soft_search     = 5;
float ps_r_vsm_soft_angle      = 0.50f;
float ps_r_vsm_soft_range      = 32.0f;
float ps_r_vsm_soft_clamp      = 0.28f;
int   ps_r_vsm_cache           = 1;
int   ps_r_vsm_refresh_budget  = 16;
float ps_r_vsm_cluster_lod     = 1.0f;
float ps_r_vsm_raster_bias     = 0.5f;
float ps_r_vsm_raster_slope    = 1.5f;
int   ps_r_vsm_at              = 1;
int   ps_r_vsm_temporal        = 1;
float ps_r_vsm_ta_blend        = 0.9f;
float ps_r_vsm_ta_clamp        = 0.24f;
float ps_r_vsm_ta_motion       = 6.0f;
float ps_r_vsm_ta_motion_floor = 0.30f;
float ps_r_vsm_ta_carry        = 0.98f;
int   ps_r_vsm_dirty_budget    = 128;
float ps_r_vsm_ta_blend_dyn    = 0.35f;
int   ps_r_vsm_debug_dyn       = 0;
int   ps_r_vsm_load_freeze     = 1;
int   ps_r_vsm_hud             = 1;
float ps_r_vsm_hud_bias        = 0.0015f;

int   ps_r_local_shadow_spots  = 16;
int   ps_r_local_shadow_points = 40;
float ps_r_local_shadow_bias   = 0.04f;
float ps_r_local_shadow_hud_bias = 0.002f;
int   ps_r_local_shadow_debug  = 0;
int   ps_r_local_shadow_pairs_budget = 65536;
float ps_r_local_shadow_range  = 100.0f;
float ps_r_local_shadow_min_px = 12.0f;
float ps_r_local_shadow_texel_ratio = 1.0f;

int   ps_r_smoke_trail_enabled  = 1;
float ps_r_smoke_max_emit_rate  = 45.f;
float ps_r_smoke_point_lifetime = 2.5f;
float ps_r_smoke_max_width      = 0.04f;
float ps_r_smoke_gravity        = 0.15f;
float ps_r_smoke_buoyancy       = 1.0f;
float ps_r_smoke_turbulence     = 0.8f;

u32 ps_steep_parallax = 0;
int ps_r__detail_radius = 49;
int ps_r__detail_gpu = 1;

u32 dm_size = 24;
u32 dm_cache1_line = 12; //dm_size*2/dm_cache1_count
u32 dm_cache_line = 49; //dm_size+1+dm_size
u32 dm_cache_size = 2401; //dm_cache_line*dm_cache_line
float dm_fade = 47.5; //float(2*dm_size)-.5f;
u32 dm_current_size = 24;
u32 dm_current_cache1_line = 12; //dm_current_size*2/dm_cache1_count
u32 dm_current_cache_line = 49; //dm_current_size+1+dm_current_size
u32 dm_current_cache_size = 2401; //dm_current_cache_line*dm_current_cache_line
float dm_current_fade = 47.5; //float(2*dm_current_size)-.5f;

float ps_current_detail_density = 0.6f;
float ps_current_detail_height = 1.f;

int ps_r2_mt_calculate = 1;
int ps_r2_mt_render = 1;

xr_token ext_quality_token[] = {{"qt_off", 0}, {"qt_low", 1}, {"qt_medium", 2},
    {"qt_high", 3}, {"qt_extreme", 4}, {nullptr, 0}};
//-AVO

//- Mad Max
float ps_r2_gloss_factor = 4.0f;
//- Mad Max

//AVO: detail draw radius
class CCC_detail_radius : public CCC_Integer
{
public:
    void apply()
    {
        dm_current_size = iFloor((float)ps_r__detail_radius / 4) * 2;
        dm_current_cache1_line = dm_current_size * 2 / 4; // assuming cache1_count = 4
        dm_current_cache_line = dm_current_size + 1 + dm_current_size;
        dm_current_cache_size = dm_current_cache_line * dm_current_cache_line;
        dm_current_fade = float(2 * dm_current_size) - .5f;
    }

    CCC_detail_radius(LPCSTR N, int* V, int _min = 0, int _max = 999) : CCC_Integer(N, V, _min, _max) {};

    void Execute(LPCSTR args) override
    {
        CCC_Integer::Execute(args);
        apply();
    }

    void GetStatus(TStatus& S) override
    {
        CCC_Integer::GetStatus(S);
    }
};
//-AVO

class CCC_tf_Aniso : public CCC_Integer
{
public:
    CCC_tf_Aniso(LPCSTR N, int* v) : CCC_Integer(N, v, 1, 16) {}
};
class CCC_tf_MipBias : public CCC_Float
{
public:
    CCC_tf_MipBias(LPCSTR N, float* v) : CCC_Float(N, v, -3.f, +3.f) {}
};
class CCC_R2GM : public CCC_Float
{
public:
    CCC_R2GM(LPCSTR N, float* v) : CCC_Float(N, v, 0.f, 4.f) { *v = 0; };
    virtual void Execute(LPCSTR args)
    {
        if (0 == xr_strcmp(args, "on"))
        {
            ps_r2_ls_flags.set(R2FLAG_GLOBALMATERIAL, TRUE);
        }
        else if (0 == xr_strcmp(args, "off"))
        {
            ps_r2_ls_flags.set(R2FLAG_GLOBALMATERIAL, FALSE);
        }
        else
        {
            CCC_Float::Execute(args);
            if (ps_r2_ls_flags.test(R2FLAG_GLOBALMATERIAL))
            {
                static LPCSTR name[4] = {"oren", "blin", "phong", "metal"};
                float mid = *value;
                int m0 = iFloor(mid) % 4;
                int m1 = (m0 + 1) % 4;
                float frc = mid - float(iFloor(mid));
                Msg("* material set to [%s]-[%s], with lerp of [%f]", name[m0], name[m1], frc);
            }
        }
    }
};
class CCC_Screenshot : public IConsole_Command
{
public:
    CCC_Screenshot(LPCSTR N) : IConsole_Command(N){};
    virtual void Execute(LPCSTR args)
    {
        if (GEnv.isDedicatedServer)
            return;

        string_path name;
        name[0] = 0;
        sscanf(args, "%s", name);
        LPCSTR image = xr_strlen(name) ? name : 0;
        RImplementation.Screenshot(IRender::SM_NORMAL, image);
    }
};

class CCC_ModelPoolStat : public IConsole_Command
{
public:
    CCC_ModelPoolStat(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; };
    virtual void Execute(LPCSTR /*args*/) { g_pModelPool->dump(); }
};

class CCC_SkyProbeRebake : public IConsole_Command
{
public:
    CCC_SkyProbeRebake(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; };
    virtual void Execute(LPCSTR /*args*/) { xray::render::fg::passes::RequestSkyVisibilityRebake(); }
};

class CCC_HdrOutput : public CCC_Integer
{
public:
    CCC_HdrOutput(LPCSTR N, int* V, int _min, int _max) : CCC_Integer(N, V, _min, _max) {}
    void Info(TInfo& I) override { xr_strcpy(I, "0 SDR swapchain, 1 HDR/EDR swapchain"); }
};

class CCC_HdrPaperWhite : public CCC_Float
{
public:
    CCC_HdrPaperWhite(LPCSTR N, float* V, float _min, float _max) : CCC_Float(N, V, _min, _max) {}
    void Info(TInfo& I) override { xr_strcpy(I, "SDR/UI brightness, 1 = display SDR white"); }
};

class CCC_HdrPeak : public CCC_Float
{
public:
    CCC_HdrPeak(LPCSTR N, float* V, float _min, float _max) : CCC_Float(N, V, _min, _max) {}
    void Info(TInfo& I) override { xr_strcpy(I, "linear HDR headroom multiplier (1=SDR white, ~4=1000 nits, 0=auto)"); }
};

class CCC_SSAO_Mode : public CCC_Token
{
public:
    CCC_SSAO_Mode(LPCSTR N, u32* V, const xr_token* T) : CCC_Token(N, V, T){};

    virtual void Execute(LPCSTR args)
    {
        CCC_Token::Execute(args);

        switch (*value)
        {
        case ssao_mode_off:
        {
            ps_r_ssao = 0;
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
            break;
        }
        case ssao_mode_default:
        {
            if (ps_r_ssao == 0)
            {
                ps_r_ssao = 1;
            }
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HALF_DATA, 0);
            break;
        }
        case ssao_mode_hdao:
        {
            if (ps_r_ssao == 0)
            {
                ps_r_ssao = 1;
            }
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 1);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_OPT_DATA, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HALF_DATA, 0);
            break;
        }
        case ssao_mode_hbao:
        {
            if (ps_r_ssao == 0)
            {
                ps_r_ssao = 1;
            }
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 1);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_OPT_DATA, 1);
            break;
        }
        case ssao_mode_gtao:
        {
            if (ps_r_ssao == 0)
            {
                ps_r_ssao = 3;
            }
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_OPT_DATA, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HALF_DATA, 0);
            break;
        }
        }
    }
};

//-----------------------------------------------------------------------
class CCC_Preset : public CCC_Token
{
public:
    CCC_Preset(LPCSTR N, u32* V, const xr_token* T) : CCC_Token(N, V, T){};

    virtual void Execute(LPCSTR args)
    {
        CCC_Token::Execute(args);
        string_path _cfg;
        string_path cmd;

        switch (*value)
        {
        case 0: xr_strcpy(_cfg, "rspec_minimum.ltx"); break;
        case 1: xr_strcpy(_cfg, "rspec_low.ltx"); break;
        case 2: xr_strcpy(_cfg, "rspec_default.ltx"); break;
        case 3: xr_strcpy(_cfg, "rspec_high.ltx"); break;
        case 4: xr_strcpy(_cfg, "rspec_extreme.ltx"); break;
        }
        FS.update_path(_cfg, "$game_config$", _cfg);
        strconcat(sizeof(cmd), cmd, "cfg_load", " ", _cfg);
        Console->Execute(cmd);
    }
};

class CCC_memory_stats : public IConsole_Command
{
public:
    CCC_memory_stats(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = true; }
    virtual void Execute(LPCSTR) {}
};

class CCC_DumpResources final : public IConsole_Command
{
public:
    CCC_DumpResources(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }

    void Execute(pcstr /*args*/) override
    {
        g_pModelPool->dump();
        RImplementation.Resources->Dump(false);
    }
};

class CCC_MotionsStat final : public IConsole_Command
{
public:
    CCC_MotionsStat(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }

    void Execute(pcstr /*args*/) override
    {
        XRay::Animation::DumpOzzAnimationStats();
    }
};

class CCC_TexturesStat final : public IConsole_Command
{
public:
    CCC_TexturesStat(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }

    void Execute(pcstr /*args*/) override
    {
        RImplementation.Resources->_DumpMemoryUsage();
    }
};

#if RENDER == R_R4
class CCC_TestSlangCompiler final : public IConsole_Command
{
public:
    CCC_TestSlangCompiler(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }

    void Execute(pcstr args) override
    {
        Msg("=== [SLANG COMPILER TEST] Running tests ===");
        bool success = xray::render::SlangCompilerTest::RunTest();

        if (success)
            Msg("* [SLANG COMPILER TEST] ALL TESTS PASSED");
        else
            Msg("! [SLANG COMPILER TEST] SOME TESTS FAILED");
    }
};
#endif

#if RENDER != R_R1
class CCC_BuildSSA : public IConsole_Command
{
public:
    CCC_BuildSSA(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; };
    virtual void Execute(LPCSTR /*args*/)
    {
        r_pixel_calculator c;
        c.run();
    }
};
#endif

class CCC_DofFar : public CCC_Float
{
public:
    CCC_DofFar(LPCSTR N, float* V, float _min = 0.0f, float _max = 10000.0f) : CCC_Float(N, V, _min, _max) {}
    virtual void Execute(LPCSTR args)
    {
        float v = float(atof(args));

        if (v < ps_r2_dof.y + 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value greater or equal to r2_dof_focus+0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_focus");
        }
        else
        {
            CCC_Float::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }

    //  CCC_Dof should save all data as well as load from config
    virtual void Save(IWriter* /*F*/) { ; }
};

class CCC_DofNear : public CCC_Float
{
public:
    CCC_DofNear(LPCSTR N, float* V, float _min = 0.0f, float _max = 10000.0f) : CCC_Float(N, V, _min, _max) {}
    virtual void Execute(LPCSTR args)
    {
        float v = float(atof(args));

        if (v > ps_r2_dof.y - 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value less or equal to r2_dof_focus-0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_focus");
        }
        else
        {
            CCC_Float::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }

    // CCC_Dof should save all data as well as load from config
    virtual void Save(IWriter* /*F*/) { ; }
};

class CCC_DofFocus : public CCC_Float
{
public:
    CCC_DofFocus(LPCSTR N, float* V, float _min = 0.0f, float _max = 10000.0f) : CCC_Float(N, V, _min, _max) {}
    virtual void Execute(LPCSTR args)
    {
        float v = float(atof(args));

        if (v > ps_r2_dof.z - 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value less or equal to r2_dof_far-0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_far");
        }
        else if (v < ps_r2_dof.x + 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value greater or equal to r2_dof_far-0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_near");
        }
        else
        {
            CCC_Float::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }

    //  CCC_Dof should save all data as well as load from config
    virtual void Save(IWriter* /*F*/) { ; }
};

class CCC_Dof : public CCC_Vector3
{
public:
    CCC_Dof(LPCSTR N, Fvector* V, const Fvector _min, const Fvector _max) : CCC_Vector3(N, V, _min, _max) { ; }
    virtual void Execute(LPCSTR args)
    {
        Fvector v;
        if (3 != sscanf(args, "%f,%f,%f", &v.x, &v.y, &v.z))
            InvalidSyntax();
        else if ((v.x > v.y - 0.1f) || (v.z < v.y + 0.1f))
        {
            InvalidSyntax();
            Msg("x <= y - 0.1");
            Msg("y <= z - 0.1");
        }
        else
        {
            CCC_Vector3::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }
    virtual void GetStatus(TStatus& S) { xr_sprintf(S, "%f,%f,%f", value->x, value->y, value->z); }
    virtual void Info(TInfo& I)
    {
        xr_sprintf(I, "vector3 in range [%f,%f,%f]-[%f,%f,%f]", min.x, min.y, min.z, max.x, max.y, max.z);
    }
};

//  Allow real-time fog config reload

//-----------------------------------------------------------------------
void xrRender_initconsole()
{
    ZoneScoped;

    CMD3(CCC_Preset, "_preset", &ps_Preset, qpreset_token);

    CMD4(CCC_Integer, "rs_skeleton_update", &psSkeletonUpdate, 2, 128);
#ifndef MASTER_GOLD
    CMD1(CCC_DumpResources, "dump_resources");
    CMD1(CCC_MotionsStat, "stat_motions");
    CMD1(CCC_TexturesStat, "stat_textures");
#endif

    CMD4(CCC_Float, "r__dtex_range", &r__dtex_range, 5, 175);

    // Common
    CMD1(CCC_Screenshot, "screenshot");

#ifdef DEBUG
#if RENDER != R_R1
    CMD1(CCC_BuildSSA, "build_ssa");
#endif
    CMD4(CCC_Integer, "r__lsleep_frames", &ps_r__LightSleepFrames, 4, 30);
    CMD4(CCC_Float, "r__ssa_glod_start", &ps_r__GLOD_ssa_start, 128, 512);
    CMD4(CCC_Float, "r__ssa_glod_end", &ps_r__GLOD_ssa_end, 16, 96);
    CMD4(CCC_Float, "r__wallmark_shift_pp", &ps_r__WallmarkSHIFT, 0.0f, 1.f);
    CMD4(CCC_Float, "r__wallmark_shift_v", &ps_r__WallmarkSHIFT_V, 0.0f, 1.f);
    CMD1(CCC_ModelPoolStat, "stat_models");
#endif // DEBUG
    CMD4(CCC_Float, "r__wallmark_ttl", &ps_r__WallmarkTTL, 1.0f, 10.f * 60.f);
    CMD4(CCC_Integer, "r4_skeleton_wallmark_mode", &ps_r4_skeleton_wallmark_mode, 0, 1);
    CMD4(CCC_Integer, "r_gpu_particle_debug_collision", &ps_r_gpu_particle_debug_collision, 0, 1);

    CMD4(CCC_Integer, "r__supersample", &ps_r__Supersample, 1, 8);

    CMD4(CCC_Float, "r__geometry_lod", &ps_r__LOD, 0.1f, 2.f);
    //CMD4(CCC_Float, "r__geometry_lod_pow", &ps_r__LOD_Power, 0, 2);

    CMD4(CCC_Float, "r__detail_density", &ps_current_detail_density/*&ps_r__Detail_density*/, 0.04f, 0.99f);
    CMD4(CCC_detail_radius, "r__detail_radius", &ps_r__detail_radius, 49, 600);
    CMD4(CCC_Float, "r__detail_height", &ps_r__Detail_height, 1, 2);
    CMD4(CCC_Integer, "r__detail_gpu", &ps_r__detail_gpu, 0, 1);
    CMD4(CCC_Float, "r3_grass_interaction_strength", &ps_r3_grass_interaction_displacement, 0.f, 3.f);
    CMD4(CCC_Float, "r3_grass_interaction_radius", &ps_r3_grass_interaction_radius_scale, 0.5f, 3.f);
    CMD4(CCC_Float, "r3_grass_interaction_frequency", &ps_r3_grass_interaction_frequency, 0.2f, 5.f);
    CMD4(CCC_Float, "r3_grass_interaction_damping", &ps_r3_grass_interaction_damping, 0.01f, 0.98f);
    CMD4(CCC_Integer, "r3_grass_interaction_debug", &ps_r3_grass_interaction_debug, 0, 1);
    CMD4(CCC_Float, "r_foliage_sss_sigma", &ps_r_foliage_sss_sigma, 0.f, 20.f);
    CMD4(CCC_Float, "r_foliage_sss_blade", &ps_r_foliage_sss_blade, 0.f, 1.f);
    CMD4(CCC_Float, "r_foliage_sss_tuft", &ps_r_foliage_sss_tuft, 0.f, 1.f);
    CMD4(CCC_Float, "r_foliage_sss_tree", &ps_r_foliage_sss_tree, 0.f, 1.f);
    CMD4(CCC_Float, "r_foliage_sss_ambient", &ps_r_foliage_sss_ambient, 0.f, 2.f);
    CMD4(CCC_Float, "r_foliage_sss_forward", &ps_r_foliage_sss_forward, 0.f, 1.f);

#ifdef DEBUG
    CMD4(CCC_Float, "r__detail_l_ambient", &ps_r__Detail_l_ambient, .5f, .95f);
    CMD4(CCC_Float, "r__detail_l_aniso", &ps_r__Detail_l_aniso, .1f, .5f);
#endif // DEBUG

    CMD3(CCC_Mask, "r__actor_shadow", &ps_r__common_flags, RFLAG_ACTOR_SHADOW);

    CMD2(CCC_tf_Aniso, "r__tf_aniso", &ps_r__tf_Anisotropic); // {1..16}
    CMD2(CCC_tf_MipBias, "r1_tf_mipbias", &ps_r__tf_Mipbias); // {-3 +3}
    CMD2(CCC_tf_MipBias, "r2_tf_mipbias", &ps_r__tf_Mipbias); // {-3 +3}

    CMD4(CCC_Integer, "r__clear_models_on_unload", &ps_r__clear_models_on_unload, 0, 1); // Alundaio

    // R1
    CMD4(CCC_Float, "r1_ssa_lod_a", &ps_r1_ssaLOD_A, 16, 96);
    CMD4(CCC_Float, "r1_ssa_lod_b", &ps_r1_ssaLOD_B, 16, 64);
    CMD4(CCC_Float, "r1_lmodel_lerp", &ps_r1_lmodel_lerp, 0, 0.333f);
    CMD3(CCC_Mask, "r1_dlights", &ps_r1_flags, R1FLAG_DLIGHTS);
    CMD4(CCC_Float, "r1_dlights_clip", &ps_r1_dlights_clip, 10.f, 150.f);
    CMD4(CCC_Float, "r1_pps_u", &ps_r1_pps_u, -1.f, +1.f);
    CMD4(CCC_Float, "r1_pps_v", &ps_r1_pps_v, -1.f, +1.f);
    CMD4(CCC_Integer, "r1_force_geomx", &ps_r1_force_geomx, 0, 1);

    // R1-specific
    CMD4(CCC_Integer, "r1_glows_per_frame", &ps_r1_GlowsPerFrame, 2, 32);
    CMD3(CCC_Mask, "r1_detail_textures", &ps_r2_ls_flags, R1FLAG_DETAIL_TEXTURES);

    CMD4(CCC_Float, "r1_fog_luminance", &ps_r1_fog_luminance, 0.2f, 5.f);

    // Software Skinning
    // 0 - disabled (renderer can override)
    // 1 - enabled
    // 2 - forced hardware skinning (renderer can not override)
    CMD4(CCC_Integer, "r1_software_skinning", &ps_r1_SoftwareSkinning, 0, 2);

    CMD3(CCC_Mask, "r1_ffp", &ps_r1_flags, R1FLAG_FFP);
    CMD3(CCC_Mask, "r1_ffp_lightmaps", &ps_r1_flags, R1FLAG_FFP_LIGHTMAPS);

    // R2
    CMD4(CCC_Float, "r2_ssa_lod_a", &ps_r2_ssaLOD_A, 16, 96);
    CMD4(CCC_Float, "r2_ssa_lod_b", &ps_r2_ssaLOD_B, 32, 64);

    // R2-specific
    CMD2(CCC_R2GM, "r2em", &ps_r2_gmaterial);
    CMD4(CCC_Float, "r2_ls_dsm_kernel", &ps_r2_ls_dsm_kernel, .1f, 3.f);
    CMD4(CCC_Float, "r2_ls_psm_kernel", &ps_r2_ls_psm_kernel, .1f, 3.f);
    CMD4(CCC_Float, "r2_ls_ssm_kernel", &ps_r2_ls_ssm_kernel, .1f, 3.f);
    CMD4(CCC_Float, "r2_ls_squality", &ps_r2_ls_squality, .5f, 1.f);

    CMD3(CCC_Mask, "r2_zfill", &ps_r2_ls_flags, R2FLAG_ZFILL);
    CMD4(CCC_Float, "r2_zfill_depth", &ps_r2_zfill, .001f, .5f);
    CMD3(CCC_Mask, "r2_allow_r1_lights", &ps_r2_ls_flags, R2FLAG_R1LIGHTS);

    //- Mad Max
    CMD4(CCC_Float, "r2_gloss_factor", &ps_r2_gloss_factor, .0f, 10.f);
//- Mad Max

#ifdef DEBUG
    CMD3(CCC_Mask, "r2_use_nvdbt", &ps_r2_ls_flags, R2FLAG_USE_NVDBT);
    CMD3(CCC_Mask, "r2_mt", &ps_r2_ls_flags, R2FLAG_EXP_MT_CALC);
#endif // DEBUG

    CMD3(CCC_Mask, "r2_sun", &ps_r2_ls_flags, R2FLAG_SUN);
    CMD3(CCC_Mask, "r2_sun_details", &ps_r2_ls_flags, R2FLAG_SUN_DETAILS);
    CMD3(CCC_Mask, "r2_sun_focus", &ps_r2_ls_flags, R2FLAG_SUN_FOCUS);
    //CMD3(CCC_Mask, "r2_sun_static", &ps_r2_ls_flags, R2FLAG_SUN_STATIC);
    //CMD3(CCC_Mask, "r2_exp_splitscene", &ps_r2_ls_flags, R2FLAG_EXP_SPLIT_SCENE);
    //CMD3(CCC_Mask, "r2_exp_donttest_uns", &ps_r2_ls_flags, R2FLAG_EXP_DONT_TEST_UNSHADOWED);
    CMD3(CCC_Mask, "r2_exp_donttest_shad", &ps_r2_ls_flags, R2FLAG_EXP_DONT_TEST_SHADOWED);

    CMD3(CCC_Mask, "r2_sun_tsm", &ps_r2_ls_flags, R2FLAG_SUN_TSM);
    CMD4(CCC_Float, "r2_sun_tsm_proj", &ps_r2_sun_tsm_projection, .001f, 0.8f);
    CMD4(CCC_Float, "r2_sun_tsm_bias", &ps_r2_sun_tsm_bias, -0.5, +0.5);
    CMD4(CCC_Float, "r2_sun_near", &ps_r2_sun_near, 1.f, 150.f); //AVO: extended from 50.f to 150.f
#if RENDER != R_R1
    CMD4(CCC_Float, "r2_sun_far", &ps_r2_sun_far, 51.f, 180.f);
#endif
    CMD4(CCC_Float, "r2_sun_near_border", &ps_r2_sun_near_border, .5f, 1.0f);
    CMD4(CCC_Float, "r2_sun_depth_far_scale", &ps_r2_sun_depth_far_scale, 0.5, 1.5);
    CMD4(CCC_Float, "r2_sun_depth_far_bias", &ps_r2_sun_depth_far_bias, -0.5, +0.5);
    CMD4(CCC_Float, "r2_sun_depth_near_scale", &ps_r2_sun_depth_near_scale, 0.5, 1.5);
    CMD4(CCC_Float, "r2_sun_depth_near_bias", &ps_r2_sun_depth_near_bias, -0.5, +0.5);
    CMD4(CCC_Float, "r2_sun_lumscale", &ps_r2_sun_lumscale, -1.0, +3.0);
    CMD4(CCC_Float, "r2_sun_lumscale_hemi", &ps_r2_sun_lumscale_hemi, 0.0, +3.0);
    CMD4(CCC_Float, "r2_sun_lumscale_amb", &ps_r2_sun_lumscale_amb, 0.0, +3.0);

    CMD3(CCC_Mask, "r2_aa", &ps_r2_ls_flags, R2FLAG_AA);
    CMD4(CCC_Float, "r2_aa_kernel", &ps_r2_aa_kernel, 0.3f, 0.7f);
    CMD4(CCC_Float, "r2_mblur", &ps_r2_mblur, 0.0f, 1.0f);

    CMD3(CCC_Mask, "r2_gi", &ps_r2_ls_flags, R2FLAG_GI);
    CMD4(CCC_Float, "r2_gi_clip", &ps_r2_GI_clip, EPS, 0.1f);
    CMD4(CCC_Integer, "r2_gi_depth", &ps_r2_GI_depth, 1, 5);
    CMD4(CCC_Integer, "r2_gi_photons", &ps_r2_GI_photons, 8, 256);
    CMD4(CCC_Float, "r2_gi_refl", &ps_r2_GI_refl, EPS_L, 0.99f);

    CMD4(CCC_Integer, "r2_wait_sleep", &ps_r2_wait_sleep, 0, 1);
    CMD4(CCC_Integer, "r2_wait_timeout", &ps_r2_wait_timeout, 100, 1000);

#ifndef MASTER_GOLD
    CMD4(CCC_Integer, "r2_dhemi_count", &ps_r2_dhemi_count, 4, 25);
    CMD4(CCC_Float, "r2_dhemi_sky_scale", &ps_r2_dhemi_sky_scale, 0.0f, 100.f);
    CMD4(CCC_Float, "r2_dhemi_light_scale", &ps_r2_dhemi_light_scale, 0, 100.f);
    CMD4(CCC_Float, "r2_dhemi_light_flow", &ps_r2_dhemi_light_flow, 0, 1.f);
    CMD4(CCC_Float, "r2_dhemi_smooth", &ps_r2_lt_smooth, 0.f, 10.f);
    CMD3(CCC_Mask, "rs_hom_depth_draw", &ps_r2_ls_flags_ext, R_FLAGEXT_HOM_DEPTH_DRAW);
    CMD3(CCC_Mask, "r2_shadow_cascede_zcul", &ps_r2_ls_flags_ext, R2FLAGEXT_SUN_ZCULLING);
    CMD3(CCC_Mask, "r2_shadow_cascede_old", &ps_r2_ls_flags_ext, R2FLAGEXT_SUN_OLD);

#endif // DEBUG

    CMD4(CCC_Float, "r2_ls_depth_scale", &ps_r2_ls_depth_scale, 0.5, 1.5);
    CMD4(CCC_Float, "r2_ls_depth_bias", &ps_r2_ls_depth_bias, -0.5, +0.5);

    CMD4(CCC_Float, "r2_parallax_h", &ps_r2_df_parallax_h, .0f, .5f);
    //  CMD4(CCC_Float,     "r2_parallax_range",    &ps_r2_df_parallax_range,   5.0f,   175.0f  );

    CMD4(CCC_Float, "r2_slight_fade", &ps_r2_slight_fade, .2f, 1.f);
    CMD3(CCC_Token, "r2_smap_size", &ps_r2_smapsize, qsmapsize_token);

    Fvector tw_min, tw_max;
    tw_min.set(0, 0, 0);
    tw_max.set(1, 1, 1);
    CMD4(CCC_Vector3, "r2_aa_break", &ps_r2_aa_barier, tw_min, tw_max);
    CMD4(CCC_Vector3, "r_foliage_sss_tint", &ps_r_foliage_sss_tint, tw_min, tw_max);

    tw_min.set(0, 0, 0);
    tw_max.set(1, 1, 1);
    CMD4(CCC_Vector3, "r2_aa_weight", &ps_r2_aa_weight, tw_min, tw_max);

    // Igor: Depth of field
    tw_min.set(-10000, -10000, 0);
    tw_max.set(10000, 10000, 10000);
    CMD4(CCC_Dof, "r2_dof", &ps_r2_dof, tw_min, tw_max);
    CMD4(CCC_DofNear, "r2_dof_near", &ps_r2_dof.x, tw_min.x, tw_max.x);
    CMD4(CCC_DofFocus, "r2_dof_focus", &ps_r2_dof.y, tw_min.y, tw_max.y);
    CMD4(CCC_DofFar, "r2_dof_far", &ps_r2_dof.z, tw_min.z, tw_max.z);

    CMD4(CCC_Float, "r2_dof_kernel", &ps_r2_dof_kernel_size, .0f, 10.f);
    CMD4(CCC_Float, "r2_dof_sky", &ps_r2_dof_sky, -10000.f, 10000.f);
    CMD3(CCC_Mask, "r2_dof_enable", &ps_r2_ls_flags, R2FLAG_DOF);

    //float ps_r2_dof_near = 0.f; // 0.f
    //float ps_r2_dof_focus = 1.4f; // 1.4f

    CMD3(CCC_Mask, "r2_volumetric_lights", &ps_r2_ls_flags, R2FLAG_VOLUMETRIC_LIGHTS);
    //CMD3(CCC_Mask, "r2_sun_shafts", &ps_r2_ls_flags, R2FLAG_SUN_SHAFTS);
    CMD3(CCC_Token, "r2_sun_shafts", &ps_r_sun_shafts, qsun_shafts_token);
    CMD3(CCC_SSAO_Mode, "r2_ssao_mode", &ps_r_ssao_mode, qssao_mode_token);
    CMD3(CCC_Token, "r2_ssao", &ps_r_ssao, qssao_token);
    CMD3(CCC_Mask, "r2_ssao_blur", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_BLUR); // Need restart
    CMD3(CCC_Mask, "r2_ssao_opt_data", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_OPT_DATA); // Need restart
    CMD3(CCC_Mask, "r2_ssao_half_data", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_HALF_DATA); // Need restart
    CMD3(CCC_Mask, "r2_ssao_hbao", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_HBAO); // Need restart
    CMD3(CCC_Mask, "r2_ssao_hdao", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_HDAO); // Need restart
    CMD3(CCC_Mask, "r4_enable_tessellation", &ps_r2_ls_flags_ext, R2FLAGEXT_ENABLE_TESSELLATION); // Need restart
    CMD3(CCC_Mask, "r4_wireframe", &ps_r2_ls_flags_ext, R2FLAGEXT_WIREFRAME); // Need restart
    CMD3(CCC_Mask, "r2_steep_parallax", &ps_r2_ls_flags, R2FLAG_STEEP_PARALLAX);
    CMD3(CCC_Mask, "r2_detail_bump", &ps_r2_ls_flags, R2FLAG_DETAIL_BUMP);

    CMD3(CCC_Token, "r2_sun_quality", &ps_r_sun_quality, qsun_quality_token);

    //Igor: need restart
    CMD3(CCC_Mask, "r2_soft_water", &ps_r2_ls_flags, R2FLAG_SOFT_WATER);
    CMD3(CCC_Mask, "r2_soft_particles", &ps_r2_ls_flags, R2FLAG_SOFT_PARTICLES);

    CMD3(CCC_Token, "r3_water_refl", &ps_r_water_reflection, qwater_reflection_quality_token);
    CMD3(CCC_Mask, "r3_water_refl_half_depth", &ps_r2_ls_flags_ext, R3FLAGEXT_SSR_HALF_DEPTH);
    CMD3(CCC_Mask, "r3_water_refl_jitter", &ps_r2_ls_flags_ext, R3FLAGEXT_SSR_JITTER);

    //CMD3(CCC_Mask, "r3_msaa", &ps_r2_ls_flags, R3FLAG_MSAA);
    CMD3(CCC_Token, "r3_msaa", &ps_r3_msaa, qmsaa_token);
    //CMD3(CCC_Mask, "r3_msaa_hybrid", &ps_r2_ls_flags, R3FLAG_MSAA_HYBRID);
    //CMD3(CCC_Mask, "r3_msaa_opt", &ps_r2_ls_flags, R3FLAG_MSAA_OPT);
    CMD3(CCC_Mask, "r3_gbuffer_opt", &ps_r2_ls_flags, R3FLAG_GBUFFER_OPT);
    CMD3(CCC_Mask, "r3_use_dx10_1", &ps_r2_ls_flags, (u32)R3FLAG_USE_DX10_1);
    //CMD3(CCC_Mask, "r3_msaa_alphatest", &ps_r2_ls_flags, (u32)R3FLAG_MSAA_ALPHATEST);
    CMD3(CCC_Token, "r3_msaa_alphatest", &ps_r3_msaa_atest, qmsaa__atest_token);
    CMD3(CCC_Token, "r3_minmax_sm", &ps_r3_minmax_sm, qminmax_sm_token);

//  Allow real-time fog config reload

    CMD3(CCC_Mask, "r3_dynamic_wet_surfaces", &ps_r2_ls_flags, R3FLAG_DYN_WET_SURF);
    CMD4(CCC_Float, "r3_dynamic_wet_surfaces_near", &ps_r3_dyn_wet_surf_near, 5, 70);
    CMD4(CCC_Float, "r3_dynamic_wet_surfaces_far", &ps_r3_dyn_wet_surf_far, 20, 100);
    CMD4(CCC_Integer, "r3_dynamic_wet_surfaces_sm_res", &ps_r3_dyn_wet_surf_sm_res, 64, 2048);

    CMD3(CCC_Mask, "r3_volumetric_smoke", &ps_r2_ls_flags, R3FLAG_VOLUMETRIC_SMOKE);
    CMD1(CCC_memory_stats, "render_memory_stats");

    //CMD3(CCC_Mask, "r2_sun_ignore_portals", &ps_r2_ls_flags, R2FLAG_SUN_IGNORE_PORTALS);

    CMD4(CCC_Integer, "r2_mt_calculate",    &ps_r2_mt_calculate, 0, 1);
#if RENDER == R_R4
    CMD4(CCC_Integer, "r2_mt_render",       &ps_r2_mt_render,    0, 1);
#endif

#if defined(USE_DX11)
    CMD4(CCC_Integer, "dm_debug_trails", &dm_debug_trails, 0, 1);
#if RENDER == R_R4
    CMD1(CCC_TestSlangCompiler, "test_slang_compiler");
#endif

#if RENDER == R_R4
    CMD4(CCC_Integer, "r4_use_pbr", &ps_r4_use_pbr, 0, 1);
    CMD4(CCC_Integer, "fg_pbr_diffuse_mode", &ps_fg_pbr_diffuse_mode, 0, 1);
    CMD4(CCC_Integer, "r4_debug_gpu_culling", &ps_r4_debug_gpu_culling, 0, 1);
    CMD4(CCC_Integer, "r_path_tracer_bounces", &ps_r_path_tracer_bounces, 1, 16);
    CMD4(CCC_Integer, "r_path_tracer_debug", &ps_r_path_tracer_debug, 0, 13);
    CMD4(CCC_Integer, "r_path_tracer_freeze", &ps_r_path_tracer_freeze, 0, 1);
    CMD4(CCC_Integer, "r_path_tracer_samples", &ps_r_path_tracer_samples, 0, 16777216);
    CMD4(CCC_Integer, "r_rt_max_null_events", &ps_r_rt_max_null_events, 1, 4096);
    CMD4(CCC_Integer, "r_rt_light_rays", &ps_r_rt_light_rays, 0, 2);
    CMD4(CCC_Float, "r_rt_sun_radius", &ps_r_rt_sun_radius, 0.0f, 5.0f);
    CMD4(CCC_Integer, "r_rt_gi", &ps_r_rt_gi, 0, 3);
    CMD4(CCC_Integer, "r_rt_di", &ps_r_rt_di, 0, 1);
    CMD4(CCC_Integer, "r_rt_reflections", &ps_r_rt_reflections, 0, 1);
    CMD4(CCC_Integer, "r_rt_ao", &ps_r_rt_ao, 0, 1);
    CMD4(CCC_Integer, "r_rt_volumetrics", &ps_r_rt_volumetrics, 0, 1);
    CMD4(CCC_Integer, "r_rt_foliage_opacity", &ps_r_rt_foliage_opacity, 0, 2);
    CMD4(CCC_Integer, "r_rt_gi_reconstruct", &ps_r_rt_gi_reconstruct, 0, 2);
    CMD4(CCC_Integer, "r_rt_gi_history", &ps_r_rt_gi_history, 1, 64);
    CMD4(CCC_Integer, "r_rt_gi_filter_passes", &ps_r_rt_gi_filter_passes, 1, 6);
    CMD4(CCC_Integer, "r_rt_gi_restir", &ps_r_rt_gi_restir, 0, 1);
    CMD4(CCC_Float, "r_rt_gi_intensity", &ps_r_rt_gi_intensity, 0.0f, 4.0f);
    CMD4(CCC_Integer, "r_rt_gi_bounces", &ps_r_rt_gi_bounces, 1, 16);
    CMD4(CCC_Integer, "r_rt_gi_samples", &ps_r_rt_gi_samples, 1, 8);
    CMD4(CCC_Integer, "r_rt_gi_scale", &ps_r_rt_gi_scale, 0, 4);
    CMD4(CCC_Float, "r_rt_gi_ray_distance", &ps_r_rt_gi_ray_distance, 1.0f, 10000.0f);
    CMD4(CCC_Float, "r_rt_scene_radius", &ps_r_rt_scene_radius, 1.0f, 10000.0f);
    CMD4(CCC_Float, "r_rt_grass_radius", &ps_r_rt_grass_radius, 0.0f, 256.0f);
    CMD4(CCC_Integer, "r_rt_world_cache", &ps_r_rt_world_cache, 0, 1);
    CMD4(CCC_Integer, "r_rt_world_cache_bounce", &ps_r_rt_world_cache_bounce, 0, 8);
    CMD4(CCC_Integer, "r_rt_world_cache_debug", &ps_r_rt_world_cache_debug, 0, 4);
    CMD4(CCC_Integer, "r_rt_world_cache_size", &ps_r_rt_world_cache_size, 14, 22);
    CMD4(CCC_Integer, "r_rt_world_cache_lifetime", &ps_r_rt_world_cache_lifetime, 2, 300);
    CMD4(CCC_Integer, "r_rt_world_cache_updates", &ps_r_rt_world_cache_updates, 1024, 1048576);
    CMD4(CCC_Integer, "r_rt_world_cache_history", &ps_r_rt_world_cache_history, 1, 256);
    CMD4(CCC_Float, "r_rt_world_cache_cell", &ps_r_rt_world_cache_cell, 0.05f, 4.0f);
    CMD4(CCC_Float, "r_rt_world_cache_lod", &ps_r_rt_world_cache_lod, 1.0f, 64.0f);

    CMD4(CCC_Integer, "r_cluster_tris", &ps_r_cluster_tris, 128, 4096);
    CMD4(CCC_Integer, "r_cluster_merge", &ps_r_cluster_merge, 0, 1);
    CMD4(CCC_Integer, "r_cluster_cache", &ps_r_cluster_cache, 0, 1);
    CMD4(CCC_Integer, "r_cluster_debug", &ps_r_cluster_debug, 0, 4);
    CMD4(CCC_Float, "r_cluster_lod", &ps_r_cluster_lod, 0.05f, 64.0f);
    CMD4(CCC_Float, "r_cluster_fade", &ps_r_cluster_fade, 0.0f, 1.0f);
    CMD4(CCC_Integer, "r_geo_paging", &ps_r_geo_paging, 0, 1);
    CMD4(CCC_Integer, "r_geo_page_budget", &ps_r_geo_page_budget, 8, 4096);
    CMD4(CCC_Integer, "r_geo_page_reads", &ps_r_geo_page_reads, 1, 512);
    CMD4(CCC_Integer, "r_geo_page_upload", &ps_r_geo_page_upload, 256, 131072);
    CMD4(CCC_Integer, "r_geo_page_stats", &ps_r_geo_page_stats, 0, 1);
    CMD4(CCC_Float, "r_ssa_px", &ps_r_ssa_px, 0.25f, 16.0f);

    CMD4(CCC_Integer, "r_sun_shadow_debug", &ps_r_sun_shadow_debug, 0, 2);
    CMD3(CCC_Token, "r_tonemap", &ps_r_tonemap, r_tonemap_token);
    CMD4(CCC_Integer, "r_exposure_auto", &ps_r_exposure_auto, 0, 1);
    CMD4(CCC_Float, "r_exposure_compensation", &ps_r_exposure_compensation, -8.0f, 8.0f);
    CMD4(CCC_Float, "r_exposure_min_ev", &ps_r_exposure_min_ev, -8.0f, 8.0f);
    CMD4(CCC_Float, "r_exposure_max_ev", &ps_r_exposure_max_ev, -8.0f, 8.0f);
    CMD4(CCC_Float, "r_exposure_speed_up", &ps_r_exposure_speed_up, 0.05f, 20.0f);
    CMD4(CCC_Float, "r_exposure_speed_down", &ps_r_exposure_speed_down, 0.05f, 20.0f);
    CMD4(CCC_Float, "r_bloom_intensity", &ps_r_bloom_intensity, 0.0f, 1.0f);
    CMD4(CCC_Integer, "r_mfx", &ps_r_mfx, 0, 1);
    CMD4(CCC_Float, "r_mfx_scale", &ps_r_mfx_scale, 1.0f, 3.0f);
    CMD4(CCC_Integer, "r_mfx_denoise", &ps_r_mfx_denoise, 0, 1);
    CMD4(CCC_Integer, "r_mfx_framegen", &ps_r_mfx_framegen, 0, 1);
    CMD4(CCC_Integer, "r_mfx_flip", &ps_r_mfx_flip, 0, 7);
    CMD4(CCC_Integer, "r_upscaler", &ps_r_upscaler, 0, 4);
    CMD4(CCC_Integer, "r_upscaler_quality", &ps_r_upscaler_quality, 0, 4);
    CMD4(CCC_Integer, "r_dlss_rr", &ps_r_dlss_rr, 0, 1);
    CMD4(CCC_Integer, "r_dlss_fg", &ps_r_dlss_fg, 0, 1);
    CMD4(CCC_Integer, "r_dlss_auto_exposure", &ps_r_dlss_auto_exposure, 0, 1);
    CMD4(CCC_Float, "r_dlss_sharpness", &ps_r_dlss_sharpness, 0.0f, 1.0f);
    CMD4(CCC_Integer, "r_dlss_flip", &ps_r_dlss_flip, 0, 7);
    CMD4(CCC_Integer, "r_taa", &ps_r_taa, 0, 1);
    CMD4(CCC_Float, "r_taa_sharpness", &ps_r_taa_sharpness, 0.0f, 1.0f);
    CMD4(CCC_Float, "r_ao_intensity", &ps_r_ao_intensity, 0.0f, 2.0f);
    CMD4(CCC_Float, "r_ao_radius", &ps_r_ao_radius, 0.2f, 5.0f);
    CMD4(CCC_HdrOutput, "r_hdr_output", &ps_r_hdr_output, 0, 1);
    CMD4(CCC_HdrPaperWhite, "r_hdr_paper_white", &ps_r_hdr_paper_white, 0.25f, 4.0f);
    CMD4(CCC_HdrPeak, "r_hdr_peak", &ps_r_hdr_peak, 0.0f, 64.0f);
    CMD4(CCC_Integer, "r_volumetric_fog", &ps_r_volumetric_fog, 0, 1);
    CMD4(CCC_Integer, "r_volumetric_lights", &ps_r_volumetric_lights, 0, 1);
    CMD4(CCC_Float, "r_fog_density", &ps_r_fog_density, 0.0f, 4.0f);
    CMD4(CCC_Integer, "r_local_ibl", &ps_r_local_ibl, 0, 1);
    CMD4(CCC_Float, "r_sky_energy", &ps_r_sky_energy, 0.0f, 128.0f);
    CMD4(CCC_Float, "r_sky_ground_albedo", &ps_r_sky_ground_albedo, 0.0f, 1.0f);
    CMD4(CCC_Integer, "r_sky_ibl", &ps_r_sky_ibl, 0, 1);
    CMD4(CCC_Integer, "r_vis_debug", &ps_r_vis_debug, 0, 3);
    CMD4(CCC_Integer, "r_mesh_shaders", &ps_r_mesh_shaders, 0, 1);
    CMD4(CCC_Integer, "r_vis_sw", &ps_r_vis_sw, 0, 1);
    CMD4(CCC_Float, "r_vis_sw_px", &ps_r_vis_sw_px, 0.0f, 1024.0f);
    CMD4(CCC_Float, "r_vis_sw_near", &ps_r_vis_sw_near, 0.0f, 10.0f);
    CMD4(CCC_Integer, "r_vis_sw_grass", &ps_r_vis_sw_grass, 0, 1);
    CMD4(CCC_Integer, "r_vsm_debug", &ps_r_vsm_debug, 0, 5);
    CMD4(CCC_Float, "r_sky_probe_spacing", &ps_r_sky_probe_spacing, 0.5f, 16.0f);
    CMD4(CCC_Integer, "r_sky_probe_rays", &ps_r_sky_probe_rays, 16, 1024);
    CMD4(CCC_Integer, "r_sky_probe_budget", &ps_r_sky_probe_budget, 256, 1048576);
    CMD4(CCC_Integer, "r_sky_probe_max", &ps_r_sky_probe_max, 65536, 33554432);
    CMD4(CCC_Float, "r_sky_probe_ray_distance", &ps_r_sky_probe_ray_distance, 10.0f, 10000.0f);
    CMD4(CCC_Float, "r_sky_probe_backface", &ps_r_sky_probe_backface, 0.0f, 1.0f);
    CMD4(CCC_Integer, "r_sky_static_probes", &ps_r_sky_static_probes, 0, 1);
    CMD4(CCC_Integer, "r_sky_probe_debug", &ps_r_sky_probe_debug, 0, 3);
    CMD4(CCC_Integer, "r_sky_probe_capture", &ps_r_sky_probe_capture, 0, 1);
    CMD4(CCC_Integer, "r_sky_probe_debug_freeze", &ps_r_sky_probe_debug_freeze, 0, 1);
    CMD4(CCC_Float, "r_sky_probe_debug_range", &ps_r_sky_probe_debug_range, 4.0f, 500.0f);
    CMD4(CCC_Float, "r_sky_probe_debug_radius", &ps_r_sky_probe_debug_radius, 0.02f, 0.5f);
    CMD1(CCC_SkyProbeRebake, "r_sky_probe_rebake");
    CMD4(CCC_Float, "r_vsm_base", &ps_r_vsm_base, 8.0f, 64.0f);
    CMD4(CCC_Integer, "r_vsm_mark_half", &ps_r_vsm_mark_half, 0, 1);
    CMD4(CCC_Float, "r_vsm_bias", &ps_r_vsm_bias, 0.0f, 0.02f);
    CMD4(CCC_Float, "r_vsm_bias_dyn", &ps_r_vsm_bias_dyn, 0.0f, 0.02f);
    CMD4(CCC_Float, "r_vsm_bias_min", &ps_r_vsm_bias_min, 0.0f, 0.02f);
    CMD4(CCC_Integer, "r_vsm_soft", &ps_r_vsm_soft, 0, 32);
    CMD4(CCC_Integer, "r_vsm_soft_search", &ps_r_vsm_soft_search, 2, 16);
    CMD4(CCC_Float, "r_vsm_soft_angle", &ps_r_vsm_soft_angle, 0.1f, 8.0f);
    CMD4(CCC_Float, "r_vsm_soft_range", &ps_r_vsm_soft_range, 2.0f, 80.0f);
    CMD4(CCC_Float, "r_vsm_soft_clamp", &ps_r_vsm_soft_clamp, 0.0f, 1.0f);
    CMD4(CCC_Integer, "r_vsm_cache", &ps_r_vsm_cache, 0, 1);
    CMD4(CCC_Integer, "r_vsm_refresh_budget", &ps_r_vsm_refresh_budget, 0, 1024);
    CMD4(CCC_Float, "r_vsm_cluster_lod", &ps_r_vsm_cluster_lod, 0.1f, 16.0f);
    CMD4(CCC_Float, "r_vsm_raster_bias", &ps_r_vsm_raster_bias, 0.0f, 16.0f);
    CMD4(CCC_Float, "r_vsm_raster_slope", &ps_r_vsm_raster_slope, 0.0f, 16.0f);
    CMD4(CCC_Integer, "r_vsm_at", &ps_r_vsm_at, 0, 1);
    CMD4(CCC_Integer, "r_vsm_temporal", &ps_r_vsm_temporal, 0, 1);
    CMD4(CCC_Float, "r_vsm_ta_blend", &ps_r_vsm_ta_blend, 0.0f, 0.98f);
    CMD4(CCC_Float, "r_vsm_ta_clamp", &ps_r_vsm_ta_clamp, 0.0f, 1.0f);
    CMD4(CCC_Float, "r_vsm_ta_motion", &ps_r_vsm_ta_motion, 0.5f, 64.0f);
    CMD4(CCC_Float, "r_vsm_ta_motion_floor", &ps_r_vsm_ta_motion_floor, 0.0f, 1.0f);
    CMD4(CCC_Float, "r_vsm_ta_carry", &ps_r_vsm_ta_carry, 0.0f, 1.0f);
    CMD4(CCC_Integer, "r_vsm_dirty_budget", &ps_r_vsm_dirty_budget, 0, 4096);
    CMD4(CCC_Float, "r_vsm_ta_blend_dyn", &ps_r_vsm_ta_blend_dyn, 0.0f, 0.98f);
    CMD4(CCC_Integer, "r_vsm_debug_dyn", &ps_r_vsm_debug_dyn, 0, 3);
    CMD4(CCC_Integer, "r_vsm_load_freeze", &ps_r_vsm_load_freeze, 0, 1);
    CMD4(CCC_Integer, "r_vsm_hud", &ps_r_vsm_hud, 0, 1);
    CMD4(CCC_Float, "r_vsm_hud_bias", &ps_r_vsm_hud_bias, 0.0f, 0.05f);

    CMD4(CCC_Integer, "r_local_shadow_spots", &ps_r_local_shadow_spots, 1, 64);
    CMD4(CCC_Integer, "r_local_shadow_points", &ps_r_local_shadow_points, 1, 40);
    CMD4(CCC_Float, "r_local_shadow_bias", &ps_r_local_shadow_bias, 0.0f, 0.5f);
    CMD4(CCC_Float, "r_local_shadow_hud_bias", &ps_r_local_shadow_hud_bias, 0.0f, 0.05f);
    CMD4(CCC_Integer, "r_local_shadow_debug", &ps_r_local_shadow_debug, 0, 1);
    CMD4(CCC_Integer, "r_local_shadow_pairs_budget", &ps_r_local_shadow_pairs_budget, 4096, 1048576);
    CMD4(CCC_Float, "r_local_shadow_range", &ps_r_local_shadow_range, 10.0f, 500.0f);
    CMD4(CCC_Float, "r_local_shadow_min_px", &ps_r_local_shadow_min_px, 2.0f, 64.0f);
    CMD4(CCC_Float, "r_local_shadow_texel_ratio", &ps_r_local_shadow_texel_ratio, 0.25f, 2.0f);

    CMD4(CCC_Integer, "r_smoke_trail",     &ps_r_smoke_trail_enabled, 0, 1);
    CMD4(CCC_Float,   "r_smoke_emit_rate", &ps_r_smoke_max_emit_rate,  1.0f, 120.0f);
    CMD4(CCC_Float,   "r_smoke_lifetime",  &ps_r_smoke_point_lifetime, 0.5f, 10.0f);
    CMD4(CCC_Float,   "r_smoke_width",     &ps_r_smoke_max_width,      0.005f, 0.2f);
    CMD4(CCC_Float,   "r_smoke_gravity",   &ps_r_smoke_gravity,        0.0f, 2.0f);
    CMD4(CCC_Float,   "r_smoke_buoyancy",  &ps_r_smoke_buoyancy,       0.0f, 3.0f);
    CMD4(CCC_Float,   "r_smoke_turbulence",&ps_r_smoke_turbulence,     0.0f, 3.0f);

    CMD4(CCC_Vector4, "dev_param_1", &ps_dev_param_1, Fvector4().set(-1000, -1000, -1000, -1000), Fvector4().set(1000, 1000, 1000, 1000));
    CMD4(CCC_Vector4, "dev_param_2", &ps_dev_param_2, Fvector4().set(-1000, -1000, -1000, -1000), Fvector4().set(1000, 1000, 1000, 1000));
    CMD4(CCC_Vector4, "dev_param_3", &ps_dev_param_3, Fvector4().set(-1000, -1000, -1000, -1000), Fvector4().set(1000, 1000, 1000, 1000));
    CMD4(CCC_Vector4, "dev_param_4", &ps_dev_param_4, Fvector4().set(-1000, -1000, -1000, -1000), Fvector4().set(1000, 1000, 1000, 1000));

    CMD3(CCC_Token, "fg_render_mode", &ps_fg_render_mode, fg_render_mode_token);
    CMD4(CCC_Integer, "fg_hot_reload_shaders", &ps_fg_hot_reload_shaders, 0, 1);
    CMD4(CCC_Integer, "fg_retina", &ps_fg_retina, 0, 1);
#endif
#endif
}
}
