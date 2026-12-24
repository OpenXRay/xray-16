#include "stdafx.h"

#include "Layers/xrRender/ResourceManager.h"

// Instead of dx11SH_RT.cpp: HW12 has targets of its own, those of the shared code are only names and sizes.
namespace xray::render::RENDER_NAMESPACE
{
CRT::~CRT()
{
    destroy();

    // release external reference
    RImplementation.Resources->_DeleteRT(this);
}

void CRT::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount /*= 1*/, u32 slices_num /*= 1*/,
    Flags32 flags /*= {}*/)
{
    if (pTexture)
        return;

    R_ASSERT(Name && Name[0] && w && h);
    _order = CPU::QPC();

    dwWidth = w;
    dwHeight = h;
    fmt = f;
    sampleCount = SampleCount;
    n_slices = slices_num;
    dwFlags |= flags.get();
    pTexture = RImplementation.Resources->_CreateTexture(Name);
}

void CRT::destroy() { pTexture = nullptr; }
void CRT::reset_begin() { destroy(); }
void CRT::reset_end() { create(cName.c_str(), dwWidth, dwHeight, fmt, sampleCount, n_slices, { dwFlags }); }

void CRT::set_slice_read(int /*slice*/) {}
void CRT::set_slice_write(u32 /*context_id*/, int /*slice*/) {}
void CRT::resolve_into(CRT& /*destination*/) const {}

void resptrcode_crt::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount, u32 slices_num, Flags32 flags)
{
    _set(RImplementation.Resources->_CreateRT(Name, w, h, f, SampleCount, slices_num, flags));
}
} // namespace xray::render::RENDER_NAMESPACE
