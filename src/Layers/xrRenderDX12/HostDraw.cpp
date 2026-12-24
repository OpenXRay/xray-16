#include "stdafx.h"

namespace xray::render::RENDER_NAMESPACE
{
// Of the first of that kind in a corner, u32(-1) if there is none.
static u32 GetOffset(const SDeclaration& format, u8 usage)
{
    for (const VertexElement& element : format.dcl_code)
        if (element.Stream != 0xff && element.Usage == usage && !element.UsageIndex)
            return element.Offset;
    return u32(-1);
}

bool SHostDraw::IsFlat() const
{
    return GetOffset(*decl, D3DDECLUSAGE_POSITIONT) != u32(-1);
}

template <class T>
static void ReadCorners(const SHostDraw& draw, xr_vector<T>& to, Fvector2 T::*texture)
{
    const u32 color = GetOffset(*draw.decl, D3DDECLUSAGE_COLOR);
    const u32 place = GetOffset(*draw.decl, D3DDECLUSAGE_TEXCOORD);
    to.resize(draw.count);
    for (u32 i = 0; i < draw.count; ++i)
    {
        const u8* from = draw.corners + size_t(draw.indices ? draw.indices[i] : i) * draw.stride;
        to[i].p = *reinterpret_cast<const decltype(to[i].p)*>(from);
        to[i].color = color == u32(-1) ? u32(-1) : *reinterpret_cast<const u32*>(from + color);
        to[i].*texture = place == u32(-1) ? Fvector2().set(0.f, 0.f) : *reinterpret_cast<const Fvector2*>(from + place);
    }
}

void SHostDraw::GetCorners(xr_vector<FVF::LIT>& to) const
{
    ReadCorners(*this, to, &FVF::LIT::t);
}

void SHostDraw::GetCorners(xr_vector<FVF::TL>& to) const
{
    ReadCorners(*this, to, &FVF::TL::uv);
}

// Who draws it depends on what the frame is busy with: r5_R_render.cpp.
void Draw(const SHostDraw& draw)
{
    if (!draw.pass || !draw.decl || !draw.count)
        return;
    if (RImplementation.Deferred.IsCollecting())
        RImplementation.Deferred.Add(draw);
    else if (RImplementation.Forward.IsCollecting())
        RImplementation.Forward.Add(draw);
    else
        RImplementation.Interface.Add(draw);
}
} // namespace xray::render::RENDER_NAMESPACE
