#pragma once

struct FSlideWindowItem;

namespace xray::render::RENDER_NAMESPACE
{
class dxRender_Visual;

// Where a visual of the level has its triangles in the big buffers of level.geom.
struct SLevelTriangles
{
    // False if it has none of its own there.
    bool Find(const dxRender_Visual* visual);

    u32 vb; // numbers of the buffers, as level.geom has them
    u32 ib;
    u32 first_vertex;
    u32 vertex_count;
    u32 first; // index, of the finest level of detail
    u32 count;
    const u8* corners; // the first vertex in the memory of the game
    const u16* indices; // and the first index
    const FSlideWindowItem* details; // all of them, nullptr if there is only one
    const VertexElement* format;
    u32 stride;
};

// Out of the four bytes that the vertices keep it in.
inline Fvector GetNormal(u32 color)
{
    return { color_get_R(color) / 127.5f - 1.f, color_get_G(color) / 127.5f - 1.f, color_get_B(color) / 127.5f - 1.f };
}
} // namespace xray::render::RENDER_NAMESPACE
