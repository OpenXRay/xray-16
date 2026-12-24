#include "stdafx.h"

#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

namespace xray::render::RENDER_NAMESPACE
{
Flags32 ps_r5_flags = { R5FLAG_BOUNCE_RAYS | R5FLAG_MIRROR_RAYS | R5FLAG_AIR_RAYS | R5FLAG_SMOKE_RAYS | R5FLAG_AA };

float ps_r5_sun_size = 0.27f; // the real sun
float ps_r5_light_size = 0.04f; // a bulb
float ps_r5_bounce_lumscale = 1.3f;
float ps_r5_air_haze = 1.f;
float ps_r5_cloud_shade = 0.65f;
float ps_r5_relief = 0.03f;
float ps_r5_contrast = 1.4f;
float ps_r5_glow = 0.15f;
int ps_r5_scene_height = 720;
float ps_r5_wind_speed = -1.f;

class CCC_RaysTime : public IConsole_Command
{
public:
    CCC_RaysTime(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; }
    void Execute(LPCSTR /*args*/) override
    {
        static constexpr std::pair<CHW12::ETime, pcstr> parts[] = {
            { CHW12::TIME_SCENE, "scene" },
            { CHW12::TIME_SUN, "sun" },
            { CHW12::TIME_LIGHTS, "lamps" },
            { CHW12::TIME_BOUNCE, "bounce" },
            { CHW12::TIME_MIRROR, "mirror" },
            { CHW12::TIME_AIR, "air" },
            { CHW12::TIME_SMOKE, "smoke" },
            { CHW12::TIME_DEFERRED, "walls" },
            { CHW12::TIME_COMBINE, "sum" },
            { CHW12::TIME_FORWARD, "water and particles" },
            { CHW12::TIME_POST, "end of the frame" },
            { CHW12::TIME_RAYS, "rest of the light" },
            { CHW12::TIME_CALCULATE, "sector, lights and what hides the rest" },
            { CHW12::TIME_CULLING, "what is seen" },
            { CHW12::TIME_COLLECT, "grass, marks and far trees" },
            { CHW12::TIME_HUD, "what the game draws over the picture" },
            { CHW12::TIME_INTERFACE, "interface" },
            { CHW12::TIME_PRESENT, "to the window" },
            { CHW12::TIME_WAIT, "waiting for the GPU" },
            { CHW12::TIME_GAME, "game" },
            { CHW12::TIME_IDLE, "between two frames" },
        };
        for (const auto& [part, name] : parts)
            if (part < CHW12::TIME_GAME)
                Msg("- %.2f ms of the GPU per frame: %s", HW12.GetTime(part), name);
        float all = 0.f;
        for (const auto& [part, name] : parts)
        {
            Msg("- %.2f ms of the CPU per frame: %s", HW12.GetHostTime(part), name);
            all += HW12.GetHostTime(part);
        }
        Msg("- %.2f ms of the CPU per frame: all of it", all);
        if (!g_pGameLevel)
            return;
        const CRayTracer::SObjectCount& objects = RImplementation.Rays.GetObjectCount();
        const CObjectList::ObjectUpdateStatistics& game = g_pGameLevel->Objects.GetStats();
        Msg("- %u objects for the rays, %u not in the picture, %u updated only because of that; crows: %u of %u",
            objects.all, objects.unseen, objects.updated, game.Crows, game.Active);
    }
};

class CCC_Lamps : public IConsole_Command
{
public:
    CCC_Lamps(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; }
    void Execute(LPCSTR /*args*/) override
    {
        CRayTracer& rays = RImplementation.Rays;
        for (const auto& [distance, lamp] : rays.GetLampsAround())
        {
            const CRayTracer::SGlow* body = rays.FindBody(*lamp);
            const pcstr panes = !body ? "" : body->is_model ? " with its panes" : " with the panes of the level";
            Msg("- lamp %.1f m away: %s%s%s%s%s%s at %.1f,%.1f,%.1f range %.1f to %.1f cone %.0f color %.2f %.2f %.2f",
                lamp->position.distance_to(Device.vCameraPosition),
                lamp->flags.type == IRender_Light::POINT ? "point" : "spot", lamp->flags.bStatic ? " static" : "",
                lamp->flags.bShadow ? " shadow" : "", rays.IsFill(*lamp) ? " fill" : "",
                rays.IsHanging(*lamp) ? " hanging" : "", panes, VPUSH(lamp->position), lamp->range,
                CRayTracer::GetReach(lamp->range), rad2deg(lamp->cone), lamp->color.r, lamp->color.g, lamp->color.b);
        }
        for (const CRayTracer::SGlow& glow : rays.GetGlows())
        {
            Msg("- glow %.1f m away: %s at %.1f,%.1f,%.1f range %.1f color %.2f %.2f %.2f, "
                "%.2f by %.2f, to %.2f %.2f %.2f",
                glow.position.distance_to(Device.vCameraPosition), glow.name.c_str(), VPUSH(glow.position), glow.core,
                VPUSH(glow.color), glow.arm.magnitude(), glow.radius, VPUSH(glow.axis));
        }
    }
};

void r5_initconsole()
{
    CMD4(CCC_Float, "r5_sun_size", &ps_r5_sun_size, 0.f, 5.f);
    CMD4(CCC_Float, "r5_light_size", &ps_r5_light_size, 0.f, 0.5f);
    CMD3(CCC_Mask, "r5_bounce_rays", &ps_r5_flags, R5FLAG_BOUNCE_RAYS);
    CMD4(CCC_Float, "r5_bounce_lumscale", &ps_r5_bounce_lumscale, 0.f, 5.f);
    CMD3(CCC_Mask, "r5_mirror_rays", &ps_r5_flags, R5FLAG_MIRROR_RAYS);
    CMD3(CCC_Mask, "r5_air_rays", &ps_r5_flags, R5FLAG_AIR_RAYS);
    CMD3(CCC_Mask, "r5_smoke_rays", &ps_r5_flags, R5FLAG_SMOKE_RAYS);
    CMD4(CCC_Float, "r5_air_haze", &ps_r5_air_haze, 0.f, 5.f);
    CMD4(CCC_Float, "r5_cloud_shade", &ps_r5_cloud_shade, 0.f, 1.f);
    CMD4(CCC_Float, "r5_relief", &ps_r5_relief, 0.f, 0.1f);
    CMD4(CCC_Float, "r5_contrast", &ps_r5_contrast, 1.f, 2.f);
    CMD4(CCC_Float, "r5_glow", &ps_r5_glow, 0.f, 1.f);
    CMD4(CCC_Integer, "r5_scene_height", &ps_r5_scene_height, 360, 2160);
    CMD3(CCC_Mask, "r5_aa", &ps_r5_flags, R5FLAG_AA);
    CMD4(CCC_Float, "r5_wind_speed", &ps_r5_wind_speed, -1.f, 20.f);
    CMD1(CCC_RaysTime, "r5_rays_time");
    CMD1(CCC_Lamps, "r5_lamps");
}
} // namespace xray::render::RENDER_NAMESPACE
