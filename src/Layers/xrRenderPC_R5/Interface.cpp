#include "stdafx.h"
#include "Interface.h"
#include "Layers/xrRenderDX12/Film.h"
#include "Layers/xrRenderDX12/TextureFile.h"

namespace xray::render::RENDER_NAMESPACE
{
// draw in interface.h
struct CInterface::SDraw
{
    Fvector2 size;
    u32 first;
    u32 base;
    u32 bend;
    u32 mode;
};

static const Irect EVERYWHERE = { 0, 0, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION };

// The passes up to PASS_LINES mix like this with what is there: with blenders\Blender_Screen_SET.cpp and the shaders
// hud\ nothing else comes. DX11 has the same numbers for it.
static const D3D12_BLEND BLENDS[][2] = {
    {        D3D12_BLEND_ONE,          D3D12_BLEND_ZERO },
    {  D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_INV_SRC_ALPHA },
    {        D3D12_BLEND_ONE,           D3D12_BLEND_ONE },
    {  D3D12_BLEND_SRC_ALPHA,           D3D12_BLEND_ONE },
    { D3D12_BLEND_DEST_COLOR,          D3D12_BLEND_ZERO },
    { D3D12_BLEND_DEST_COLOR,     D3D12_BLEND_SRC_COLOR },
};

CInterface::CInterface()
{
    m_target = SCREEN;
}

void CInterface::Create()
{
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM; // of the screen, CHW12::CreateScreen
    const D3D12_DESCRIPTOR_HEAP_DESC heap = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, FIRST_PICTURE + MAX_PICTURES,
        D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
    bool is_ready = SUCCEEDED(HW12.pDevice->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_descriptors)));
    for (u32 i = 0; is_ready && i < PASS_LINES; ++i)
        is_ready = HW12.CreatePass("interface", nullptr, CHW12::GetBlend(BLENDS[i][0], BLENDS[i][1]), format, m_root,
            m_passes[i]);
    is_ready = is_ready &&
        HW12.CreatePass("interface", nullptr, CHW12::GetBlend(BLENDS[PASS_OVER][0], BLENDS[PASS_OVER][1]), format,
            m_root, m_passes[PASS_LINES], DXGI_FORMAT_UNKNOWN, D3D12_CULL_MODE_NONE,
            D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE) &&
        HW12.CreatePass("interface", "MENU", CHW12::GetBlend(BLENDS[PASS_SET][0], BLENDS[PASS_SET][1]), format, m_root,
            m_passes[PASS_MENU]);
    CHECK_OR_EXIT(is_ready, "DirectX 12 could not prepare the interface, see the log.");
    m_pictures.Create(m_descriptors.Get(), FIRST_PICTURE, MAX_PICTURES);
}

void CInterface::Destroy()
{
    if (m_root)
        HW12.WaitIdle();
    *this = CInterface();
}

//////////////////////////////////////////////////////////////////////////
// What the game draws

D3D11_RENDER_TARGET_BLEND_DESC CInterface::GetBlend(const SPass& pass)
{
    D3D_BLEND_DESC blend;
    dx11StateUtils::ResetDescription(blend);
    pass.state->state_code.UpdateDesc(blend);
    return blend.RenderTarget[0];
}

bool CInterface::FindLook(const SHostDraw& draw, SBatch& batch)
{
    const SPass& pass = *draw.pass;
    if (!pass.ps || !pass.vs)
        return false;
    struct SShaderMode
    {
        pcstr name;
        u32 mode;
    };
    const SShaderMode pixels[] = { { "stub_default", 0 }, { "stub_default_ma", FADED }, { "hud_font", LETTERS },
        { "font2", INVERTED }, { "simple_color", PLAIN }, { "yuv2rgb", FILM } };
    const SShaderMode corners[] = { { "stub_notransform_t", 0 }, { "stub_notransform_t_m2", DOUBLED },
        { "stub_notransform_t_m4", FOURFOLD }, { "hud_crosshair", 0 }, { "stub_default", IN_WORLD },
        { "editor", IN_WORLD } };
    const u32 pixels_count = sizeof(pixels) / sizeof(pixels[0]), corners_count = sizeof(corners) / sizeof(corners[0]);
    u32 p = 0, c = 0;
    while (p < pixels_count && xr_strcmp(pass.ps->cName, pixels[p].name))
        ++p;
    while (c < corners_count && xr_strcmp(pass.vs->cName, corners[c].name))
        ++c;

    const D3D11_RENDER_TARGET_BLEND_DESC blend = GetBlend(pass);
    batch.pass = blend.BlendEnable ? PASS_OVER : PASS_SET;
    while (blend.BlendEnable && batch.pass < PASS_LINES &&
        (blend.SrcBlend != D3D_BLEND(BLENDS[batch.pass][0]) || blend.DestBlend != D3D_BLEND(BLENDS[batch.pass][1])))
        ++batch.pass;
    CTexture* texture = CTextureFile::GetTexture(pass, "s_base");
    const bool is_known = p < pixels_count && c < corners_count;
    const bool is_lines = draw.type == D3DPT_LINELIST || draw.type == D3DPT_LINESTRIP;
    // lines that mix with nothing, as those of a DEBUG build, have a full alpha: it is the same as PASS_OVER
    if ((!is_known && !texture) || batch.pass == PASS_LINES || (is_lines && batch.pass > PASS_OVER))
    {
        RImplementation.LeaveOut(&pass);
        return false;
    }
    if (!is_known)
        RImplementation.Replace(&pass, "a usual picture");
    if (is_lines)
        batch.pass = PASS_LINES;
    batch.mode = p < pixels_count ? pixels[p].mode : 0;
    batch.mode |= c < corners_count ? corners[c].mode : draw.IsFlat() ? 0 : u32(IN_WORLD);
    batch.base = 0;
    if (batch.mode & PLAIN)
        return true;

    if (!texture)
        return false;
    const ref_constant sampler = pass.constants->get("smp_base");
    D3D_SAMPLER_DESC samplers[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT] = {};
    bool is_used[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT] = {};
    pass.state->state_code.UpdateDesc(samplers, is_used, 0);
    if (sampler && samplers[sampler->samp.index].AddressU == D3D_TEXTURE_ADDRESS_CLAMP)
        batch.mode |= CLAMPED;
    batch.base = GetPicture(*texture);
    return batch.base != u32(-1);
}

u32 CInterface::GetPicture(CTexture& texture)
{
    if (texture.GetFilm())
        return GetFilm(texture);
    const shared_str& name = texture.cName;
    if (!m_pictures.IsLoaded(name))
    {
        HW12.BeginPass();
        m_pictures.Load(name);
        HW12.EndPass();
    }
    const u32 picture = m_pictures.Get(name);
    return picture != u32(-1) ? FIRST_PICTURE + picture : u32(-1);
}

u32 CInterface::GetPicture(const SFilm& film) const
{
    return film.shown ? film.first + film.shown % FILM_VIEWS : u32(-1);
}

u32 CInterface::GetFilm(CTexture& texture)
{
    HW12.BeginPass();
    ID3D12Resource* picture = texture.GetFilm()->Update();
    HW12.EndPass();
    if (!picture)
        return u32(-1);
    SFilm& film = ReserveFilm(&texture);
    if (film.picture.Get() != picture)
        SetPicture(film, picture);
    return GetPicture(film);
}

// ImGui keeps the pixels, so the texture may lose its place among the films and come back.
u32 CInterface::GetFilm(ImTextureData& texture)
{
    SFilm& film = ReserveFilm(&texture);
    if (!film.shown || texture.Status != ImTextureStatus_OK)
    {
        DirectX::Image image = {};
        image.width = texture.Width;
        image.height = texture.Height;
        image.format = DXGI_FORMAT_R8G8B8A8_UNORM;
        image.rowPitch = texture.GetPitch();
        image.slicePitch = texture.GetSizeInBytes();
        image.pixels = texture.Pixels;
        ComPtr<ID3D12Resource> picture;
        HW12.BeginPass();
        const bool is_ready = HW12.CreateTexture(&image, 1, 1, HW12.GetTemporary(), picture);
        HW12.EndPass();
        if (is_ready)
            SetPicture(film, picture.Get());
        texture.SetStatus(ImTextureStatus_OK);
    }
    return GetPicture(film);
}

CInterface::SFilm& CInterface::ReserveFilm(const void* texture)
{
    typedef xr_map<const void*, SFilm> films;
    films::iterator known = m_films.find(texture);
    if (known == m_films.end())
    {
        SFilm film;
        film.first = WINDOWS + m_films.size() * FILM_VIEWS;
        if (m_films.size() == FILMS)
        { // it takes the place of the one that has ended first
            const films::iterator oldest = std::min_element(m_films.begin(), m_films.end(),
                [](const films::value_type& a, const films::value_type& b)
                {
                    return a.second.frame < b.second.frame;
                });
            film = oldest->second;
            m_films.erase(oldest);
        }
        film.shown = 0;
        known = m_films.insert(std::make_pair(texture, film)).first;
    }
    known->second.frame = Device.dwFrame;
    return known->second;
}

void CInterface::SetPicture(SFilm& film, ID3D12Resource* picture)
{
    ++film.shown;
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
    descriptor.ptr +=
        GetPicture(film) * HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pDevice->CreateShaderResourceView(picture, nullptr, descriptor);
    if (film.picture)
        HW12.GetTemporary().push_back(film.picture);
    film.picture = picture;
}

void CInterface::AddCorners(const xr_vector<FVF::TL>& corners, D3DPRIMITIVETYPE type)
{
    switch (type)
    {
    case D3DPT_TRIANGLELIST:
    case D3DPT_LINELIST: m_corners.insert(m_corners.end(), corners.begin(), corners.end()); break;
    case D3DPT_TRIANGLESTRIP:
        for (size_t i = 2; i < corners.size(); ++i)
        { // every second one is turned round
            const FVF::TL triangle[3] = { corners[i - 2 + i % 2], corners[i - 1 - i % 2], corners[i] };
            m_corners.insert(m_corners.end(), triangle, triangle + 3);
        }
        break;
    case D3DPT_LINESTRIP:
        for (size_t i = 1; i < corners.size(); ++i)
            m_corners.insert(m_corners.end(), { corners[i - 1], corners[i] });
        break;
    default: break;
    }
}

void CInterface::Add(const SHostDraw& draw)
{
    SBatch batch;
    const bool is_flat = draw.IsFlat();
    if (!FindLook(draw, batch) || is_flat == !!(batch.mode & IN_WORLD) ||
        (m_target != SCREEN && (!is_flat || !CreateWindows())))
        return;
    batch.scissor = draw.scissor ? *draw.scissor : EVERYWHERE;

    xr_vector<FVF::TL> seen;
    if (is_flat)
        draw.GetCorners(seen);
    else
    {
        xr_vector<FVF::LIT> corners;
        draw.GetCorners(corners);
        Fmatrix full;
        full.mul(Device.mFullTransform, *draw.world);
        for (const FVF::LIT& corner : corners)
        {
            FVF::TL& to = seen.emplace_back();
            full.transform(to.p, Fvector4().set(corner.p.x, corner.p.y, corner.p.z, 1.f));
            to.color = corner.color;
            to.uv = corner.t;
        }
    }
    const u32 first = m_corners.size();
    AddCorners(seen, draw.type);
    if (m_corners.size() > first)
        AddBatch(batch, first);
}

// As ImGui_ImplDX11_RenderDrawData.
void CInterface::Add(const ImDrawData& data)
{
    SBatch batch;
    batch.pass = PASS_OVER;
    batch.mode = CLAMPED;
    for (const ImDrawList* list : data.CmdLists)
        for (const ImDrawCmd& command : list->CmdBuffer)
        {
            const ImTextureRef& texture = command.TexRef; // one of its own, or CTexture::GetImTextureID
            if (command.UserCallback || (!texture._TexData && !texture._TexID))
                continue;
            batch.base = texture._TexData ? GetFilm(*texture._TexData) :
                                            GetPicture(*reinterpret_cast<CTexture*>(texture._TexID));
            batch.scissor.set(int(command.ClipRect.x), int(command.ClipRect.y), int(command.ClipRect.z),
                int(command.ClipRect.w));

            const u32 first = m_corners.size();
            const ImDrawVert* corners = list->VtxBuffer.Data + command.VtxOffset;
            const ImDrawIdx* indices = list->IdxBuffer.Data + command.IdxOffset;
            for (u32 i = 0; i < command.ElemCount; ++i)
            {
                const ImDrawVert& from = corners[indices[i]];
                const u32 color = subst_alpha(bgr2rgb(from.col), color_get_A(from.col));
                m_corners.emplace_back().set(from.pos.x - .5f, from.pos.y - .5f, 0.f, 1.f, color, from.uv.x, from.uv.y);
            }
            AddBatch(batch, first);
        }
}

void CInterface::AddBatch(SBatch& batch, u32 first)
{
    batch.target = m_target;
    batch.first = first;
    batch.count = m_corners.size() - first;
    if (batch.base == u32(-1) || batch.scissor.x1 >= batch.scissor.x2 || batch.scissor.y1 >= batch.scissor.y2)
    { // a film that has not begun, or nothing is let through
        m_corners.resize(first);
        return;
    }
    SBatch* last = m_batches.empty() ? nullptr : &m_batches.back();
    if (last && last->target == batch.target && last->pass == batch.pass && last->base == batch.base &&
        last->mode == batch.mode && last->scissor.cmp(batch.scissor) && last->first + last->count == first)
        last->count += batch.count;
    else
        m_batches.push_back(batch);
}

void CInterface::AddMenu()
{
    SBatch batch;
    batch.target = SCREEN;
    batch.pass = PASS_MENU;
    batch.base = 0;
    batch.mode = 0;
    batch.scissor = EVERYWHERE;
    batch.first = 0;
    batch.count = 3;
    for (u32 i = 0; i < m_batches.size(); ++i)
        if (m_batches[i].target == BEND)
            batch.mode = BENT;
    if (CreateWindows())
        m_batches.push_back(batch);
    m_target = SCREEN;
}

void CInterface::SetTarget(ETarget target)
{
    m_target = target;
}

//////////////////////////////////////////////////////////////////////////
// The drawing

// As large as the screen, that only changes when the GPU has nothing left to do: CHW12::ResizeSwapChain.
bool CInterface::CreateWindows()
{
    const u32 step = HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
    for (u32 i = 0; i < WINDOWS; ++i, descriptor.ptr += step)
    {
        if (m_windows[i] && m_windows[i]->GetDesc().Width == Device.dwWidth &&
            m_windows[i]->GetDesc().Height == Device.dwHeight)
            continue;
        if (!HW12.CreateTarget(DXGI_FORMAT_R8G8B8A8_UNORM, Device.dwWidth, Device.dwHeight, m_windows[i],
                i == BEND - MENU ? CHW12::EVEN : nullptr))
            return false;
        HW12.pDevice->CreateShaderResourceView(m_windows[i].Get(), nullptr, descriptor);
    }
    return true;
}

ID3D12Resource* CInterface::GetTarget(ETarget target) const
{
    return target == SCREEN ? HW12.GetScreen() : m_windows[target - MENU].Get();
}

void CInterface::Draw(const SBatch& batch)
{
    const u32 bend = batch.mode & IN_WORLD ? FIRST_DEPTH + HW12.GetFrame() :
                                             1; // the menu lies in the first descriptor, what bends it in the second
    const D3D12_RESOURCE_DESC desc = GetTarget(batch.target)->GetDesc();
    const D3D12_RECT scissor = { batch.scissor.x1, batch.scissor.y1, batch.scissor.x2, batch.scissor.y2 };
    const SDraw draw = {
        { float(desc.Width), float(desc.Height) },
        batch.first, batch.base, bend, batch.mode
    };
    HW12.pList->SetPipelineState(m_passes[batch.pass].Get());
    HW12.pList->IASetPrimitiveTopology(batch.pass == PASS_LINES ? D3D_PRIMITIVE_TOPOLOGY_LINELIST :
                                                                  D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    HW12.pList->RSSetScissorRects(1, &scissor);
    HW12.pList->SetGraphicsRoot32BitConstants(0, sizeof(draw) / 4, &draw, 0);
    HW12.pList->DrawInstanced(batch.count, 1, 0, 0);
}

void CInterface::Render()
{
    if (m_batches.empty())
        return;
    const D3D12_RESOURCE_STATES drawn = D3D12_RESOURCE_STATE_RENDER_TARGET;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES idle[TARGETS] = { D3D12_RESOURCE_STATE_COMMON,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE }; // as CHW12 creates them
    const bool has_world = std::find_if(m_batches.begin(), m_batches.end(),
                               [](const SBatch& batch)
                               {
                                   return !!(batch.mode & IN_WORLD);
                               }) != m_batches.end();
    ID3D12Resource* depth = has_world ? RImplementation.GetDepth() : nullptr;
    ComPtr<ID3D12Resource> corners;
    HW12.BeginPass();
    if (m_corners.empty() || HW12.CreateUpload(&m_corners.front(), m_corners.size() * sizeof(FVF::TL), corners))
    {
        ID3D12DescriptorHeap* heap = m_descriptors.Get();
        HW12.pList->SetDescriptorHeaps(1, &heap);
        HW12.pList->SetGraphicsRootSignature(m_root.Get());
        if (corners)
        {
            HW12.pList->SetGraphicsRootShaderResourceView(1, corners->GetGPUVirtualAddress());
            HW12.GetTemporary().push_back(corners);
        }
        HW12.pList->SetGraphicsRootDescriptorTable(2, m_descriptors->GetGPUDescriptorHandleForHeapStart());
        if (depth)
        {
            D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
            descriptor.ptr += (FIRST_DEPTH + HW12.GetFrame()) *
                HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            HW12.pDevice->CreateShaderResourceView(depth, nullptr, descriptor);
            const D3D12_RESOURCE_BARRIER begin = CHW12::GetTransition(depth, D3D12_RESOURCE_STATE_COMMON, read);
            HW12.pList->ResourceBarrier(1, &begin);
        }

        for (u32 i = 0; i < m_batches.size(); ++i)
        {
            const ETarget target = m_batches[i].target;
            if (!i || target != m_batches[i - 1].target)
            {
                const D3D12_RESOURCE_BARRIER begin = CHW12::GetTransition(GetTarget(target), idle[target], drawn);
                HW12.pList->ResourceBarrier(1, &begin);
                HW12.SetTarget(GetTarget(target));
                if (target == MENU)
                    HW12.ClearTarget();
                if (target == BEND)
                    HW12.ClearTarget(CHW12::EVEN);
            }
            const D3D12_RESOURCE_BARRIER before[2] = { CHW12::GetTransition(m_windows[0].Get(), idle[MENU], read),
                CHW12::GetTransition(m_windows[1].Get(), idle[BEND], read) };
            const D3D12_RESOURCE_BARRIER after[2] = { CHW12::GetTransition(m_windows[0].Get(), read, idle[MENU]),
                CHW12::GetTransition(m_windows[1].Get(), read, idle[BEND]) };
            if (m_batches[i].pass == PASS_MENU)
                HW12.pList->ResourceBarrier(2, before);
            Draw(m_batches[i]);
            if (m_batches[i].pass == PASS_MENU)
                HW12.pList->ResourceBarrier(2, after);
            if (i + 1 == m_batches.size() || target != m_batches[i + 1].target)
            {
                const D3D12_RESOURCE_BARRIER end = CHW12::GetTransition(GetTarget(target), drawn, idle[target]);
                HW12.pList->ResourceBarrier(1, &end);
            }
        }
        if (depth)
        {
            const D3D12_RESOURCE_BARRIER end = CHW12::GetTransition(depth, read, D3D12_RESOURCE_STATE_COMMON);
            HW12.pList->ResourceBarrier(1, &end);
        }
    }
    HW12.EndPass();
    m_batches.clear();
    m_corners.clear();
}
} // namespace xray::render::RENDER_NAMESPACE
