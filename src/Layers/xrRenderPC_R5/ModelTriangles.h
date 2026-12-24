#pragma once

#include "Layers/xrRender/SkeletonXVertRender.h"

struct FSlideWindowItem;

namespace xray::render::RENDER_NAMESPACE
{
class dxRender_Visual;
class CSkeletonX;

// The mesh of a model as it is before its bones bend it, in the memory of the game.
struct SModelTriangles
{
    struct SCorner
    {
        Fvector P;
        u32 N; // as the vertices of the level have them
        u32 T;
        u32 B;
        Fvector2 place; // of the texture
        u32 bones;      // four numbers of a byte
        u32 weights;    // of the first three bones, the last one takes what is left
    };

    // False if it is none that shaders can bend.
    bool Find(const dxRender_Visual* visual);
    void GetCorners(xr_vector<SCorner>& corners) const;
    // As its bones hold it now, in the world.
    void GetBent(const Fmatrix& transform, xr_vector<vertRender>& corners) const;
    Fmatrix GetBone(u32 number, const Fmatrix& transform) const; // from the model to the world, where it stands now
    // Three rows of each, behind what is there already.
    void GetBones(const Fmatrix& transform, xr_vector<Fvector4>& rows) const;

    const CSkeletonX* skeleton;
    const void* vertices; // as CSkeletonX_ext::_Load_hw has made them
    u32 key; // all the copies of a model share it, no other one ever gets it
    u32 corner_count;
    u32 bone_count;
    bool is_rigid; // all of it hangs on a single bone
    const u16* indices;
    u32 index_count;
    u32 first; // index, of the finest level of detail
    u32 count;
    const FSlideWindowItem* details; // all of them, nullptr if there is only one
};
} // namespace xray::render::RENDER_NAMESPACE
