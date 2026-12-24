#pragma once

#include "Layers/xrRender/FVF.h"

namespace xray::render::RENDER_NAMESPACE
{
// CBackend of R5, instead of dx11R_Backend_Runtime.h. It remembers what the shared code tells it, as that one does,
// but there is no device behind it: Render hands over all that it takes to draw, and this is the only way out.
struct SHostDraw
{
    const SPass* pass;
    const SDeclaration* decl; // of the corners
    const u8* corners; // the first of them that is used without an index, or that an index of 0 means
    u32 stride;
    const u16* indices; // nullptr if the corners come one after another
    u32 count; // of the indices, or of the corners
    D3DPRIMITIVETYPE type;
    bool is_two_sided;
    const Fmatrix* world;
    const Irect* scissor; // nullptr lets all of it through

    // They lie on the screen already, not in the world.
    bool IsFlat() const;
    // One after another, as they are drawn, with what their format has of a colour and of a place in the texture.
    void GetCorners(xr_vector<FVF::LIT>& to) const;
    void GetCorners(xr_vector<FVF::TL>& to) const;
};
void Draw(const SHostDraw& draw);

IC u32 GetIndexCount(D3DPRIMITIVETYPE T, u32 iPrimitiveCount)
{
    switch (T)
    {
    case D3DPT_POINTLIST: return iPrimitiveCount;
    case D3DPT_LINELIST: return iPrimitiveCount * 2;
    case D3DPT_LINESTRIP: return iPrimitiveCount + 1;
    case D3DPT_TRIANGLELIST: return iPrimitiveCount * 3;
    case D3DPT_TRIANGLESTRIP: return iPrimitiveCount + 2;
    default: return 0;
    }
}

IC void CBackend::Render(D3DPRIMITIVETYPE T, u32 baseV, u32 startV, u32 countV, u32 startI, u32 PC)
{
    stat.render.calls++;
    stat.render.verts += countV;
    stat.render.polys += PC;
    if (!vb || !ib)
        return;
    const u8* corners = static_cast<CHostBuffer*>(vb)->GetData() + size_t(baseV) * vb_stride;
    const u16* indices = reinterpret_cast<const u16*>(static_cast<CHostBuffer*>(ib)->GetData()) + startI;
    Draw({ active_pass, decl, corners, vb_stride, indices, GetIndexCount(T, PC), T, cull_mode == CULL_NONE,
        &get_xform_world(), HW.get_context(context_id)->GetScissor() });
}

IC void CBackend::Render(D3DPRIMITIVETYPE T, u32 startV, u32 PC)
{
    stat.render.calls++;
    stat.render.verts += 3 * PC;
    stat.render.polys += PC;
    if (!vb)
        return;
    const u8* corners = static_cast<CHostBuffer*>(vb)->GetData() + size_t(startV) * vb_stride;
    Draw({ active_pass, decl, corners, vb_stride, nullptr, GetIndexCount(T, PC), T, cull_mode == CULL_NONE,
        &get_xform_world(), HW.get_context(context_id)->GetScissor() });
}

IC void CBackend::set_Geometry(SGeometry* _geom)
{
    set_Format(&*_geom->dcl);
    set_Vertices(_geom->vb, _geom->vb_stride);
    set_Indices(_geom->ib);
}

ICF void CBackend::set_Format(SDeclaration* _decl)
{
    if (decl != _decl)
    {
        stat.decl++;
        decl = _decl;
    }
}

ICF void CBackend::set_Vertices(ID3DVertexBuffer* _vb, u32 _vb_stride)
{
    if (vb != _vb || vb_stride != _vb_stride)
    {
        stat.vb++;
        vb = _vb;
        vb_stride = _vb_stride;
    }
}

ICF void CBackend::set_Indices(ID3DIndexBuffer* _ib)
{
    if (ib != _ib)
    {
        stat.ib++;
        ib = _ib;
    }
}

IC void CBackend::set_Constants(R_constant_table* C)
{
    if (ctable == C)
        return;
    ctable = C;
    xforms.unmap();
    hemi.unmap();
    tree.unmap();
    LOD.unmap();
}

IC void CBackend::set_Scissor(const Irect* R)
{
    HW.get_context(context_id)->RSSetScissorRects(R ? 1 : 0, reinterpret_cast<const D3D_RECT*>(R));
}

IC void CBackend::set_xform(u32 /*ID*/, const Fmatrix& /*M*/) { stat.xforms++; }

// The targets, and the shaders by themselves, mean nothing without D3D11.
IC void CBackend::set_RT(ID3DRenderTargetView* /*RT*/, u32 /*ID*/) {}
IC void CBackend::set_ZB(ID3DDepthStencilView* /*ZB*/) {}
IC void CBackend::set_pass_targets(
    const ref_rt& /*_1*/, const ref_rt& /*_2*/, const ref_rt& /*_3*/, const ref_rt& /*zb*/) {}
IC void CBackend::ClearRT(ID3DRenderTargetView* /*rt*/, const Fcolor& /*color*/) {}
IC void CBackend::ClearZB(ID3DDepthStencilView* /*zb*/, float /*depth*/) {}
IC void CBackend::ClearZB(ID3DDepthStencilView* /*zb*/, float /*depth*/, u8 /*stencil*/) {}
IC bool CBackend::ClearRTRect(
    ID3DRenderTargetView* /*rt*/, const Fcolor& /*color*/, size_t /*numRects*/, const Irect* /*rects*/)
{
    return true;
}
IC bool CBackend::ClearZBRect(
    ID3DDepthStencilView* /*zb*/, float /*depth*/, size_t /*numRects*/, const Irect* /*rects*/)
{
    return true;
}
IC void CBackend::SetViewport(const D3D_VIEWPORT& /*viewport*/) const {}

ICF void CBackend::set_PS(ID3DPixelShader* /*_ps*/, LPCSTR /*_n*/) {}
ICF void CBackend::set_GS(ID3DGeometryShader* /*_gs*/, LPCSTR /*_n*/) {}
ICF void CBackend::set_HS(ID3D11HullShader* /*_hs*/, LPCSTR /*_n*/) {}
ICF void CBackend::set_DS(ID3D11DomainShader* /*_ds*/, LPCSTR /*_n*/) {}
ICF void CBackend::set_CS(ID3D11ComputeShader* /*_cs*/, LPCSTR /*_n*/) {}
ICF void CBackend::set_VS(ID3DVertexShader* /*_vs*/, LPCSTR /*_n*/) {}
ICF void CBackend::set_VS(ref_vs& /*_vs*/) {}
ICF void CBackend::set_VS(SVS* /*_vs*/) {}
ICF bool CBackend::is_TessEnabled() { return false; }
IC void CBackend::Compute(u32 /*ThreadGroupCountX*/, u32 /*ThreadGroupCountY*/, u32 /*ThreadGroupCountZ*/) {}

// How to mix, and what the depth and the stencil do, is known from the state of the pass.
IC void CBackend::set_Stencil(u32 /*_enable*/, u32 /*_func*/, u32 /*_ref*/, u32 /*_mask*/, u32 /*_writemask*/,
    u32 /*_fail*/, u32 /*_pass*/, u32 /*_zfail*/) {}
IC void CBackend::set_Z(u32 /*_enable*/) {}
IC void CBackend::set_ZFunc(u32 /*_func*/) {}
IC void CBackend::set_AlphaRef(u32 /*_value*/) {}
IC void CBackend::set_ColorWriteEnable(u32 /*_mask*/) {}
ICF void CBackend::set_CullMode(u32 _mode) { cull_mode = _mode; }
ICF void CBackend::set_FillMode(u32 /*_mode*/) {}
ICF void CBackend::SetTextureFactor(u32 /*factor*/) const {}
ICF void CBackend::SetAmbient(u32 /*factor*/) const {}

IC void CBackend::get_ConstantDirect(
    const shared_str& /*n*/, size_t /*DataSize*/, void** pVData, void** pGData, void** pPData)
{
    if (pVData)
        *pVData = nullptr;
    if (pGData)
        *pGData = nullptr;
    if (pPData)
        *pPData = nullptr;
}

IC void CBackend::gpu_mark_begin(const wchar_t* /*name*/) {}
IC void CBackend::gpu_mark_end() {}
} // namespace xray::render::RENDER_NAMESPACE
