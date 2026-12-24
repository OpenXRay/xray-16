#include "stdafx.h"
#include "FogVolume.h"

namespace xray::render::RENDER_NAMESPACE
{
// The profiles are written for R4, where a liquid flows through a grid over the box. These are the numbers behind them.
static constexpr float CELLS = 70.f;    // along each side
static constexpr float SPEED = 2.f;     // cells that the stream of an emitter goes on in a frame, if its speed is 1
static constexpr float RADIUS = 1.16f;  // cells, of the stream, if that of its emitter is 1; with 2 it is half as wide
static constexpr float CATCHES = 0.21f; // the thickness of a cell full of fog

void CFogVolume::Load(LPCSTR, IReader* data, u32)
{
    Type = MT_3DFLUIDVOLUME;
    xr_string name;
    data->r_string(name);
    Fmatrix place;
    data->r(&place, sizeof(place));
    data->advance(data->r_u32() * sizeof(Fmatrix)); // what the liquid flows around

    vis.box.vMin.set(-0.5f, -0.5f, -0.5f);
    vis.box.vMax.set(0.5f, 0.5f, 0.5f);
    vis.box.xform(place);
    vis.box.getcenter(vis.sphere.P);
    vis.sphere.R = vis.box.getradius();

    string_path path;
    FS.update_path(path, "$game_config$", name.c_str());
    const CInifile profile(path, TRUE, TRUE, FALSE);
    if (!xr_stricmp(READ_IF_EXISTS(&profile, r_string, "volume", "Type", "Fog"), "Fire"))
    {
        Msg("! DX12: nobody knows how to draw the fire of %s", name.c_str());
        return;
    }

    // how much fog there is in the box when as much of it fades away as the emitters blow into it
    const u32 count = profile.r_u32("volume", "EmittersNum");
    Fvector flow = { 0.f, 0.f, 0.f };
    float blown = 0.f; // cells in a frame
    for (u32 i = 0; i < count; ++i)
    {
        string32 emitter;
        xr_sprintf(emitter, "emitter%02u", i);
        Fvector stream = profile.r_fvector3(emitter, "FlowDirection");
        stream.mul(profile.r_float(emitter, "FlowSpeed"));
        if (profile.r_bool(emitter, "ApplyImpulse"))
            flow.mad(stream, 1.f / float(count));
        if (profile.r_bool(emitter, "ApplyDensity"))
        {
            const float radius = _min(RADIUS / _max(profile.r_float(emitter, "Radius"), EPS_L), CELLS / 2.f);
            const float density = _min(1.5f * profile.r_float(emitter, "Density"), 1.f);
            blown += density * PI * _sqr(radius) * SPEED * stream.magnitude();
        }
    }
    const float fades = _max(1.f - READ_IF_EXISTS(&profile, r_float, "volume", "Decay", 0.994f), 0.001f);
    const float share = _min(blown / fades / (CELLS * CELLS * CELLS), 0.5f);

    const Fvector size = { place.i.magnitude(), place.j.magnitude(), place.k.magnitude() };
    CForward::SFog fog = {};
    fog.right = place.i;
    fog.up = place.j;
    fog.ahead = place.k;
    fog.centre = place.c;
    // there it lies in streams that hide each other, spread over the box the same fog would be a wall: twice as much of
    // it does not look twice as thick
    fog.thickness = 0.5f * _sqrt(CATCHES * CELLS * share) / size.x;
    fog.weight = clampr(READ_IF_EXISTS(&profile, r_float, "volume", "GravityBuoyancy", 0.f) / 0.004f, -1.f, 1.f);
    fog.hill = _min(powf(size.x * size.y * size.z, 1.f / 3.f) / 5.f, 3.f);
    // only the streams go that fast, the fog around them a tenth of it; and what goes down in the grid is above 0 there
    fog.flow.mul(place.i, flow.x).mad(place.j, -flow.y).mad(place.k, flow.z).mul(0.1f * SPEED * 60.f / CELLS);
    RImplementation.Forward.LoadFog(this, fog);
    Msg("* DX12: fog by %s, %.1f x %.1f x %.1f m at %.1f, %.1f, %.1f, %.0f%% of the light goes through it",
        name.c_str(), size.x, size.y, size.z, place.c.x, place.c.y, place.c.z,
        100.f * expf(-fog.thickness * size.x));
}
} // namespace xray::render::RENDER_NAMESPACE
