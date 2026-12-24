#pragma once

namespace xray::render::RENDER_NAMESPACE
{
enum
{
    R5FLAG_BOUNCE_RAYS = 1 << 0,
    R5FLAG_MIRROR_RAYS = 1 << 1,
    R5FLAG_AIR_RAYS = 1 << 2,
    R5FLAG_SMOKE_RAYS = 1 << 3,
    R5FLAG_AA = 1 << 4,
};
extern Flags32 ps_r5_flags;

extern float ps_r5_sun_size; // radius of the sun in degrees, 0 is a hard shadow
extern float ps_r5_light_size; // radius of a lamp in metres, 0 is a hard shadow
extern float ps_r5_bounce_lumscale; // of the light that surfaces give back
extern float ps_r5_air_haze; // how much of it there is, 1 is what the weather says
extern float ps_r5_cloud_shade; // how much of the sun a cloud takes away, 0: they cast no shadow
extern float ps_r5_relief; // how deep the bumps of the walls are, in widths of their texture, 0: only light and shade
extern float ps_r5_contrast; // between light and shade in the finished picture, 1: as the light was summed up
extern float ps_r5_glow; // how much of what is bright spreads around it
extern int ps_r5_scene_height; // rows of pixels of the scene at most, the smoothing fills a higher window
extern float ps_r5_wind_speed; // in metres a second, instead of that of the weather; below 0 is the weather

void r5_initconsole();
} // namespace xray::render::RENDER_NAMESPACE
