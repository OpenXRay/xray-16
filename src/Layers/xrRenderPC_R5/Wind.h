#pragma once

namespace xray::render::RENDER_NAMESPACE
{
class dxRender_Visual;

// The wind that moves the trees, the grass, the waves and the clouds of R5: where it blows to, how hard, and how far a
// plant leans in it. The engine has none that comes in gusts, so this one is made of what the weather says.
class CWind
{
public:
    // A tree of the level, or what is kept as one: the wind does not move a car or a stone. A tree comes as several
    // visuals, one for each of its textures, and all of them have the same matrix.
    struct STree
    {
        Fmatrix place;
        Fvector2 hemi; // what its corners say of the open sky is multiplied by x, and y is added
        float ground;  // where the whole tree comes out of it
        float height;  // of the whole tree, 0 if the wind does not move it
    };

    // The trees among RImplementation.Visuals, for CDeferred and CRayTracer: before they load the level.
    void Load();
    void Unload();
    const STree* FindTree(const dxRender_Visual* visual) const; // nullptr if it is none

    // Once in a frame, before anybody asks.
    void Update();

    const Fvector& GetDirection() const { return m_direction; }
    // How far it has come since the start, along x and z.
    const Fvector2& GetTravelled() const { return m_travelled; }
    // From 0 to 1, everywhere: 1 is a storm.
    float GetStrength() const { return m_strength; }
    // How far a plant of that height is pushed aside for every metre above the ground, along x and z.
    Fvector2 GetLean(const Fvector& place, float height) const;
    Fvector2 GetLean(const STree& tree) const;

private:
    // Metres a second there and now: the gusts travel over the land with the wind.
    float GetSpeed(const Fvector& place) const;

    xr_map<const dxRender_Visual*, STree> m_trees;
    float m_strength{};
    Fvector m_direction{ 0.f, 0.f, 1.f };
    Fvector2 m_travelled{ 0.f, 0.f };
};
} // namespace xray::render::RENDER_NAMESPACE
