#include "stdafx.h"

#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"
#include "xrEngine/Rain.h"
#include "xrEngine/thunderbolt.h"
#include "xrEngine/xr_efflensflare.h"
#include "xrEngine/CustomHUD.h"

extern ENGINE_API float psHUD_FOV;

namespace xray::render::RENDER_NAMESPACE
{
extern u32 g_r;

Fmatrix CRender::get_hud_project()
{
    Fmatrix project;
    project.build_projection(deg2rad(psHUD_FOV * Device.fFOV), Device.fASPECT, HUD_VIEWPORT_NEAR,
        g_pGamePersistent->Environment().CurrentEnv.far_plane);
    return project;
}

void CRender::RenderMenu()
{
    PIX_EVENT(render_menu);
    Interface.SetTarget(CInterface::MENU);
    g_pGamePersistent->OnRenderPPUI_main();
    Interface.SetTarget(CInterface::BEND);
    g_pGamePersistent->OnRenderPPUI_PP();
    Interface.AddMenu();
}

// Finds what is seen: insert_dynamic and insert_static hand it over to CDeferred and CForward.
void CRender::render_main()
{
    auto& dsgraph = get_imm_context();
    dsgraph.o.phase = PHASE_NORMAL;
    dsgraph.r_pmask(true, true);
    dsgraph.set_Recorder(nullptr);
    dsgraph.o.use_hom = true;
    dsgraph.o.is_main_pass = true;
    dsgraph.o.sector_id = last_sector_id;
    dsgraph.o.portal_traverse_flags = CPortalTraverser::VQ_HOM | CPortalTraverser::VQ_SSA | CPortalTraverser::VQ_FADE;
    dsgraph.o.spatial_traverse_flags = ISpatial_DB::O_ORDERED;
    // CRayTracer looks for the lamps, their light comes round the corner too
    dsgraph.o.spatial_types = STYPE_RENDERABLE;
    dsgraph.o.view_pos = Device.vCameraPosition;
    dsgraph.o.xform = Device.mFullTransform;
    dsgraph.o.view_frustum = ViewBase;
    dsgraph.o.query_box_side = VIEWPORT_NEAR + EPS_L;
    dsgraph.o.precise_portals = true;
    dsgraph.o.mt_calculate = false;
    dsgraph.build_subspace();
}

void CRender::Render()
{
    ZoneScoped;
    PIX_EVENT(CRender_Render);

    g_r = 1;

    IMainMenu* pMainMenu = g_pGamePersistent ? g_pGamePersistent->m_pMainMenu : nullptr;
    if (!g_pGameLevel || (pMainMenu && pMainMenu->CanSkipSceneRendering()))
        return;

    if (m_bFirstFrameAfterReset)
    {
        m_bFirstFrameAfterReset = false;
        return;
    }

    // Sync point
    BasicStats.WaitS.Begin();
    HW12.WaitFrame();
    BasicStats.WaitS.End();

    HW12.SetHostPart(CHW12::TIME_CULLING);
    BasicStats.Culling.Begin();
    render_main();
    BasicStats.Culling.End();

    Wind.Update();
    CCustomHUD* hud = g_pGameLevel->pHUD;
    auto& dsgraph = get_imm_context();

    //******* What the light falls on: CDeferred
    HW12.SetHostPart(CHW12::TIME_COLLECT);
    g_r = 0;
    Deferred.Collect([&]
    {
        dsgraph.render_lods(true, true);
        if (Details)
            Details->Render(dsgraph.cmd_list);
        dsgraph.cmd_list.set_CullMode(CULL_CCW);
        if (Wallmarks)
            Wallmarks->Render();
        if (hud && hud->RenderActiveItemUIQuery())
            hud->RenderActiveItemUI();
    });
    HW12.SetHostPart(CHW12::TIME_DEFERRED);
    const Task& walls = Deferred.BeginRender();

    //******* While a task draws that, the scene of the rays is built here
    HW12.SetHostPart(CHW12::TIME_RAYS);
    const light& sun = *static_cast<light*>(Lights.sun._get());
    const bool has_sun =
        ps_r2_ls_flags.test(R2FLAG_SUN) && !o.sunstatic && sun.color.r + sun.color.g + sun.color.b > EPS;
    Rays.BuildModels(has_sun ? &sun.direction : nullptr);
    HW12.SetHostPart(CHW12::TIME_DEFERRED);
    Deferred.EndRender(walls);

    //******* The light: CRayTracer
    HW12.SetHostPart(CHW12::TIME_RAYS);
    if (has_sun)
        Rays.RenderSun(sun.direction);
    Rays.RenderLamps();
    Rays.RenderBounce();
    Rays.RenderMirror();
    Rays.RenderAir();
    Rays.RenderSmoke();
    Rays.ReleaseModels();
    Rays.Combine();

    //******* What comes after it: CForward, and the end of the frame
    HW12.SetHostPart(CHW12::TIME_FORWARD);
    render_forward();
    HW12.SetHostPart(CHW12::TIME_POST);
    Target->phase_post();
    HW12.SetHostPart(CHW12::TIME_HUD); // the game draws it from here on, until End
}

void CRender::render_forward()
{
    CEnvironment& environment = g_pGamePersistent->Environment();
    Forward.Collect(CForward::ORDER_SUN, CForward::FARTHEST,
        [&] { environment.eff_LensFlare->Render(true, false, false); });
    Forward.Collect(CForward::ORDER_FIRST, 0, [&] { get_imm_context().PortalTraverser.fade_render(); });
    // what RenderLast draws, but the rain goes its own way
    Forward.Collect(CForward::ORDER_LAST, 0, [&] { environment.eff_Thunderbolt->Render(); });
    Forward.Collect(CForward::ORDER_DROPS, 0, [&] { environment.eff_Rain->Render(); });
    Forward.Collect(CForward::ORDER_LAST, CForward::NEAREST, [&] { environment.RenderFlares(); });
}
} // namespace xray::render::RENDER_NAMESPACE
