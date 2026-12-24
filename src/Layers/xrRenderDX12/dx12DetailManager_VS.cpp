#include "stdafx.h"
#include "Layers/xrRender/DetailManager.h"

namespace xray::render::RENDER_NAMESPACE
{
// CDeferred has shaders of its own for the grass.
void CDetailManager::hw_Load_Shaders() {}

void CDetailManager::hw_Render(CBackend& cmd_list, const Fsphere* bounds)
{
    ZoneScoped;

    // Render-prepare
    // Update timer
    // Can't use Device.fTimeDelta since it is smoothed! Don't know why, but smoothed value looks more choppy!
    float fDelta = Device.fTimeGlobal - m_global_time_old;
    if ((fDelta < 0) || (fDelta > 1))
        fDelta = 0.03f;
    m_global_time_old = Device.fTimeGlobal;

    // the blades tremble along the wind, the harder it blows, the more and the faster; the gusts bend them in
    // hw_Render_dump
    const float strength = RImplementation.Wind.GetStrength();
    const Fvector& direction = RImplementation.Wind.GetDirection();
    swing_current.lerp(swing_desc[0], swing_desc[1], strength);
    m_time_pos += fDelta * (1.5f + 5.f * strength);

    Fvector4 dir1, dir2, wave1, wave2;
    dir1.set(direction.x, 0, direction.z, 0).mul(swing_current.amp1 * (.2f + .8f * strength));
    dir2.set(direction.x * .8f - direction.z * .6f, 0, direction.z * .8f + direction.x * .6f, 0)
        .mul(swing_current.amp2 * (.2f + .8f * strength));
    wave1.set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, m_time_pos).div(PI_MUL_2);
    wave2.set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, m_time_pos).div(PI_MUL_2);

    const Fvector4 consts = {};
    hw_Render_dump(cmd_list, consts, wave1, dir1, 1, 0, bounds);
    hw_Render_dump(cmd_list, consts, wave2, dir2, 2, 0, bounds);

    // Still
    hw_Render_dump(cmd_list, consts, consts, consts, 0, 1, bounds);
}

void CDetailManager::hw_Render_dump(CBackend& /*cmd_list*/, const Fvector4& /*consts*/, const Fvector4& wave,
    const Fvector4& wind, u32 var_id, u32 /*lod_id*/, const Fsphere* bounds)
{
    ZoneScoped;

    xr_vector<CDeferred::STuft> tufts;
    for (u32 O = 0; O < objects.size(); O++)
    {
        tufts.clear();
        for (const VisibleItems& visible : m_visibles[var_id][O])
        {
            if (!visible.intersects(bounds))
                continue;
            // all that grows in this slot leans the same way: it is two metres wide, a gust much more
            Fvector2 lean = { 0.f, 0.f };
            if (var_id != 0)
                lean = RImplementation.Wind.GetLean(visible.sphere->P, .5f);
            for (const SlotItem* item : *visible.items)
            {
                const float scale = item->scale_calculated;
                const Fmatrix& M = item->mRotY;
                CDeferred::STuft& tuft = tufts.emplace_back();
                tuft.to_world[0].set((M._11 + lean.x * M._12) * scale, (M._21 + lean.x * M._22) * scale,
                    (M._31 + lean.x * M._32) * scale, M._41);
                tuft.to_world[1].set(M._12 * scale, M._22 * scale, M._32 * scale, M._42);
                tuft.to_world[2].set((M._13 + lean.y * M._12) * scale, (M._23 + lean.y * M._22) * scale,
                    (M._33 + lean.y * M._32) * scale, M._43);
                tuft.light.set(item->c_sun, item->c_sun, item->c_sun, item->c_hemi);
            }
        }
        RImplementation.BasicStats.DetailCount += tufts.size();
        RImplementation.Deferred.AddGrass(O, wave, Fvector2().set(wind.x, wind.z), tufts);
    }
}
} // namespace xray::render::RENDER_NAMESPACE
