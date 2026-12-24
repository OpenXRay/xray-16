#include "stdafx.h"
#include "Deferred.h"
#include "Forward.h"
#include "LevelTriangles.h"
#include "ModelTriangles.h"
#include "Layers/xrRenderDX12/Film.h"
#include "Layers/xrRenderDX12/TextureFile.h"
#include "Layers/xrRender/BufferUtils.h"
#include "Layers/xrRender/FBasicVisual.h"
#include "Layers/xrRender/FLOD.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"
#include "xrCore/Threading/TaskManager.hpp"

namespace xray::render::RENDER_NAMESPACE
{
static const float HANDS_DEPTH = .02f; // the hands lie before it, all the rest behind: HUD in the shaders

// frame in deferred.h, as far from each other as a view of the constants wants it
struct alignas(D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT) CDeferred::SParams
{
    Fmatrix view_project;
    Fmatrix view;
    float mip_bias;
    float height;
    float relief;
    float moment;
    Fvector4 wave;
    Fvector2 wind;
    Fvector2 jitter;
    Fvector2 size;
    Fvector2 to_depth;
    Fmatrix before;
    Fvector eye_before;
    float unused3;
    Fvector eye;
    float unused4;
    Fvector ahead;
};

// tree in deferred.h
struct CDeferred::STree
{
    Fvector4 to_world[3];
    Fvector2 hemi;
    Fvector2 lean;
    float ground;
    Fvector unused;
};

// tufts in deferred.h
struct CDeferred::STufts
{
    Fvector4 wave;
    Fvector2 wind;
    u32 first;
    u32 unused;
};

// A corner of a tuft, as deferred.vs reads it.
struct CDeferred::SBlade
{
    Fvector P;
    Fvector2 place;
    float height; // from 0 at the ground to 1
};

static const float NONE[4] = { 0.f, 0.f, 0.f, 0.f };
static const float FAR_AWAY[4] = { 1.f, 1.f, 1.f, 1.f }; // the depth where there is nothing

enum
{
    BUMP = 1,
    DETAIL = 2,
    DETAIL_BUMP = 4,
    LIGHT_MAP = 8,
    PARALLAX = 16,
    SWAYS = 32,
    RELIEF = 64,
    PAINTED = 128
}; // mode of SDraw

CDeferred::CDeferred()
{
    m_loading = 0;
    m_motion_frame = u32(-1);
    m_is_collecting = false;
}

void CDeferred::Create()
{
    const DXGI_FORMAT formats[4] = { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_FLOAT,
        DXGI_FORMAT_R16G16B16A16_FLOAT }; // rt_Position, rt_Color, the depth, the motion
    const D3D12_DESCRIPTOR_HEAP_DESC heap = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MAX_PICTURES,
        D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
    const D3D12_DESCRIPTOR_HEAP_DESC targets = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, TARGETS };
    const D3D12_DESCRIPTOR_HEAP_DESC nearest = { D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1 };
    const D3D12_RENDER_TARGET_BLEND_DESC doubled = CHW12::GetBlend(D3D12_BLEND_DEST_COLOR, D3D12_BLEND_SRC_COLOR),
                                         over = CHW12::GetBlend(D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_INV_SRC_ALPHA);
    D3D12_RENDER_TARGET_BLEND_DESC covers =
        CHW12::GetBlend(D3D12_BLEND_ONE, D3D12_BLEND_SRC1_COLOR); // and it is wet: the gloss lies in alpha
    covers.DestBlendAlpha = D3D12_BLEND_SRC1_ALPHA;
    covers.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    D3D12_RENDER_TARGET_BLEND_DESC alone = covers;
    alone.BlendEnable = FALSE;
    const bool created = HW12.CreatePass("deferred", nullptr, formats, 4, m_root, m_passes[PASS_SOLID]) &&
        HW12.CreatePass("deferred", "GROUND", formats, 4, m_root, m_passes[PASS_GROUND]) &&
        HW12.CreatePass("deferred", "HOLES", formats, 4, m_root, m_passes[PASS_HOLES]) &&
        HW12.CreatePass("deferred", "TREE", formats, 4, m_root, m_passes[PASS_TREE]) &&
        HW12.CreatePass("deferred", "TREE_HOLES", formats, 4, m_root, m_passes[PASS_TREE_HOLES]) &&
        HW12.CreatePass("deferred", "MODEL", formats, 4, m_root, m_passes[PASS_MODEL]) &&
        HW12.CreatePass("deferred", "MODEL_HOLES", formats, 4, m_root, m_passes[PASS_MODEL_HOLES]) &&
        HW12.CreatePass("deferred", "GRASS", formats, 4, m_root, m_passes[PASS_GRASS], D3D12_CULL_MODE_NONE) &&
        HW12.CreatePass("deferred", "LOD", formats, 4, m_root, m_passes[PASS_LOD], D3D12_CULL_MODE_NONE) &&
        HW12.CreatePass("marks", "LEVEL", doubled, formats[1], m_root, m_passes[PASS_LEVEL_MARK], DXGI_FORMAT_D32_FLOAT,
            D3D12_CULL_MODE_BACK) &&
        HW12.CreatePass("marks", "LEVEL", over, formats[1], m_root, m_passes[PASS_LEVEL_MARK_OVER],
            DXGI_FORMAT_D32_FLOAT, D3D12_CULL_MODE_BACK) &&
        HW12.CreatePass("marks", nullptr, doubled, formats[1], m_root, m_passes[PASS_MARK], DXGI_FORMAT_D32_FLOAT,
            D3D12_CULL_MODE_BACK) &&
        HW12.CreatePass("marks", nullptr, doubled, formats[1], m_root, m_passes[PASS_BODY_MARK],
            DXGI_FORMAT_D32_FLOAT) &&
        HW12.CreatePass("marks", "BLOOD", covers, formats[1], m_root, m_passes[PASS_BLOOD], DXGI_FORMAT_D32_FLOAT,
            D3D12_CULL_MODE_BACK) &&
        HW12.CreatePass("marks", "BLOOD", covers, formats[1], m_root, m_passes[PASS_BODY_BLOOD],
            DXGI_FORMAT_D32_FLOAT) &&
        HW12.CreatePass("marks", "SCREEN", over, formats[1], m_root, m_passes[PASS_SCREEN], DXGI_FORMAT_D32_FLOAT) &&
        HW12.CreatePass("deferred", "SHINE", alone, DXGI_FORMAT_R16_FLOAT, m_root, m_passes[PASS_SHINE],
            DXGI_FORMAT_D32_FLOAT, D3D12_CULL_MODE_BACK) &&
        HW12.CreatePass("deferred", "MODEL_SHINE", alone, DXGI_FORMAT_R16_FLOAT, m_root, m_passes[PASS_MODEL_SHINE],
            DXGI_FORMAT_D32_FLOAT, D3D12_CULL_MODE_BACK) &&
        SUCCEEDED(HW12.pDevice->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_descriptors))) &&
        SUCCEEDED(HW12.pDevice->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&m_target_views))) &&
        SUCCEEDED(HW12.pDevice->CreateDescriptorHeap(&nearest, IID_PPV_ARGS(&m_depth_view))) &&
        HW12.CreateCommandList(m_list) && CreateTargets();
    CHECK_OR_EXIT(created, "DirectX 12 could not prepare the surfaces of the level, see the log.");
}

void CDeferred::Destroy()
{
    if (m_root)
        HW12.WaitIdle();
    *this = CDeferred();
}

void CDeferred::Reset()
{
    HW12.WaitIdle();
    CHECK_OR_EXIT(CreateTargets(), "DirectX 12 could not prepare the surfaces for this resolution, see the log.");
}

bool CDeferred::CreateTargets()
{
    const u32 width = HW.m_SceneWidth, height = HW.m_SceneHeight;
    if (!HW12.CreateShared(DXGI_FORMAT_R16_FLOAT, width, height, m_shine) ||
        !HW12.CreateShared(DXGI_FORMAT_R16G16B16A16_FLOAT, width, height, m_position) ||
        !HW12.CreateShared(DXGI_FORMAT_R8G8B8A8_UNORM, width, height, m_color) ||
        !HW12.CreateShared(DXGI_FORMAT_R32_FLOAT, width, height, m_depth, FAR_AWAY) ||
        !HW12.CreateTarget(DXGI_FORMAT_R16G16B16A16_FLOAT, width, height, m_motion) ||
        !HW12.CreateTarget(DXGI_FORMAT_D32_FLOAT, width, height, m_depth_buffer))
        return false;
    CreateViews();
    return true;
}

void CDeferred::CreateViews()
{
    ID3D12Resource* targets[TARGETS] = { m_position.Get(), m_color.Get(), m_depth.Get(), m_motion.Get(),
        m_shine.Get() };
    for (u32 i = 0; i < TARGETS; ++i)
        HW12.pDevice->CreateRenderTargetView(targets[i], nullptr, GetTargetView(i));
    HW12.pDevice->CreateDepthStencilView(m_depth_buffer.Get(), nullptr,
        m_depth_view->GetCPUDescriptorHandleForHeapStart());
}

D3D12_CPU_DESCRIPTOR_HANDLE CDeferred::GetTargetView(u32 target) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_target_views->GetCPUDescriptorHandleForHeapStart();
    descriptor.ptr += target * HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return descriptor;
}

//////////////////////////////////////////////////////////////////////////
// The level

void CDeferred::AddVertices(const void* data, u32 size)
{
    ComPtr<ID3D12Resource> buffer;
    HW12.BeginPass();
    HW12.CreateCopy(data, size, HW12.GetTemporary(), buffer);
    HW12.EndPass();
    m_vertices.push_back(buffer);
}

bool CDeferred::CreateIndices(const void* data, u32 size, ComPtr<ID3D12Resource>& buffer)
{
    if (!HW12.CreateCopy(data, size, HW12.GetTemporary(), buffer))
        return false;
    const D3D12_RESOURCE_BARRIER readable = CHW12::GetTransition(buffer.Get(),
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_INDEX_BUFFER);
    HW12.pList->ResourceBarrier(1, &readable);
    return true;
}

void CDeferred::AddIndices(const void* data, u32 size)
{
    ComPtr<ID3D12Resource> buffer;
    HW12.BeginPass();
    CreateIndices(data, size, buffer);
    HW12.EndPass();
    m_indices.push_back(buffer);
}

u32 CDeferred::LoadTexture(CTexture* texture)
{
    if (!texture)
        return u32(-1);
    const shared_str& name = texture->cName;
    const xr_map<shared_str, u32>::const_iterator known = m_textures.find(name);
    if (known != m_textures.end())
        return known->second;

    u32 index = u32(-1);
    CTextureFile file;
    ComPtr<ID3D12Resource> picture;
    if (CFilm* film = texture->GetFilm())
        picture = film->Update();
    else if (file.Open(name, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION))
        HW12.CreateTexture(file.levels, file.count, 1, HW12.GetTemporary(), picture);
    if (picture && m_pictures.size() < MAX_PICTURES)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
        descriptor.ptr +=
            m_pictures.size() * HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        HW12.pDevice->CreateShaderResourceView(picture.Get(), nullptr, descriptor);
        index = m_pictures.size();
        m_pictures.push_back(picture);
        for (u32 i = 0; i < file.count; ++i)
            m_loading += file.levels[i].slicePitch;
        if (m_loading > (128 << 20))
        {
            // or the copies of all of them would lie in the memory at once
            HW12.EndPass();
            HW12.WaitIdle();
            HW12.GetTemporary().clear();
            HW12.BeginPass();
            m_loading = 0;
        }
    }
    m_textures[name] = index;
    return index;
}

const Fvector2& CDeferred::GetHeights(const shared_str& name, u32 mode)
{
    const xr_map<shared_str, Fvector2>::const_iterator known = m_heights.find(name);
    if (known != m_heights.end())
        return known->second;

    // a few points may lie as they like, the rest tells
    Fvector2 heights = { 0.f, 0.f };
    CTextureFile file;
    DirectX::ScratchImage plain;
    if (file.Open(name, 128) && SUCCEEDED(CTextureFile::Unpack(file.levels[0], plain)))
    {
        const DirectX::Image& image = *plain.GetImage(0, 0, 0);
        const u32 few = u32(image.width * image.height / 40);
        u32 found[256] = {};
        for (size_t y = 0; y < image.height; ++y)
            for (size_t x = 0; x < image.width; ++x)
            {
                const u8* pixel = image.pixels + y * image.rowPitch + x * 4;
                ++found[mode & PAINTED ? (pixel[0] + pixel[1] + pixel[2]) / 3 : pixel[3]];
            }
        u32 low = 0, high = 255;
        for (u32 sum = found[low]; sum <= few && low < 255; sum += found[++low])
            ;
        for (u32 sum = found[high]; sum <= few && high > low; sum += found[--high])
            ;
        heights.set(low / 255.f, high / 255.f);
    }
    return m_heights.insert(std::make_pair(name, heights)).first->second;
}

// As the game has it, but for what is polished: is_polished in surface.h.
static float GetMaterial(const shared_str& texture)
{
    // tiles, marble, linoleum, panes, visors, screens; but not what is left where the tiles have come off, nor a wall
    // of rough stones
    static constexpr pcstr polished[] = { "plitk", "plitc", "tile\\", "floor_tile_01", "floor_tile_02", "floor_tile_04",
        "floor_tile_09", "mramor", "marble", "linol", "glas", "steklo", "wind_transp", "monitor", "prop_komp",
        "prop_tv" };
    const bool is_rough = strstr(texture.c_str(), "mortar") || strstr(texture.c_str(), "walls_white_02");
    for (const pcstr name : polished)
        if (!is_rough && strstr(texture.c_str(), name))
            return 4.9f;
    return RImplementation.Resources->m_textures_description.GetMaterial(texture);
}

const SPass* CDeferred::GetPass(const ShaderElement* element)
{
    const bool is_solid =
        element && !element->passes.empty() && !(element->flags.iPriority / 2) && !element->flags.bStrictB2F;
    return is_solid ? element->passes[0]._get() : nullptr;
}

// What Blender_BmmD.cpp calls the four that the ground is mixed of, and their bumps.
static constexpr pcstr GROUNDS[4] = { "s_dt_r", "s_dt_g", "s_dt_b", "s_dt_a" };
static constexpr pcstr GROUND_BUMPS[4] = { "s_dn_r", "s_dn_g", "s_dn_b", "s_dn_a" };

bool CDeferred::FindLook(const SPass* drawn, u32 shape, SLook& look)
{
    look.pass = PASSES;
    look.film = nullptr;
    if (!drawn || !drawn->ps || !drawn->vs)
        return false;
    const SPass& pass = *drawn;
    const pcstr name = pass.ps->cName.c_str(), corners = pass.vs->cName.c_str();
    const auto has = [&pass](pcstr constant) { return CTextureFile::GetTexture(pass, constant) != nullptr; };
    const D3D11_RENDER_TARGET_BLEND_DESC blend = CInterface::GetBlend(pass);
    const bool mixes = !!blend.BlendEnable;
    const bool is_doubled = mixes && blend.SrcBlend == D3D_BLEND_DEST_COLOR && blend.DestBlend == D3D_BLEND_SRC_COLOR;
    const bool is_over = mixes && blend.SrcBlend == D3D_BLEND_SRC_ALPHA && blend.DestBlend == D3D_BLEND_INV_SRC_ALPHA;

    // deffer_base[_lmh][_aref]_flat|_bump|_steep[_d|_db][-hq], as uber_deffer puts it together; of the ground
    // deffer_impl_flat[_d]; and some that stand alone
    const bool on_level = shape == PASS_SOLID, is_loose = shape == PASSES;
    const bool is_usual =
        !is_loose && !strncmp(name, "deffer_base_", 12) && !strstr(name, "_atoc") && !strchr(name, '(');
    const bool is_lod = is_loose && !strcmp(name, "lod"), is_screen = is_loose && !strcmp(name, "hud3d");
    bool is_ground = on_level && !strncmp(name, "deffer_impl_flat", 16);
    bool is_mark = is_loose && !strcmp(name, "stub_default_ma"), is_level_mark = on_level && !strcmp(name, "simple");
    const bool is_known = is_usual || is_lod || is_screen || is_ground || is_mark || is_level_mark;
    if (!is_known)
    {
        // a mod has brought it: how it mixes and what textures it reads tell what it stands for
        is_mark = is_loose && mixes;
        is_level_mark = on_level && mixes;
        is_ground = on_level && !mixes && has("s_mask") && std::all_of(GROUNDS, GROUNDS + 4, has) &&
            std::all_of(GROUND_BUMPS, GROUND_BUMPS + 4, has);
    }
    if ((is_mark && !is_doubled) || (is_level_mark && !is_doubled && !is_over) || (is_screen && !is_over) ||
        (!is_known && !is_mark && !is_level_mark && (is_loose || mixes)))
        return false;

    const bool has_holes = !!strstr(name, "aref");
    SDraw& draw = look.draw;
    ZeroMemory(&draw, sizeof(draw));
    if (is_known)
    {
        const pcstr detail = strstr(name, "_d");
        const bool has_detail = detail && (detail[2] == 0 || detail[2] == '-' || detail[2] == 'b');
        // the relief of _steep is that of every wall here
        const bool is_steep = !!strstr(name, "_steep"), has_bump = is_steep || strstr(name, "_bump");
        draw.mode = (has_bump ? BUMP : 0) | (is_steep || (has_bump && strstr(name, "-hq")) ? PARALLAX : 0) |
            (has_detail ? DETAIL : 0) | (has_detail && detail[2] == 'b' ? DETAIL_BUMP : 0) |
            (strstr(name, "_lmh") ? LIGHT_MAP : 0);
    }
    else if (is_ground)
        draw.mode = DETAIL;
    else if (!mixes && shape != PASS_GRASS)
        draw.mode = (has("s_bump") && has("s_bumpX") ? BUMP | PARALLAX : 0) | (has("s_detail") ? DETAIL : 0) |
            (has("s_detail") && has("s_detailBump") && has("s_detailBumpX") ? DETAIL_BUMP : 0) |
            (on_level && has("s_hemi") ? LIGHT_MAP : 0);

    CTexture* painted = CTextureFile::GetTexture(pass, "s_base");
    if (!painted)
        return false;
    const shared_str& base = painted->cName;
    look.film = painted->GetFilm();
    draw.base = LoadTexture(painted);
    draw.bump = is_lod ? LoadTexture(CTextureFile::GetTexture(pass, "s_hemi")) : 0;
    if (draw.base == u32(-1) || draw.bump == u32(-1))
        return false;
    // the rest can still be seen if one of these is missing
    const auto load = [&](pcstr constant, u32 asks, u32 rest = 0) -> u32
    {
        const u32 texture = draw.mode & asks ? LoadTexture(CTextureFile::GetTexture(pass, constant)) : 0;
        if (texture != u32(-1))
            return texture;
        draw.mode &= ~(asks | rest);
        return 0;
    };
    if (draw.mode & BUMP)
        draw.bump = load("s_bump", BUMP, PARALLAX);
    draw.bump_rest = load("s_bumpX", BUMP, PARALLAX);
    draw.detail = load(is_ground ? "s_mask" : "s_detail", DETAIL, DETAIL_BUMP);
    draw.detail_bump = load("s_detailBump", DETAIL_BUMP);
    draw.detail_bump_rest = load("s_detailBumpX", DETAIL_BUMP);
    draw.light_map = load("s_hemi", LIGHT_MAP);
    for (u32 i = 0; is_ground && i < 4; ++i)
    {
        draw.grounds[i] = load(GROUNDS[i], DETAIL);
        draw.ground_bumps[i] = load(GROUND_BUMPS[i], DETAIL);
    }
    if (draw.mode & PARALLAX)
    {
        // on a body it would swim, and every new one would stop the game for a moment; and what has holes is a thin
        // sheet: the look would catch a bar of a grate in one frame and miss it in the next one
        if (shape != PASS_MODEL && !has_holes)
            draw.heights = GetHeights(CTextureFile::GetName(pass, "s_bumpX"), draw.mode);
        if (draw.heights.y - draw.heights.x > 0.08f) // else it is flat, and only the packing trembles
            draw.mode |= RELIEF;
    }
    if (is_usual && !(draw.mode & BUMP) && !has_holes && !strncmp(corners, "deffer_base_", 12) && !look.film)
    {
        // a house that is only a picture: large walls, windows and all
        draw.heights = GetHeights(base, PAINTED);
        if (draw.heights.y - draw.heights.x > 0.15f)
        {
            draw.mode |= PAINTED | PARALLAX | RELIEF;
            draw.bump_rest = draw.base;
        }
    }
    const CTextureDescrMngr& about = RImplementation.Resources->m_textures_description;
    // lod.ps, CBackend::apply_lmaterial. Grass is of leaves, textures.ltx has it as earth
    draw.material = is_lod ? 0.f : ((shape == PASS_GRASS ? 1.8f : GetMaterial(base)) + .5f) / 4.f;
    draw.detail_scale = draw.mode & DETAIL ? about.GetDetailScale(base) : 1.f;
    if (shape == PASS_TREE && strncmp(corners, "deffer_tree_s_", 14))
        draw.mode |= SWAYS;
    if (is_loose)
        draw.stride = is_lod ? sizeof(FLOD::_hw) : sizeof(FVF::LIT);
    if (shape == PASS_MODEL)
    {
        draw.stride = sizeof(SModelTriangles::SCorner);
        draw.place_offset = offsetof(SModelTriangles::SCorner, place);
    }
    const bool is_blood = is_mark && strstr(base.c_str(), "blood"); // it comes as the hole of a bullet does, but is wet
    const u32 with_holes = on_level ? PASS_HOLES :
        shape == PASS_MODEL         ? PASS_MODEL_HOLES :
        shape == PASS_TREE          ? PASS_TREE_HOLES :
                                      shape;
    look.pass = is_lod ? PASS_LOD :
        is_screen      ? PASS_SCREEN :
        is_blood       ? PASS_BLOOD :
        is_mark        ? PASS_MARK :
        is_level_mark  ? (is_over ? PASS_LEVEL_MARK_OVER : PASS_LEVEL_MARK) :
        is_ground      ? PASS_GROUND :
        has_holes      ? with_holes :
                         shape;
    if (!is_known)
        Replace(&pass, is_mark || is_level_mark ? "a mark" :
                is_ground                       ? "the ground" :
                shape == PASS_MODEL             ? "a model" :
                shape == PASS_TREE              ? "a tree" :
                shape == PASS_GRASS             ? "grass" :
                                                  "a wall");
    return true;
}

// The game draws such a surface once more into its light: accum_emissive.ps and accum_emissivel.ps.
float CDeferred::GetShine(const dxRender_Visual* visual, const ShaderElement* element)
{
    if (!element->flags.bEmissive)
        return 0.f;
    const ShaderElement* special = visual->shader->E[4]._get();
    const bool is_weak = special && !special->passes.empty() && special->passes[0]->ps &&
        !strcmp(special->passes[0]->ps->cName.c_str(), "accum_emissivel");
    return is_weak ? 1.f : 16.f;
}

void CDeferred::LoadMesh(const dxRender_Visual* visual)
{
    SLevelTriangles triangles;
    const CWind::STree* tree = RImplementation.Wind.FindTree(visual);
    if ((visual->Type != MT_NORMAL && visual->Type != MT_PROGRESSIVE && !tree) || !visual->shader ||
        !triangles.Find(visual) || triangles.vb >= m_vertices.size() || triangles.ib >= m_indices.size() ||
        !m_vertices[triangles.vb] || !m_indices[triangles.ib])
        return;

    // float3 P; D3DCOLOR N, T, B: only what lies as deferred.vs reads it
    const VertexElement* places[2] = { nullptr, nullptr };
    u32 found = 0;
    for (const VertexElement* e = triangles.format; e->Stream != 0xff; ++e)
    {
        found += (e->Usage == D3DDECLUSAGE_POSITION && e->Type == D3DDECLTYPE_FLOAT3 && e->Offset == 0) ||
            (e->Usage == D3DDECLUSAGE_NORMAL && e->Type == D3DDECLTYPE_D3DCOLOR && e->Offset == 12) ||
            (e->Usage == D3DDECLUSAGE_TANGENT && e->Type == D3DDECLTYPE_D3DCOLOR && e->Offset == 16) ||
            (e->Usage == D3DDECLUSAGE_BINORMAL && e->Type == D3DDECLTYPE_D3DCOLOR && e->Offset == 20);
        if (e->Usage == D3DDECLUSAGE_TEXCOORD && e->UsageIndex < 2 &&
            e->Type == (tree ? D3DDECLTYPE_SHORT4 : D3DDECLTYPE_SHORT2))
            places[e->UsageIndex] = e;
    }
    SMesh mesh;
    if (found != 4 || !places[0])
        return;
    for (u32 i = 0; i < 2; ++i)
    {
        // two garages of Pripyat have the shader of a tree, but the corners of a wall: it is what its corners are
        const ShaderElement* element = visual->shader->E[i ? SE_R2_NORMAL_LQ : SE_R2_NORMAL_HQ]._get();
        if (!FindLook(GetPass(element), tree ? PASS_TREE : PASS_SOLID, mesh.looks[i]))
            return;
        SDraw& draw = mesh.looks[i].draw;
        const u32 pass = mesh.looks[i].pass;
        const bool is_mark = pass == PASS_LEVEL_MARK || pass == PASS_LEVEL_MARK_OVER;
        if (is_mark != !!element->flags.bWmark)
            return;
        if (!places[1])
            draw.mode &= ~LIGHT_MAP;
        draw.first = triangles.first_vertex * triangles.stride;
        draw.stride = triangles.stride;
        draw.place_offset = places[0]->Offset;
        draw.light_offset = draw.mode & LIGHT_MAP ? places[1]->Offset : 0;
    }
    mesh.vb = triangles.vb;
    mesh.ib = triangles.ib;
    mesh.first = triangles.first;
    mesh.count = triangles.count;
    mesh.details = triangles.details;
    mesh.tree = tree;
    mesh.shine = GetShine(visual, visual->shader->E[SE_R2_NORMAL_HQ]._get());
    m_meshes[visual] = mesh;
}

void CDeferred::LoadGrass()
{
    const CDetailManager& details = *RImplementation.Details;
    xr_vector<SBlade> blades;
    xr_vector<u16> indices;
    m_grass.resize(details.objects.size());
    HW12.BeginPass();
    for (u32 i = 0; i < m_grass.size(); ++i)
    {
        const CDetail& kind = *details.objects[i];
        SGrass& grass = m_grass[i];
        const SPass* pass = GetPass(kind.shader->E[SE_R2_NORMAL_HQ]._get());
        if (!FindLook(pass, PASS_GRASS, grass.look))
        {
            LeaveOut(pass);
            continue;
        }
        grass.look.draw.first = blades.size() * sizeof(SBlade);
        grass.look.draw.stride = sizeof(SBlade);
        grass.look.draw.place_offset = offsetof(SBlade, place);
        grass.first = indices.size();
        grass.count = kind.number_indices;
        for (u32 k = 0; k < kind.number_vertices; ++k)
        {
            SBlade blade;
            blade.P = kind.vertices[k].P;
            blade.place.set(kind.vertices[k].u, kind.vertices[k].v);
            blade.height = blade.P.y / (kind.bv_bb.vMax.y - kind.bv_bb.vMin.y);
            blades.push_back(blade);
        }
        indices.insert(indices.end(), kind.indices, kind.indices + kind.number_indices);
    }
    HW12.EndPass();
    if (blades.empty())
        m_grass.clear();
    else
    {
        AddVertices(&blades.front(), blades.size() * sizeof(SBlade));
        AddIndices(&indices.front(), indices.size() * sizeof(u16));
    }
}

void CDeferred::Load()
{
    CTimer timer;
    timer.Start();
    for (const VertexStagingBuffer& buffer : RImplementation.nVB)
        AddVertices(CHostBuffer::GetData(buffer.GetBufferHandle()), CHostBuffer::GetSize(buffer.GetBufferHandle()));
    for (const IndexStagingBuffer& buffer : RImplementation.nIB)
        AddIndices(CHostBuffer::GetData(buffer.GetBufferHandle()), CHostBuffer::GetSize(buffer.GetBufferHandle()));
    LoadGrass();
    HW12.BeginPass();
    for (const dxRender_Visual* visual : RImplementation.Visuals)
        LoadMesh(visual);
    HW12.EndPass();
    HW12.WaitIdle();
    m_loading = 0;

    u64 size = 0;
    for (u32 i = 0; i < m_pictures.size(); ++i)
    {
        const D3D12_RESOURCE_DESC desc = m_pictures[i]->GetDesc();
        size += HW12.pDevice->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    }
    u32 deep = 0;
    for (xr_map<const dxRender_Visual*, SMesh>::const_iterator i = m_meshes.begin(); i != m_meshes.end(); ++i)
        deep += i->second.looks[0].draw.mode & RELIEF ? 1 : 0;
    Msg("* DX12: %zu meshes of the level out of %zu, %u with a relief, %zu kinds of grass, %zu textures, %u MB, in %u "
        "ms",
        m_meshes.size(), RImplementation.Visuals.size(), deep, m_grass.size(), m_pictures.size(), u32(size >> 20),
        u32(timer.GetElapsed_ms()));
}

void CDeferred::Unload()
{
    if (m_root)
        HW12.WaitIdle();
    m_batches.clear();
    m_meshes.clear();
    m_grass.clear();
    m_models.clear();
    m_looks.clear();
    m_grass_parts.clear();
    m_tufts.clear();
    m_quads.clear();
    m_quad_corners.clear();
    m_level_marks.clear();
    m_marks.clear();
    m_mark_corners.clear();
    m_bodies.clear();
    m_now = SFrame();
    m_before = SFrame();
    m_textures.clear();
    m_pictures.clear();
    m_heights.clear();
    m_vertices.clear();
    m_indices.clear();
}

//////////////////////////////////////////////////////////////////////////
// The frame

extern float r_ssaGLOD_start, r_ssaGLOD_end;

bool CDeferred::IsNew(const SPass* pass)
{
    if (!pass || !pass->vs || !pass->ps || std::find(m_told.begin(), m_told.end(), pass->ps->cName) != m_told.end())
        return false;
    m_told.push_back(pass->ps->cName);
    return true;
}

void CDeferred::LeaveOut(const SPass* pass)
{
    if (!IsNew(pass))
        return;
    const D3D11_RENDER_TARGET_BLEND_DESC blend = CInterface::GetBlend(*pass);
    Msg("! DX12: nobody knows how to draw with %s and %s, blending %d and %d: it is left out", pass->vs->cName.c_str(),
        pass->ps->cName.c_str(), blend.SrcBlend, blend.DestBlend);
}

void CDeferred::Replace(const SPass* pass, pcstr kind)
{
    if (IsNew(pass))
        Msg("* DX12: nobody knows %s and %s: what has them is drawn as %s", pass->vs->cName.c_str(),
            pass->ps->cName.c_str(), kind);
}

bool CDeferred::AddMesh(const dxRender_Visual* visual, float area, bool is_near)
{
    const xr_map<const dxRender_Visual*, SMesh>::const_iterator found = m_meshes.find(visual);
    if (found == m_meshes.end())
        return false;
    const SMesh& mesh = found->second;
    SBatch batch = { &mesh.looks[is_near ? 0 : 1], m_vertices[mesh.vb].Get(), m_indices[mesh.ib].Get(), area,
        visual->vis.sphere.R, mesh.first, mesh.count, mesh.tree, 0, false, mesh.shine };
    SetDetail(mesh.details, batch);
    const bool is_mark = batch.look->pass == PASS_LEVEL_MARK || batch.look->pass == PASS_LEVEL_MARK_OVER;
    (is_mark ? m_level_marks : m_batches).push_back(batch);
    return true;
}

void CDeferred::SetDetail(const FSlideWindowItem* details, SBatch& batch)
{
    if (!details)
        return;
    const float fine = _sqrt(clampr((batch.area - r_ssaGLOD_end) / (r_ssaGLOD_start - r_ssaGLOD_end), 0.f, 1.f));
    const FSlideWindow& window = details->sw[iFloor((1.f - fine) * float(details->count - 1) + 0.5f)];
    batch.first += window.offset - details->sw[0].offset;
    batch.count = window.num_tris * 3;
}

//////////////////////////////////////////////////////////////////////////
// The models

const CDeferred::SLook& CDeferred::GetLook(const SPass* pass, u32 shape)
{
    SKnownLook& known = m_looks[pass];
    if (!known.held)
    {
        known.held = const_cast<SPass*>(pass);
        HW12.BeginPass();
        FindLook(pass, shape, known.look);
        HW12.EndPass();
    }
    return known.look;
}

bool CDeferred::LoadModel(const SModelTriangles& triangles, SModel& model)
{
    xr_vector<SModelTriangles::SCorner> corners;
    triangles.GetCorners(corners);
    return HW12.CreateCopy(&corners.front(), corners.size() * sizeof(corners[0]), HW12.GetTemporary(),
        model.vertices) &&
        CreateIndices(triangles.indices, triangles.index_count * sizeof(u16), model.indices);
}

bool CDeferred::AddModel(IRenderable* root, const dxRender_Visual* visual, const Fmatrix& transform, float area,
    const ShaderElement* element)
{
    const SPass* pass = GetPass(element);
    SModelTriangles triangles;
    if (!pass || !triangles.Find(visual))
        return false;
    const SLook& look = GetLook(pass, PASS_MODEL);
    if (look.pass == PASSES)
        return false;
    xr_map<u32, SModel>::iterator known = m_models.find(triangles.key);
    if (known == m_models.end())
    {
        known = m_models.insert(std::make_pair(triangles.key, SModel())).first;
        HW12.BeginPass();
        if (!LoadModel(triangles, known->second))
            known->second.indices.Reset();
        HW12.EndPass();
    }
    const SModel& model = known->second;
    if (!model.indices)
        return true;

    const bool in_hands = root && root->renderable_HUD();
    SBatch batch = { &look, model.vertices.Get(), model.indices.Get(), area, 0.f, triangles.first, triangles.count,
        nullptr, u32(m_bodies.size()), in_hands, GetShine(visual, element) };
    SetDetail(triangles.details, batch);
    m_batches.push_back(batch);

    // CBackend::apply_lmaterial
    CBackend& cmd_list = RImplementation.get_imm_command_list();
    RImplementation.apply_object(cmd_list, root);
    const float* sky = cmd_list.o_hemi_cube;
    SBody body;
    body.sky.set(sky[CROS_impl::CUBE_FACE_POS_X], sky[CROS_impl::CUBE_FACE_POS_Y], sky[CROS_impl::CUBE_FACE_POS_Z]);
    body.sky_back.set(sky[CROS_impl::CUBE_FACE_NEG_X], sky[CROS_impl::CUBE_FACE_NEG_Y],
        sky[CROS_impl::CUBE_FACE_NEG_Z]);
    body.first_bone = m_now.bones.size();
    body.first_bone_before = body.first_bone;
    triangles.GetBones(transform, m_now.bones);
    const xr_map<const dxRender_Visual*, u32>::const_iterator seen = m_before.places.find(visual);
    const u32 count = m_now.bones.size() - body.first_bone;
    if (seen != m_before.places.end() && seen->second + count <= m_before.bones.size())
    {
        body.first_bone_before = m_now.bones.size();
        m_now.bones.insert(m_now.bones.end(), m_before.bones.begin() + seen->second,
            m_before.bones.begin() + seen->second + count);
    }
    m_now.places[visual] = body.first_bone;
    m_bodies.push_back(body);
    return true;
}

//////////////////////////////////////////////////////////////////////////
// What is built anew in every frame

void CDeferred::AddGrass(u32 kind, const Fvector4& wave, const Fvector2& wind, const xr_vector<STuft>& tufts)
{
    if (tufts.empty() || kind >= m_grass.size() || m_grass[kind].look.pass == PASSES)
        return;
    m_grass_parts.push_back({ kind, wave, wind, u32(m_tufts.size()), u32(tufts.size()) });
    m_tufts.insert(m_tufts.end(), tufts.begin(), tufts.end());
}

void CDeferred::Add(const SHostDraw& draw)
{
    const SLook& look = GetLook(draw.pass, PASSES);
    switch (look.pass)
    {
    case PASS_LOD:
    {
        // two triangles of RImplementation.QuadIB for four corners
        const u32 count = draw.count / 6;
        VERIFY(draw.indices && draw.stride == look.draw.stride);
        if (m_quads.empty() || m_quads.back().look != &look)
            m_quads.push_back({ &look, u32(m_quad_corners.size()), 0 });
        m_quads.back().count += count;
        m_quad_corners.insert(m_quad_corners.end(), draw.corners, draw.corners + count * 4 * draw.stride);
        break;
    }
    case PASS_MARK: // triangles with their age in the colour; those on a body are seen from both sides
    case PASS_BLOOD:
    case PASS_SCREEN:
    {
        const bool on_body = look.pass != PASS_SCREEN && draw.is_two_sided;
        const u32 pass = !on_body ? look.pass : look.pass == PASS_MARK ? PASS_BODY_MARK : PASS_BODY_BLOOD;
        xr_vector<FVF::LIT> corners;
        draw.GetCorners(corners);
        m_marks.push_back({ &look, pass, u32(m_mark_corners.size() * sizeof(FVF::LIT)), draw.count });
        for (FVF::LIT& corner : corners)
        {
            draw.world->transform_tiny(corner.p);
            m_mark_corners.push_back(corner);
        }
        break;
    }
    default: LeaveOut(draw.pass);
    }
}

bool CDeferred::HasMotion() const
{
    return m_motion_frame == Device.dwFrame;
}

//////////////////////////////////////////////////////////////////////////
// The picture

// The hands have a projection of their own and lie before all the rest, as with CRender::rmNear of R4.
void CDeferred::SetView(ID3D12Resource* params, u32 view)
{
    const D3D12_VIEWPORT area = { 0.f, 0.f, float(HW.m_SceneWidth), float(HW.m_SceneHeight), 0.f,
        view == VIEW_HANDS ? HANDS_DEPTH : 1.f };
    m_list.pList->RSSetViewports(1, &area);
    m_list.pList->SetGraphicsRootConstantBufferView(1, params->GetGPUVirtualAddress() + view * sizeof(SParams));
}

void CDeferred::SetTargets(u32 first, u32 count)
{
    const D3D12_CPU_DESCRIPTOR_HANDLE targets = GetTargetView(first),
                                      nearest = m_depth_view->GetCPUDescriptorHandleForHeapStart();
    m_list.pList->OMSetRenderTargets(count, &targets, TRUE, &nearest);
}

const Task& CDeferred::BeginRender()
{
    PIX_EVENT(DEFERRED_DX12);
    // the task loads nothing, so the films that are seen go on before it; the rays see them move as well
    const auto has_film = [](const SBatch& batch) { return batch.look->film != nullptr; };
    if (std::any_of(m_batches.begin(), m_batches.end(), has_film))
    {
        HW12.BeginPass();
        for (const SBatch& batch : m_batches)
            if (has_film(batch))
                batch.look->film->Update();
        HW12.EndPass();
    }

    SParams params[VIEWS]; // SetView
    params[0].view_project = RImplementation.Post.GetJittered(Device.mFullTransform);
    params[0].view = Device.mView;
    params[0].mip_bias = RImplementation.Post.GetMipBias();
    params[0].height = ps_r2_df_parallax_h;
    params[0].relief = ps_r5_relief;
    params[0].moment = RImplementation.Post.IsSmoothEnabled() ? float(Device.dwFrame % 64) : -1.f;
    // as FTreeVisual_setup::calculate
    const CEnvDescriptor& weather = g_pGamePersistent->Environment().CurrentEnv;
    const float turn = PI_MUL_2 * Device.fTimeGlobal / weather.m_fTreeRotation;
    params[0].wind.set(_sin(turn), _cos(turn)).mul(weather.m_fTreeAmplitude);
    params[0].wave.set(weather.m_fTreeWave.x, weather.m_fTreeWave.y, weather.m_fTreeWave.z,
        Device.fTimeGlobal * weather.m_fTreeSpeed);
    params[0].wave.div(PI_MUL_2);
    params[0].jitter = RImplementation.Post.GetJitter();
    params[0].size.set(float(HW.m_SceneWidth), float(HW.m_SceneHeight));
    params[0].to_depth.set(Device.mProject._33, Device.mProject._43);
    params[0].before = m_before.view_project[0];
    params[0].eye_before = m_before.eye;
    m_now.view_project[0] = Device.mFullTransform;
    const Fmatrix hud_project = CRender::get_hud_project();
    m_now.view_project[1].mul(hud_project, Device.mView);
    m_now.eye = Device.vCameraPosition;
    params[0].eye = Device.vCameraPosition;
    params[0].ahead = Device.vCameraDirection;
    params[VIEW_HANDS] = params[0];
    params[VIEW_HANDS].view_project = RImplementation.Post.GetJittered(m_now.view_project[1]);
    params[VIEW_HANDS].before = m_before.view_project[1];
    params[VIEW_HANDS].to_depth.set(hud_project._33, hud_project._43).mul(HANDS_DEPTH);
    // a mark lies in its surface, so it is taken a little nearer: CWallmarksEngine::Render
    Fmatrix project = Device.mProject, view, both;
    project._43 -= ps_r__WallmarkSHIFT;
    view.build_camera_dir(Fvector().mad(Device.vCameraPosition, Device.vCameraDirection, ps_r__WallmarkSHIFT_V),
        Device.vCameraDirection, Device.vCameraTop);
    both.mul(project, view);
    params[VIEW_MARKS] = params[0];
    params[VIEW_MARKS].view_project = RImplementation.Post.GetJittered(both);

    HW12.BeginPass(m_list, CHW12::TIME_DEFERRED);
    const bool filled = HW12.FillUpload(params, sizeof(params), m_list.temporary, m_params[HW12.GetFrame()]);
    return TaskScheduler->AddTask([this, filled]
    {
        if (filled)
            Draw();
    });
}

void CDeferred::Draw()
{
    ID3D12Resource* constants = m_params[HW12.GetFrame()].Get();
    ComPtr<ID3D12Resource>& bones = m_bones_upload[HW12.GetFrame()];
    if (!m_now.bones.empty() &&
        !HW12.FillUpload(&m_now.bones.front(), m_now.bones.size() * sizeof(m_now.bones[0]), m_list.temporary, bones))
        return;

    const D3D12_RESOURCE_STATES target = D3D12_RESOURCE_STATE_RENDER_TARGET;
    ID3D12Resource* targets[4] = { m_position.Get(), m_color.Get(), m_depth.Get(), m_motion.Get() };
    D3D12_RESOURCE_BARRIER before[4], after[4];
    for (u32 i = 0; i < 4; ++i)
    {
        const D3D12_RESOURCE_STATES idle =
            i < 3 ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        before[i] = CHW12::GetTransition(targets[i], idle, target);
        after[i] = CHW12::GetTransition(targets[i], target, idle);
    }
    const D3D12_RECT all = { 0, 0, LONG(HW.m_SceneWidth), LONG(HW.m_SceneHeight) };
    ID3D12DescriptorHeap* heap = m_descriptors.Get();
    m_list.pList->ResourceBarrier(4, before);
    SetTargets(TARGET_POSITION, 4);
    m_list.pList->RSSetScissorRects(1, &all);
    m_list.pList->ClearDepthStencilView(m_depth_view->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH, 1.f,
        0, 0, nullptr);
    for (u32 i = 0; i < 4; ++i)
        m_list.pList->ClearRenderTargetView(GetTargetView(i), i == TARGET_DEPTH ? FAR_AWAY : NONE, 0, nullptr);
    m_list.pList->SetDescriptorHeaps(1, &heap);
    m_list.pList->SetGraphicsRootSignature(m_root.Get());
    m_list.pList->SetGraphicsRootDescriptorTable(3, m_descriptors->GetGPUDescriptorHandleForHeapStart());
    if (!m_now.bones.empty())
        m_list.pList->SetGraphicsRootShaderResourceView(5, bones->GetGPUVirtualAddress());
    m_list.pList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // What is large hides the rest; what has holes hides little and comes last. In the level a window may lie right in
    // its wall, and the last of them stays: this must not depend on the place of the eye, or it would flicker with
    // every step.
    std::sort(m_batches.begin(), m_batches.end(),
        [](const SBatch& a, const SBatch& b)
        {
            return a.in_hands != b.in_hands  ? a.in_hands :
                a.look->pass != b.look->pass ? a.look->pass < b.look->pass :
                a.radius != b.radius         ? a.radius > b.radius :
                a.radius > 0.f               ? std::make_pair(a.indices, a.first) < std::make_pair(b.indices, b.first) :
                                               a.area > b.area;
        });
    u32 pass = PASSES;
    ID3D12Resource *vertices = nullptr, *indices = nullptr;
    for (u32 i = 0; i < m_batches.size(); ++i)
    {
        const SBatch& batch = m_batches[i];
        if (!i || batch.in_hands != m_batches[i - 1].in_hands)
            SetView(constants, batch.in_hands ? VIEW_HANDS : VIEW_WORLD);
        if (pass != batch.look->pass)
            m_list.pList->SetPipelineState(m_passes[pass = batch.look->pass].Get());
        if (vertices != batch.vertices)
            m_list.pList->SetGraphicsRootShaderResourceView(2, (vertices = batch.vertices)->GetGPUVirtualAddress());
        if (indices != batch.indices)
        {
            indices = batch.indices;
            const D3D12_INDEX_BUFFER_VIEW view = { indices->GetGPUVirtualAddress(), UINT(indices->GetDesc().Width),
                DXGI_FORMAT_R16_UINT };
            m_list.pList->IASetIndexBuffer(&view);
        }
        m_list.pList->SetGraphicsRoot32BitConstants(0, sizeof(SDraw) / 4, &batch.look->draw, 0);
        if (pass == PASS_MODEL || pass == PASS_MODEL_HOLES)
            m_list.pList->SetGraphicsRoot32BitConstants(4, sizeof(SBody) / 4, &m_bodies[batch.body], 0);
        if (const CWind::STree* tree = batch.tree)
        {
            const Fmatrix& m = tree->place;
            STree constants;
            constants.to_world[0].set(m._11, m._21, m._31, m._41);
            constants.to_world[1].set(m._12, m._22, m._32, m._42);
            constants.to_world[2].set(m._13, m._23, m._33, m._43);
            constants.hemi.set(tree->hemi).mul(ps_r__Tree_SBC * 1.3333f); // as FTreeVisual::Render
            constants.lean = RImplementation.Wind.GetLean(*tree);
            constants.ground = tree->ground;
            m_list.pList->SetGraphicsRoot32BitConstants(4, sizeof(constants) / 4, &constants, 0);
        }
        m_list.pList->DrawIndexedInstanced(batch.count, 1, batch.first, 0, 0);
    }
    SetView(constants, VIEW_WORLD);
    DrawGrass();
    DrawQuads();
    DrawMarks(constants);
    DrawShine(constants);
    m_list.pList->ResourceBarrier(4, after);
    m_motion_frame = Device.dwFrame;
}

// The list and the bindings of Draw are open.
void CDeferred::DrawGrass()
{
    ComPtr<ID3D12Resource>& upload = m_tufts_upload[HW12.GetFrame()];
    if (m_grass_parts.empty() ||
        !HW12.FillUpload(&m_tufts.front(), m_tufts.size() * sizeof(m_tufts[0]), m_list.temporary, upload))
        return;
    ID3D12Resource* indices = m_indices.back().Get();
    const D3D12_INDEX_BUFFER_VIEW view = { indices->GetGPUVirtualAddress(), UINT(indices->GetDesc().Width),
        DXGI_FORMAT_R16_UINT };
    m_list.pList->SetPipelineState(m_passes[PASS_GRASS].Get());
    m_list.pList->IASetIndexBuffer(&view);
    m_list.pList->SetGraphicsRootShaderResourceView(2, m_vertices.back()->GetGPUVirtualAddress());
    m_list.pList->SetGraphicsRootShaderResourceView(5, upload->GetGPUVirtualAddress());
    for (const SGrassPart& part : m_grass_parts)
    {
        const SGrass& grass = m_grass[part.kind];
        SDraw draw = grass.look.draw;
        draw.mode = part.wind.x || part.wind.y ? SWAYS : 0;
        const STufts tufts = { part.wave, part.wind, part.first, 0 };
        m_list.pList->SetGraphicsRoot32BitConstants(0, sizeof(draw) / 4, &draw, 0);
        m_list.pList->SetGraphicsRoot32BitConstants(4, sizeof(tufts) / 4, &tufts, 0);
        m_list.pList->DrawIndexedInstanced(grass.count, part.count, grass.first, 0, 0);
    }
}

// The list and the bindings of Draw are open.
void CDeferred::DrawQuads()
{
    ComPtr<ID3D12Resource>& upload = m_quads_upload[HW12.GetFrame()];
    if (m_quads.empty() || !HW12.FillUpload(&m_quad_corners.front(), m_quad_corners.size(), m_list.temporary, upload))
        return;
    m_list.pList->SetGraphicsRootShaderResourceView(2, upload->GetGPUVirtualAddress());
    for (u32 i = 0; i < m_quads.size(); ++i)
    {
        const SQuads& quads = m_quads[i];
        SDraw draw = quads.look->draw;
        draw.first = quads.first;
        m_list.pList->SetPipelineState(m_passes[quads.look->pass].Get());
        m_list.pList->SetGraphicsRoot32BitConstants(0, sizeof(draw) / 4, &draw, 0);
        m_list.pList->DrawInstanced(6, quads.count, 0, 0);
    }
}

// The list and the bindings of Draw are open. Only the colour changes, and with blood the gloss.
void CDeferred::DrawMarks(ID3D12Resource* params)
{
    ComPtr<ID3D12Resource>& upload = m_marks_upload[HW12.GetFrame()];
    if (!m_mark_corners.empty() &&
        !HW12.FillUpload(&m_mark_corners.front(), m_mark_corners.size() * sizeof(FVF::LIT), m_list.temporary, upload))
        m_marks.clear();
    if (m_marks.empty() && m_level_marks.empty())
        return;
    SetTargets(TARGET_COLOR, 1);
    SetView(params, VIEW_MARKS);
    for (u32 i = 0; i < m_level_marks.size(); ++i)
    {
        const SBatch& batch = m_level_marks[i];
        const D3D12_INDEX_BUFFER_VIEW view = { batch.indices->GetGPUVirtualAddress(),
            UINT(batch.indices->GetDesc().Width), DXGI_FORMAT_R16_UINT };
        m_list.pList->SetPipelineState(m_passes[batch.look->pass].Get());
        m_list.pList->SetGraphicsRootShaderResourceView(2, batch.vertices->GetGPUVirtualAddress());
        m_list.pList->IASetIndexBuffer(&view);
        m_list.pList->SetGraphicsRoot32BitConstants(0, sizeof(SDraw) / 4, &batch.look->draw, 0);
        m_list.pList->DrawIndexedInstanced(batch.count, 1, batch.first, 0, 0);
    }
    if (m_marks.empty())
        return;
    m_list.pList->SetGraphicsRootShaderResourceView(2, upload->GetGPUVirtualAddress());
    for (u32 i = 0; i < m_marks.size(); ++i)
    {
        const SMarks& marks = m_marks[i];
        if (i ? marks.pass != m_marks[i - 1].pass : marks.pass == PASS_SCREEN)
            SetView(params, marks.pass == PASS_SCREEN ? VIEW_HANDS : VIEW_MARKS);
        SDraw draw = marks.look->draw;
        draw.first = marks.first;
        m_list.pList->SetPipelineState(m_passes[marks.pass].Get());
        m_list.pList->SetGraphicsRoot32BitConstants(0, sizeof(draw) / 4, &draw, 0);
        m_list.pList->DrawInstanced(marks.count, 1, 0, 0);
    }
}

// What shines is drawn once more, only how much.
void CDeferred::DrawShine(ID3D12Resource* params)
{
    ID3D12Resource* shine = m_shine.Get();
    const D3D12_RESOURCE_BARRIER before =
        CHW12::GetTransition(shine, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_RESOURCE_BARRIER after =
        CHW12::GetTransition(shine, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
    m_list.pList->ResourceBarrier(1, &before);
    SetTargets(TARGET_SHINE, 1);
    m_list.pList->ClearRenderTargetView(GetTargetView(TARGET_SHINE), NONE, 0, nullptr);
    if (!m_now.bones.empty())
        m_list.pList->SetGraphicsRootShaderResourceView(5, m_bones_upload[HW12.GetFrame()]->GetGPUVirtualAddress());
    for (u32 i = 0; i < m_batches.size(); ++i)
    {
        const SBatch& batch = m_batches[i];
        if (batch.shine <= 0.f)
            continue;
        const bool is_model = batch.look->pass == PASS_MODEL || batch.look->pass == PASS_MODEL_HOLES;
        const D3D12_INDEX_BUFFER_VIEW view = { batch.indices->GetGPUVirtualAddress(),
            UINT(batch.indices->GetDesc().Width), DXGI_FORMAT_R16_UINT };
        SDraw draw = batch.look->draw;
        draw.material = batch.shine;
        SetView(params, batch.in_hands ? VIEW_HANDS : VIEW_WORLD);
        m_list.pList->SetPipelineState(m_passes[is_model ? PASS_MODEL_SHINE : PASS_SHINE].Get());
        m_list.pList->SetGraphicsRootShaderResourceView(2, batch.vertices->GetGPUVirtualAddress());
        m_list.pList->IASetIndexBuffer(&view);
        m_list.pList->SetGraphicsRoot32BitConstants(0, sizeof(draw) / 4, &draw, 0);
        if (is_model)
            m_list.pList->SetGraphicsRoot32BitConstants(4, sizeof(SBody) / 4, &m_bodies[batch.body], 0);
        m_list.pList->DrawIndexedInstanced(batch.count, 1, batch.first, 0, 0);
    }
    m_list.pList->ResourceBarrier(1, &after);
}

void CDeferred::EndRender(const Task& drawing)
{
    TaskScheduler->Wait(drawing);
    HW12.EndPass(m_list);
    m_batches.clear();
    m_bodies.clear();
    m_grass_parts.clear();
    m_tufts.clear();
    m_quads.clear();
    m_quad_corners.clear();
    m_level_marks.clear();
    m_marks.clear();
    m_mark_corners.clear();
    std::swap(m_now, m_before);
    m_now.bones.clear();
    m_now.places.clear();
}
} // namespace xray::render::RENDER_NAMESPACE
