#include "stdafx.h"
#include "LevelTriangles.h"
#include "Layers/xrRender/BufferUtils.h"
#include "Layers/xrRender/FVisual.h"
#include "Layers/xrRender/FProgressive.h"
#include "Layers/xrRender/FTreeVisual.h"

namespace xray::render::RENDER_NAMESPACE
{
bool SLevelTriangles::Find(const dxRender_Visual* visual)
{
    const FTreeVisual* tree = dynamic_cast<const FTreeVisual*>(visual);
    const Fvisual* usual = dynamic_cast<const Fvisual*>(visual);
    const IRender_Mesh* source = tree;
    if (usual)
        source = usual;
    if (!source || !source->p_rm_Vertices || !source->p_rm_Indices)
        return false;

    // the buffer of a model is none of them
    const size_t vertices = source->p_rm_Vertices - RImplementation.nVB.data();
    const size_t triangles = source->p_rm_Indices - RImplementation.nIB.data();
    if (vertices >= RImplementation.nVB.size() || triangles >= RImplementation.nIB.size())
        return false;
    vb = u32(vertices);
    ib = u32(triangles);

    first_vertex = source->vBase;
    vertex_count = source->vCount;
    first = source->iBase;
    count = source->iCount;
    details = nullptr;
    if (const FProgressive* progressive = dynamic_cast<const FProgressive*>(visual))
        details = &progressive->nSWI;
    else if (const FTreeVisual_PM* progressive = dynamic_cast<const FTreeVisual_PM*>(visual))
        details = progressive->pSWI;
    if (details)
    {
        first += details->sw[0].offset;
        count = details->sw[0].num_tris * 3;
    }
    format = RImplementation.getVB_Format(vb);
    stride = GetDeclVertexSize(format, 0);
    corners = CHostBuffer::GetData(source->p_rm_Vertices->GetBufferHandle()) + size_t(first_vertex) * stride;
    indices = reinterpret_cast<const u16*>(CHostBuffer::GetData(source->p_rm_Indices->GetBufferHandle())) + first;
    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
