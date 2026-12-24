#include "stdafx.h"

#include "xrCore/PostProcess/PPInfo.hpp"
#include "xrCore/Threading/TaskManager.hpp"

#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/GameFont.h"
#include "xrEngine/PerformanceAlert.hpp"

#include "Layers/xrRender/FBasicVisual.h"
#include "Layers/xrRender/SkeletonCustom.h"
#include "Layers/xrRender/dxWallMarkArray.h"
#include "Layers/xrRender/dxUIShader.h"

namespace xray::render::RENDER_NAMESPACE
{
CRender RImplementation;

// what is smaller on the screen is left out, or drawn simpler: Calculate
float g_fSCREEN;
float r_dtex_range = 50.f;
extern float r_ssaDISCARD;
extern float r_ssaDONTSORT;
extern float r_ssaLOD_A;
extern float r_ssaLOD_B;
extern float r_ssaHZBvsTEX;
extern float r_ssaGLOD_start, r_ssaGLOD_end;

// The rays find what glows by themselves.
class CGlow final : public IRender_Glow
{
    bool m_is_active{};

public:
    void set_active(bool b) override { m_is_active = b; }
    bool get_active() override { return m_is_active; }
    void set_position(const Fvector& /*P*/) override {}
    void set_direction(const Fvector& /*D*/) override {}
    void set_radius(float /*R*/) override {}
    void set_texture(LPCSTR /*name*/) override {}
    void set_color(const Fcolor& /*C*/) override {}
    void set_color(float /*r*/, float /*g*/, float /*b*/) override {}
};

CRender::CRender() : Sectors_xrc("render") {}
CRender::~CRender() {}

//////////////////////////////////////////////////////////////////////////
// The device

void CRender::create()
{
    ZoneScoped;

    Device.seqFrame.Add(this, REG_PRIORITY_HIGH + 0x12345678);

    m_skinning = -1;
    m_MSAASample = -1;
    m_SMAPSize = 2048;

    o = {};
    o.smapsize = m_SMAPSize;
    o.HW_smap = true;
    o.HW_smap_PCF = true;
    o.fp16_filter = true;
    o.fp16_blend = true;
    o.dx11_sm4_1 = true;
    o.gbuffer_opt = ps_r2_ls_flags.test(R3FLAG_GBUFFER_OPT);
    o.volumetricfog = ps_r2_ls_flags.test(R3FLAG_VOLUMETRIC_SMOKE);
    o.sunstatic = ps_r2_sun_static;
    o.advancedpp = ps_r2_advanced_pp;
    o.distortion_enabled = !strstr(Core.Params, "-nodistort");
    o.distortion = o.distortion_enabled;
    o.noshadows = !!strstr(Core.Params, "-noshadows");
    o.disasm = !!strstr(Core.Params, "-disasm");
    o.forceskinw = !!strstr(Core.Params, "-skinw");

    Post.Create();
    Deferred.Create();
    Rays.Create();
    Forward.Create();
    Interface.Create();

    Target = xr_new<CRenderTarget>();
    Models = xr_new<CModelPool>();
    PSLibrary.OnCreate();
}

void CRender::destroy()
{
    xr_delete(Models);
    xr_delete(Target);
    Interface.Destroy();
    Forward.Destroy();
    Rays.Destroy();
    Deferred.Destroy();
    Post.Destroy();
    PSLibrary.OnDestroy();
    Device.seqFrame.Remove(this);
}

void CRender::reset_begin()
{
    Resources->reset_begin();

    // the options of the grass may have changed
    if (b_loaded && (dm_current_size != dm_size || !fsimilar(ps_r__Detail_density, ps_current_detail_density) ||
        !fsimilar(ps_r__Detail_height, ps_current_detail_height)))
    {
        Details->Unload();
        xr_delete(Details);
    }
}

void CRender::reset_end()
{
    Post.Reset();
    Deferred.Reset();
    Rays.Reset();

    if (b_loaded && !Details)
    {
        Details = xr_new<CDetailManager>();
        Details->Load();
    }

    cleanup_contexts();

    // some data is not ready in the first frame, for example the position of the camera
    m_bFirstFrameAfterReset = true;
}

void CRender::Clear()
{
    if (psDeviceFlags.test(rsClearBB))
        ClearTarget();
}

void CRender::ClearTarget()
{
    HW12.ClearScreen({});
}

void CRender::End()
{
    HW12.SetHostPart(CHW12::TIME_INTERFACE);
    Interface.Render();
    HW12.SetHostPart(CHW12::TIME_PRESENT);
    D3DXRenderBase::End();
    HW12.SetHostPart(CHW12::TIME_IDLE);
}

//////////////////////////////////////////////////////////////////////////
// The frame

void CRender::OnCameraUpdated()
{
    ZoneScoped;

    ViewBase.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);

    if (g_pGamePersistent->MainMenuActiveOrLevelNotExist())
        return;

    ProcessHOMTask = &HOM.DispatchMTRender();
    if (Details)
        Details->DispatchMTCalc();
}

// The first that the engine calls in a frame, all of the game comes after it.
void CRender::OnFrame()
{
    HW12.SetHostPart(CHW12::TIME_GAME);
    Models->DeleteQueue();
}

// As in xrRender_R2/r2_R_calculate.cpp, but for the passes: there are no maps of shadows here.
void CRender::Calculate()
{
    ZoneScoped;
    HW12.SetHostPart(CHW12::TIME_CALCULATE);

    const float fov_factor = _sqr(90.f / Device.fFOV);
    g_fSCREEN = float(Device.dwWidth * Device.dwHeight) * fov_factor * (EPS_S + ps_r__LOD);
    r_ssaDISCARD = _sqr(ps_r__ssaDISCARD) / g_fSCREEN;
    r_ssaDONTSORT = _sqr(ps_r__ssaDONTSORT / 3) / g_fSCREEN;
    r_ssaLOD_A = _sqr(ps_r2_ssaLOD_A / 3) / g_fSCREEN;
    r_ssaLOD_B = _sqr(ps_r2_ssaLOD_B / 3) / g_fSCREEN;
    r_ssaGLOD_start = _sqr(ps_r__GLOD_ssa_start / 3) / g_fSCREEN;
    r_ssaGLOD_end = _sqr(ps_r__GLOD_ssa_end / 3) / g_fSCREEN;
    r_ssaHZBvsTEX = _sqr(ps_r__ssaHZBvsTEX / 3) / g_fSCREEN;
    r_dtex_range = ps_r2_df_parallax_range * g_fSCREEN / (1024.f * 768.f);

    if (m_bFirstFrameAfterReset)
        return;

    auto& dsgraph = get_imm_context();

    // Detect camera-sector
    const auto camera_sector_id = dsgraph.detect_sector(Device.vCameraPosition);
    if (camera_sector_id != IRender_Sector::INVALID_SECTOR_ID)
    {
        if (camera_sector_id != last_sector_id)
            g_pGamePersistent->OnSectorChanged(camera_sector_id);
        last_sector_id = camera_sector_id;
    }

    Lights.Update();

    // Check if we touch some light even trough portal
    static xr_vector<ISpatial*> spatial_lights;
    g_pGamePersistent->SpatialSpace.q_sphere(spatial_lights, 0, STYPE_LIGHTSOURCE, Device.vCameraPosition, EPS_L);
    for (ISpatial* spatial : spatial_lights)
    {
        if (spatial->GetSpatialData().type & STYPEFLAG_INVALIDSECTOR)
            spatial->spatial_updatesector(dsgraph.detect_sector(spatial->spatial_sector_point()));
        if (spatial->GetSpatialData().sector_id == IRender_Sector::INVALID_SECTOR_ID)
            continue; // disassociated from S/P structure
        Lights.add_light(static_cast<light*>(spatial->dcast_Light()));
    }

    if (ProcessHOMTask)
        TaskScheduler->Wait(*ProcessHOMTask);
}

void CRender::BeforeWorldRender() {}
void CRender::AfterWorldRender() {}

// Every pass of HW12 sets its own viewport.
void CRender::rmNear(CBackend& /*cmd_list*/) {}
void CRender::rmFar(CBackend& /*cmd_list*/) {}
void CRender::rmNormal(CBackend& /*cmd_list*/) {}

void CRender::SetPostProcessParams(const SPPInfo& ppi)
{
    Target->set_blur(ppi.blur);
    Target->set_gray(ppi.gray);
    Target->set_duality_h(ppi.duality.h);
    Target->set_duality_v(ppi.duality.v);
    Target->set_noise(ppi.noise.intensity);
    Target->set_noise_scale(ppi.noise.grain);
    Target->set_noise_fps(ppi.noise.fps);
    Target->set_color_base(ppi.color_base);
    Target->set_color_gray(ppi.color_gray);
    Target->set_color_add(ppi.color_add);
    Target->set_cm_influence(ppi.cm_influence);
    Target->set_cm_interpolate(ppi.cm_interpolate);
    Target->set_cm_textures(ppi.cm_tex1, ppi.cm_tex2);
}

void CRender::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    D3DXRenderBase::DumpStatistics(font, alert);
    HOM.DumpStatistics(font, alert);
    Sectors_xrc.DumpStatistics(font, alert);
}

//////////////////////////////////////////////////////////////////////////
// What the game and the shared code create and ask for

ShaderElement* CRender::rimp_select_sh_dynamic(dxRender_Visual* pVisual, float cdist_sq, u32 phase)
{
    if (phase != PHASE_NORMAL)
        return pVisual->shader->E[SE_R2_SHADOW]._get();
    const bool is_near = _sqrt(cdist_sq) - pVisual->vis.sphere.R < r_dtex_range;
    return pVisual->shader->E[is_near ? SE_R2_NORMAL_HQ : SE_R2_NORMAL_LQ]._get();
}

ShaderElement* CRender::rimp_select_sh_static(dxRender_Visual* pVisual, float cdist_sq, u32 phase)
{
    return pVisual->shader ? rimp_select_sh_dynamic(pVisual, cdist_sq, phase) : nullptr;
}

ref_shader CRender::getShader(int id)
{
    VERIFY(id < int(Shaders.size()));
    return Shaders[id];
}

IRenderVisual* CRender::getVisual(int id)
{
    VERIFY(id < int(Visuals.size()));
    return Visuals[id];
}

VertexElement* CRender::getVB_Format(int id, bool alternative)
{
    auto& formats = alternative ? xDC : nDC;
    VERIFY(id < int(formats.size()));
    return formats[id].begin();
}

VertexStagingBuffer* CRender::getVB(int id, bool alternative)
{
    auto& buffers = alternative ? xVB : nVB;
    VERIFY(id < int(buffers.size()));
    return &buffers[id];
}

IndexStagingBuffer* CRender::getIB(int id, bool alternative)
{
    auto& buffers = alternative ? xIB : nIB;
    VERIFY(id < int(buffers.size()));
    return &buffers[id];
}

FSlideWindowItem* CRender::getSWI(int id)
{
    VERIFY(id < int(SWIs.size()));
    return &SWIs[id];
}

IRender_ObjectSpecific* CRender::ros_create(IRenderable* /*parent*/) { return xr_new<CROS_impl>(); }
void CRender::ros_destroy(IRender_ObjectSpecific*& p) { xr_delete(p); }

IRender_Light* CRender::light_create() { return Lights.Create(); }
IRender_Glow* CRender::glow_create() { return xr_new<CGlow>(); }

bool CRender::occ_visible(vis_data& P) { return HOM.visible(P); }
bool CRender::occ_visible(sPoly& P) { return HOM.visible(P); }
bool CRender::occ_visible(Fbox& P) { return HOM.visible(P); }

IRenderVisual* CRender::model_Create(LPCSTR name, IReader* data) { return Models->Create(name, data); }
IRenderVisual* CRender::model_CreateChild(LPCSTR name, IReader* data) { return Models->CreateChild(name, data); }

IRenderVisual* CRender::model_Duplicate(IRenderVisual* V)
{
    return Models->Instance_Duplicate(static_cast<dxRender_Visual*>(V));
}

void CRender::model_Delete(IRenderVisual*& V, bool bDiscard)
{
    dxRender_Visual* visual = static_cast<dxRender_Visual*>(V);
    Models->Delete(visual, bDiscard);
    V = nullptr;
}

IRender_DetailModel* CRender::model_CreateDM(IReader* F)
{
    CDetail* model = xr_new<CDetail>();
    model->Load(F);
    return model;
}

void CRender::model_Delete(IRender_DetailModel*& F)
{
    if (!F)
        return;
    CDetail* model = static_cast<CDetail*>(F);
    model->Unload();
    xr_delete(model);
    F = nullptr;
}

IRenderVisual* CRender::model_CreatePE(LPCSTR name)
{
    PS::CPEDef* effect = PSLibrary.FindPED(name);
    R_ASSERT3(effect, "Particle effect doesn't exist", name);
    return Models->CreatePE(effect);
}

IRenderVisual* CRender::model_CreateParticles(LPCSTR name)
{
    if (PS::CPEDef* effect = PSLibrary.FindPED(name))
        return Models->CreatePE(effect);
    PS::CPGDef* group = PSLibrary.FindPGD(name);
    R_ASSERT3(group, "Particle effect or group doesn't exist", name);
    return Models->CreatePG(group);
}

void CRender::models_Prefetch() { Models->Prefetch(); }
void CRender::models_Clear(bool b_complete) { Models->ClearPool(b_complete); }

void CRender::add_Visual(u32 context_id, IRenderable* root, IRenderVisual* V, Fmatrix& m)
{
    get_context(context_id).add_leafs_dynamic(root, static_cast<dxRender_Visual*>(V), m);
}

void CRender::add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V)
{
    VERIFY2(T, "Invalid static wallmark triangle");
    if (T->suppress_wm)
        return;
    VERIFY2(_valid(P) && _valid(s) && V && (s > EPS_L), "Invalid static wallmark params");
    Wallmarks->AddStaticWallmark(T, V, P, &*S, s);
}

void CRender::add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V)
{
    if (ref_shader* shader = static_cast<dxWallMarkArray*>(pArray)->dxGenerateWallmark())
        add_StaticWallmark(*shader, P, s, T, V);
}

void CRender::add_StaticWallmark(const wm_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V)
{
    add_StaticWallmark(((dxUIShader*)&*S)->hShader, P, s, T, V);
}

void CRender::clear_static_wallmarks() { Wallmarks->clear(); }

void CRender::add_SkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm) { Wallmarks->AddSkeletonWallmark(wm); }

void CRender::add_SkeletonWallmark(
    const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start, const Fvector& dir, float size)
{
    Wallmarks->AddSkeletonWallmark(xf, obj, sh, start, dir, size);
}

void CRender::add_SkeletonWallmark(
    const Fmatrix* xf, IKinematics* obj, IWallMarkArray* pArray, const Fvector& start, const Fvector& dir, float size)
{
    if (ref_shader* shader = static_cast<dxWallMarkArray*>(pArray)->dxGenerateWallmark())
        add_SkeletonWallmark(xf, static_cast<CKinematics*>(obj), *shader, start, dir, size);
}
} // namespace xray::render::RENDER_NAMESPACE
