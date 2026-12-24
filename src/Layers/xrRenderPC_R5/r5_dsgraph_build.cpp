#include "stdafx.h"
#include "Layers/xrRender/ParticleEffect.h"

namespace xray::render::RENDER_NAMESPACE
{
extern float r_ssaDISCARD;

// What the culling has found. CDeferred and CForward sort for themselves what they get here: the first one what the
// light falls on, the second one what comes after it.
void R_dsgraph_structure::insert_dynamic(IRenderable* root, dxRender_Visual* pVisual, Fmatrix& xform, Fvector& Center)
{
    ZoneScoped;

    CRender& RI = RImplementation;

    if (RI.Rays.IsCollecting())
    {
        RI.Rays.AddModel(pVisual, xform);
        return;
    }

    if (pVisual->vis.marker[context_id] == marker)
        return;
    pVisual->vis.marker[context_id] = marker;

    const float distSQ = Device.vCameraPosition.distance_to_sqr(Center) + EPS;
    const float SSA = pVisual->vis.sphere.R / distSQ;
    if (SSA <= r_ssaDISCARD)
        return;

    const bool is_hud = root && root->renderable_HUD();
    const bool is_invisible = root && root->renderable_Invisible();
    const ShaderElement* sh = RI.rimp_select_sh_dynamic(pVisual, distSQ, o.phase);
    const bool is_early = o.pmask[0] && sh && !(sh->flags.iPriority / 2);
    const bool is_taken =
        is_early && (is_hud || !is_invisible) && RI.Deferred.AddModel(root, pVisual, xform, SSA, sh);
    // what mixes with the picture behind it comes after the light, even if its shader does not say so
    if (o.pmask[1] && !is_invisible && (CForward::IsLate(*pVisual) || (is_early && !is_taken)))
    {
        const bool is_taken_late = pVisual->Type == MT_PARTICLE_EFFECT ?
            RI.Forward.AddParticles(static_cast<PS::CParticleEffect&>(*pVisual), distSQ) :
            RI.Forward.AddModel(pVisual, xform, distSQ, is_hud);
        if (!is_taken && !is_taken_late)
            RI.Forward.LeaveOut(*pVisual);
    }
}

void R_dsgraph_structure::insert_static(dxRender_Visual* pVisual)
{
    ZoneScoped;

    CRender& RI = RImplementation;

    if (pVisual->vis.marker[context_id] == marker)
        return;
    pVisual->vis.marker[context_id] = marker;

    const float distSQ = Device.vCameraPosition.distance_to_sqr(pVisual->vis.sphere.P) + EPS;
    const float SSA = pVisual->vis.sphere.R / distSQ;
    if (SSA <= r_ssaDISCARD)
        return;

    // what is late and unknown CForward::LoadMesh has told
    const bool is_late = o.pmask[1] && RI.Forward.AddMesh(pVisual, distSQ);

    const ShaderElement* sh = RI.rimp_select_sh_static(pVisual, distSQ, o.phase);
    if (o.pmask[0] && sh && !(sh->flags.iPriority / 2) &&
        !RI.Deferred.AddMesh(pVisual, SSA, sh == pVisual->shader->E[SE_R2_NORMAL_HQ]._get()) && !is_late)
        RI.Forward.LeaveOut(*pVisual);
}
} // namespace xray::render::RENDER_NAMESPACE
