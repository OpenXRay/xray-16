#include "stdafx.h"
#include "Wind.h"
#include "Layers/xrRender/FBasicVisual.h"
#include "Layers/xrRender/FTreeVisual.h"

#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"

namespace xray::render::RENDER_NAMESPACE
{
static const float STORM = 20.f; // metres a second at a strength of 1

void CWind::Load()
{
    xr_map<std::tuple<float, float, float>, Fvector2> heights; // the lowest and the highest point of every whole tree
    const auto get_root = [](const STree& tree)
    {
        return std::make_tuple(tree.place.c.x, tree.place.c.y, tree.place.c.z);
    };
    xr_vector<STree*> swaying;
    for (dxRender_Visual* visual : RImplementation.Visuals)
    {
        const FTreeVisual* source = dynamic_cast<const FTreeVisual*>(visual);
        if (!source)
            continue;
        STree& tree = m_trees[visual];
        tree.place = source->xform;
        tree.hemi.set(source->c_scale.hemi, source->c_bias.hemi);
        tree.ground = 0.f;
        tree.height = 0.f;

        // what the wind does not move has a shader of its own
        const ShaderElement* element = visual->shader ? visual->shader->E[0]._get() : nullptr;
        if (!element || element->passes.empty() || strstr(element->passes[0]->vs->cName.c_str(), "tree_s"))
            continue;
        const Fbox& box = visual->vis.box;
        Fvector2& ends = heights.emplace(get_root(tree), Fvector2().set(box.vMin.y, box.vMax.y)).first->second;
        ends.set(_min(ends.x, box.vMin.y), _max(ends.y, box.vMax.y));
        swaying.push_back(&tree);
    }
    for (STree* tree : swaying)
    {
        const Fvector2& ends = heights[get_root(*tree)];
        tree->ground = ends.x;
        tree->height = ends.y - ends.x;
    }
}

void CWind::Unload()
{
    m_trees.clear();
}

const CWind::STree* CWind::FindTree(const dxRender_Visual* visual) const
{
    const auto found = m_trees.find(visual);
    return found != m_trees.end() ? &found->second : nullptr;
}

static float GetHash(int x, int y)
{
    u32 n = u32(x) * 374761393u + u32(y) * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return float((n ^ (n >> 16)) & 0xffff) / 65535.f;
}

// Smooth, from 0 to 1, the next hill is about two steps away.
static float GetHills(float x, float y)
{
    const float cell_x = floorf(x), cell_y = floorf(y);
    float u = x - cell_x, v = y - cell_y;
    u *= u * (3.f - 2.f * u);
    v *= v * (3.f - 2.f * v);
    const int i = int(cell_x), k = int(cell_y);
    const float low = GetHash(i, k) * (1.f - u) + GetHash(i + 1, k) * u;
    const float high = GetHash(i, k + 1) * (1.f - u) + GetHash(i + 1, k + 1) * u;
    return low * (1.f - v) + high * v;
}

// The weather of an underground level has no sun at any hour.
static bool HasSky(const CEnvironment::EnvVec& weather)
{
    const auto has_sun = [](const CEnvDescriptor* hour) { return hour->lens_flare != nullptr; };
    return std::any_of(weather.begin(), weather.end(), has_sun);
}

// Metres a second. The weathers of Call of Pripyat leave wind_velocity at zero, there the wind follows from what else
// they say: clouds, rain and lightning bring more of it, and the closer the strikes, the more.
static float GetVelocity(const CEnvironment& environment, const CEnvDescriptor& weather)
{
    if (weather.wind_velocity > 0.f)
        return weather.wind_velocity;
    if (!HasSky(*environment.CurrentWeather))
        return 0.f;
    const float strikes = weather.bolt_period > 0.f ? 22.f / weather.bolt_period : 0.f;
    const float calm = clampr(weather.fog_distance / 250.f, .2f, 1.f); // a thick fog stands only in still air
    return (4.f + 3.f * weather.clouds_color.w) * calm * calm + 8.f * weather.rain_density + strikes;
}

// The weather says how hard it may blow at most. Up to there it rises and falls in the course of minutes.
void CWind::Update()
{
    const CEnvironment& environment = g_pGamePersistent->Environment();
    const float weight = environment.CurrentEnv.weight;
    const float velocity = GetVelocity(environment, *environment.Current[0]) * (1.f - weight) +
        GetVelocity(environment, *environment.Current[1]) * weight;
    const float now = Device.fTimeGlobal;
    const float mood = GetHills(now / 110.f, 3.7f) * .7f + GetHills(now / 35.f, 11.2f) * .3f;
    const float share = clampr((mood - .2f) / .6f, 0.f, 1.f);
    const float speed =
        ps_r5_wind_speed < 0.f ? velocity * (.4f + .6f * share * share * (3.f - 2.f * share)) : ps_r5_wind_speed;
    m_strength = clampr(speed / STORM, 0.f, 1.f);

    const float wanders = (GetHills(now / 60.f, 23.f) - .5f) * deg2rad(50.f);
    m_direction.setHP(environment.CurrentEnv.wind_direction + wanders, 0.f);
    m_travelled.mad(m_travelled, Fvector2().set(m_direction.x, m_direction.z),
        (1.5f + m_strength * STORM * .9f) * Device.fTimeDelta);
}

float CWind::GetSpeed(const Fvector& place) const
{
    const float x = place.x - m_travelled.x, z = place.z - m_travelled.y;
    const float gust = GetHills(x / 30.f, z / 30.f) * .65f + GetHills(x / 11.f + 31.f, z / 11.f) * .35f;
    return m_strength * STORM * (.45f + 1.1f * gust * gust);
}

Fvector2 CWind::GetLean(const Fvector& place, float height) const
{
    const float speed = GetSpeed(place) / STORM;
    const float push = speed * (.35f + .65f * speed) * .95f / (1.f + height * .9f); // tall ones are stiffer
    // swings the slower, the taller it is; what is low only follows the gusts
    const float phase = Device.fTimeGlobal * 7.f / _sqrt(_max(height, .3f)) + place.x * .9f + place.z * .7f;
    const float swing = .4f * _min(1.f, height / 3.f);
    const float along = push * (1.f + swing * _sin(phase));
    const float across = push * swing * .5f * _sin(phase * .77f + 1.3f);
    return Fvector2().set(m_direction.x * along - m_direction.z * across,
        m_direction.z * along + m_direction.x * across);
}

Fvector2 CWind::GetLean(const STree& tree) const
{
    if (tree.height <= 0.f)
        return Fvector2().set(0.f, 0.f);
    return GetLean(Fvector().set(tree.place.c.x, tree.ground, tree.place.c.z), tree.height);
}
} // namespace xray::render::RENDER_NAMESPACE
