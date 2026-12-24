#include "stdafx.h"
#include "RayTracer.h"
#include "Layers/xrRenderDX12/Film.h"
#include "Layers/xrRenderDX12/TextureFile.h"
#include "LevelTriangles.h"
#include "ModelTriangles.h"
#include "Layers/xrRender/FTreeVisual.h"
#include "Layers/xrRender/ParticleEffect.h"
#include "Layers/xrRender/ParticleGroup.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"
#include "xrEngine/thunderbolt.h"
#include "xrEngine/xr_object.h"
#include "xrEngine/CustomHUD.h"
#include "xrCore/Threading/TaskManager.hpp"

namespace xray::render::RENDER_NAMESPACE
{
// params in rays.h
struct CRayTracer::SRays
{
    Fmatrix unproject;
    Fvector eye;
    float pixel_size;
    Fvector source;
    float source_size;
    Fvector axis;
    float cone;
    float range;
    u32 layer;
    u32 corner[2];
    u32 extent[2];
    u32 ray_count;
    u32 moment;
};

// bounce in bounce.h
struct CRayTracer::SBounce
{
    struct SLamp
    {
        Fvector position;
        float range;
        Fvector color;
        float cone;
        Fvector axis;
        float core;
        Fvector right;
        u32 pattern;
        Fvector arm;
        float unused;

        // Its shape and where it shines to, from its panes.
        void SetBody(const SGlow& glow)
        {
            const float much = glow.axis.magnitude(); // half a tube has two thirds, a ball nothing
            if (much > .05f)
                axis.div(glow.axis, much);
            arm = glow.arm;
            right.set(_max(glow.radius, ps_r5_light_size), _min(much * 2.f, 1.f), glow.is_model ? 1.f : .5f);
        }
    };
    struct SSmoke
    {
        SPuff puff;
        Fvector unused;
    };
    Fmatrix previous;
    Fvector eye_previous;
    u32 frame;
    Fvector to_sun;
    u32 lamp_count;
    Fvector sun_color;
    float sky_weight;
    Fvector sky_color;
    u32 is_fresh;
    Fvector ground;
    float lumscale;
    u32 sky[4];
    Fvector fog;
    float fog_near;
    Fvector ambient;
    float fog_far;
    Fvector sky_view;
    float wetness;
    u32 sky_large[2];
    float time;
    float rain;
    Fvector4 wind;
    float haze;
    float gloss_factor;
    u32 puff_count;
    float sky_turn;
    Fvector4 clouds_color;
    u32 clouds[2];
    float clouds_turn;
    float cloud_shade;
    Fvector2 clouds_way;
    float cloud_cover;
    u32 has_motion;
    Fvector horizon;
    float is_lightning;
    Fvector to_lightning;
    float unused2;
    Fvector2 flood_corner;
    Fvector2 unused3;
    SLamp lamps[MAX_LAMPS];
    SModelSurface models[MAX_MODELS];
    SSmoke puffs[MAX_PUFFS];
};

static D3D12_RAYTRACING_GEOMETRY_DESC GetTriangles(D3D12_GPU_VIRTUAL_ADDRESS vertices, u32 stride, u32 vertex_count,
    D3D12_GPU_VIRTUAL_ADDRESS indices, u32 index_count)
{
    D3D12_RAYTRACING_GEOMETRY_DESC mesh = {};
    mesh.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    mesh.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    mesh.Triangles.IndexFormat = DXGI_FORMAT_R16_UINT;
    mesh.Triangles.IndexCount = index_count;
    mesh.Triangles.IndexBuffer = indices;
    mesh.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    mesh.Triangles.VertexCount = vertex_count;
    mesh.Triangles.VertexBuffer.StartAddress = vertices;
    mesh.Triangles.VertexBuffer.StrideInBytes = stride;
    return mesh;
}

// Two signed shorts: get_shorts in rays.h.
static u32 PackShorts(float x, float y)
{
    return u32(u16(s16(iFloor(x)))) | u32(u16(s16(iFloor(y)))) << 16;
}

// Onto an octahedron and flat, two signed shorts: get_normal in rays.h unfolds it.
static u32 PackNormal(const Fvector& normal)
{
    const float sum = _abs(normal.x) + _abs(normal.y) + _abs(normal.z);
    if (sum < flt_min)
        return 0;
    float x = normal.x / sum, y = normal.y / sum;
    if (normal.z < 0.f)
    {
        const float folded = (1.f - _abs(y)) * (x < 0.f ? -1.f : 1.f);
        y = (1.f - _abs(x)) * (y < 0.f ? -1.f : 1.f);
        x = folded;
    }
    return PackShorts(x * 32767.f + 0.5f, y * 32767.f + 0.5f);
}

// To four bytes for a pixel, whatever it was.
static void SetPlace(D3D12_RAYTRACING_INSTANCE_DESC& instance, const Fmatrix& place)
{
    const Fvector* rows[4] = { &place.i, &place.j, &place.k, &place.c };
    for (u32 column = 0; column < 4; ++column)
    {
        instance.Transform[0][column] = rows[column]->x;
        instance.Transform[1][column] = rows[column]->y;
        instance.Transform[2][column] = rows[column]->z;
    }
}

static const u32 GRASS = 0x80;          // InstanceMask of the grass, as in rays.h: only some of the rays see it
static const u32 MODELS = 0x40;         // and of what moves: it keeps no rain off
static const u32 SHINING = 0x20;        // of what shines by itself and casts no shadow
static const u32 PLAYER = 0x10;         // of the player while he looks out of his own eyes
static const float FLOOD_STEP = 0.15f;  // metres, of the map of the water, as in bounce.h
static const float FACE_QUANT = 2048.f; // of the places on the texture of a model, as in rays.h
static const u32 NO_FACES = u32(-1);    // as in bounce.h
static const u32 NOT_BENT = u32(-1);

static D3D12_RAYTRACING_INSTANCE_DESC GetInstance(ID3D12Resource* structure, const Fmatrix& place)
{
    D3D12_RAYTRACING_INSTANCE_DESC instance = {};
    instance.InstanceMask = 0xff & ~(GRASS | SHINING | PLAYER);
    instance.AccelerationStructure = structure->GetGPUVirtualAddress();
    SetPlace(instance, place);
    return instance;
}

// Where a tree or a tuft of grass stands when the wind leans it: the higher a point is over the ground, the farther it
// goes, as in deffer_tree_flat.vs.
static Fmatrix GetLeaningPlace(Fmatrix place, const Fvector2& lean, float ground)
{
    Fvector* rows[4] = { &place.i, &place.j, &place.k, &place.c };
    for (u32 i = 0; i < 4; ++i)
    {
        const float height = i < 3 ? rows[i]->y : rows[i]->y - ground;
        rows[i]->x += lean.x * height;
        rows[i]->z += lean.y * height;
    }
    return place;
}

CRayTracer::CRayTracer()
{
    m_static_instances = 0;
    m_first_grass = 0;
    ZeroMemory(m_bent_ends, sizeof(m_bent_ends));
    m_bent_count = 0;
    m_face_count = 0;
    m_most_models = 0;
    m_object_count = {};
    m_collecting = 0;
    m_width = 0;
    m_height = 0;
    m_water_frame = u32(-1);
    m_bounce_frame = u32(-1);
    m_lamps_frame = u32(-1);
    m_air_frame = u32(-1);
    m_smoke_frame = u32(-1);
    m_has_smoke = false;
    m_sun_frame = u32(-1);
    m_lit_frame = u32(-1);
    m_flash_time = -1.f;
    m_wetness = 0.f;
    m_flood_corner.set(flt_max, flt_max);
    m_flood_made = m_flood_corner;
    m_history_frame = u32(-1);
    m_history_view.identity();
    m_history_eye.set(0.f, 0.f, 0.f);
}

void CRayTracer::Create()
{
    CHECK_OR_EXIT(CreatePasses() && CreateTargets(), "DirectX 12 could not prepare the rays, see the log.");
}

void CRayTracer::Destroy()
{
    Unload();
    *this = CRayTracer(); // nothing may outlive HW12, whatever is added to this class
}

void CRayTracer::Reset()
{
    HW12.WaitIdle();
    CHECK_OR_EXIT(CreateTargets(), "DirectX 12 could not prepare the rays for this resolution, see the log.");
}

bool CRayTracer::CreatePasses()
{
    D3D12_DESCRIPTOR_HEAP_DESC heap = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, DESCRIPTORS,
        D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
    CHECK_DX12(HW12.pDevice->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_descriptors)));
    const struct
    {
        pcstr name;
        pcstr variant;
    } passes[PASSES] = {
        { "sun_rays" },
        { "sun_rays", "MORE" },
        { "shadow_filter" },
        { "shadow_filter", "SUN" },
        { "lamp_rays" },
        { "lamp_gather" },
        { "lamp_filter" },
        { "bounce_rays" },
        { "bounce_gather" },
        { "bounce_filter" },
        { "bounce_filter", "BACK" },
        { "bounce_spread" },
        { "mirror_rays" },
        { "mirror_gather" },
        { "air_rays" },
        { "air_gather" },
        { "smoke_rays" },
        { "combine" },
        { "flood", "GROUND" },
        { "flood" },
        { "surfaces" },
    };
    for (u32 i = 0; i < PASSES; ++i)
        if (!HW12.CreatePass(passes[i].name, passes[i].variant, m_root, m_passes[i]))
            return false;
    if (!HW12.CreatePass("skinning", nullptr, m_skinning_root, m_skinning))
        return false;
    return true;
}

// Of the size of the scene. What it shares with CDeferred and CPostProcess has to be there already.
bool CRayTracer::CreateTargets()
{
    const u32 width = HW.m_SceneWidth, height = HW.m_SceneHeight;
    const DXGI_FORMAT full = DXGI_FORMAT_R16G16B16A16_FLOAT;
    const u32 smoke_width = 64 * 8, smoke_height = 36 * 4; // smoke.h
    const CDeferred& deferred = RImplementation.Deferred;
    m_depth = deferred.GetDepth();
    m_albedo = deferred.GetColor();
    m_position = deferred.GetPosition();
    m_light = deferred.GetShine();
    m_motion = deferred.GetMotion();
    if (!HW12.CreateShared(full, width, height, m_surface))
        return false;

    struct
    {
        ComPtr<ID3D12Resource>* texture;
        DXGI_FORMAT format;
        u32 part; // of the size of the frame
    } inner[26] = {
        {          &m_between[0],       DXGI_FORMAT_R16G16_FLOAT,   1 },
        {          &m_between[1],       DXGI_FORMAT_R16G16_FLOAT,   1 },
        {         &m_gathered[0], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
        {         &m_gathered[1], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
        {          &m_history[0], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
        {          &m_history[1], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
        { &m_history_distance[0],          DXGI_FORMAT_R32_FLOAT,   2 },
        { &m_history_distance[1],          DXGI_FORMAT_R32_FLOAT,   2 },
        {   &m_mirror_history[0], DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {   &m_mirror_history[1], DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {                &m_seen, DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {                 &m_air, DXGI_FORMAT_R16G16B16A16_FLOAT, AIR },
        {      &m_air_history[0], DXGI_FORMAT_R16G16B16A16_FLOAT, AIR },
        {      &m_air_history[1], DXGI_FORMAT_R16G16B16A16_FLOAT, AIR },
        {              &m_bounce, DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {            &m_lamp_sum, DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {     &m_lamp_history[0], DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {     &m_lamp_history[1], DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {          &m_lamp_share, DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {              &m_shadow,           DXGI_FORMAT_R8_UNORM,   1 },
        {              &m_mirror, DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {               &m_water, DXGI_FORMAT_R16G16B16A16_FLOAT,   1 },
        {             &m_ways[0], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
        {             &m_ways[1], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
        {     &m_ways_history[0], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
        {     &m_ways_history[1], DXGI_FORMAT_R16G16B16A16_FLOAT,   2 },
    };
    for (u32 i = 0; i < 26; ++i)
        if (!HW12.CreateTarget(inner[i].format, width / inner[i].part, height / inner[i].part, *inner[i].texture))
            return false;
    if (!HW12.CreateTarget(full, smoke_width, smoke_height, m_smoke) ||
        !HW12.CreateTarget(full, smoke_width, smoke_height, m_smoke_history[0]) ||
        !HW12.CreateTarget(full, smoke_width, smoke_height, m_smoke_history[1]) ||
        !HW12.CreateTarget(DXGI_FORMAT_R32_FLOAT, FLOOD_SIZE, FLOOD_SIZE, m_ground) ||
        !HW12.CreateTarget(DXGI_FORMAT_R32_FLOAT, FLOOD_SIZE, FLOOD_SIZE, m_flood))
        return false;
    m_flood_made.set(flt_max, flt_max);
    m_history_frame = u32(-1);
    m_width = width;
    m_height = height;
    CreateViews();
    return true;
}

// In the order of ROOT in rays.h.
void CRayTracer::CreateViews()
{
    D3D12_SHADER_RESOURCE_VIEW_DESC shine = {}; // one number for the three colours
    shine.Format = DXGI_FORMAT_R16_FLOAT;
    shine.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    shine.Shader4ComponentMapping =
        D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 0, 0, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_0);
    shine.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
    const u32 step = HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    ID3D12Resource* read[3] = { m_depth.Get(), m_between[0].Get(), m_between[1].Get() };
    ID3D12Resource* written[3] = { m_between[0].Get(), m_between[1].Get(), m_shadow.Get() };
    for (u32 i = 0; i < 3; ++i, descriptor.ptr += step)
        HW12.pDevice->CreateShaderResourceView(read[i], nullptr, descriptor);
    for (u32 i = 0; i < 3; ++i, descriptor.ptr += step)
        HW12.pDevice->CreateUnorderedAccessView(written[i], nullptr, nullptr, descriptor);

    // for the bounce twice: what one frame writes as its history is read by the next one
    for (u32 now = 0; now < 2; ++now)
    {
        ID3D12Resource* bounce_read[BOUNCE_READ] = { m_gathered[0].Get(), m_gathered[1].Get(), m_history[1 - now].Get(),
            m_history_distance[1 - now].Get(), m_surface.Get(), m_seen.Get(), m_mirror_history[1 - now].Get(),
            m_water.Get(), m_air.Get(), m_air_history[1 - now].Get(), m_bounce.Get(), m_mirror.Get(), m_albedo.Get(),
            m_position.Get(), m_light.Get(), RImplementation.Post.GetExposure(), m_lamp_sum.Get(), m_lamp_share.Get(),
            m_lamp_history[1 - now].Get(), m_lamp_history[now].Get(), RImplementation.Post.GetDistance(1 - now),
            m_shadow.Get(), m_smoke_history[1 - now].Get(), m_ways[0].Get(), m_ways[1].Get(),
            m_ways_history[1 - now].Get(), m_ground.Get(), m_flood.Get(), m_motion.Get() };
        ID3D12Resource* bounce_written[BOUNCE_WRITTEN] = { m_gathered[0].Get(), m_gathered[1].Get(),
            m_history[now].Get(), m_history_distance[now].Get(), m_bounce.Get(), m_seen.Get(),
            m_mirror_history[now].Get(), m_mirror.Get(), m_air.Get(), m_air_history[now].Get(),
            RImplementation.Post.GetImage(), m_surface.Get(), m_lamp_sum.Get(), m_lamp_share.Get(),
            m_lamp_history[now].Get(), m_smoke_history[now].Get(), m_smoke.Get(), m_ways[0].Get(), m_ways[1].Get(),
            m_ways_history[now].Get(), m_ground.Get(), m_flood.Get() };
        for (u32 i = 0; i < BOUNCE_READ; ++i, descriptor.ptr += step)
            HW12.pDevice->CreateShaderResourceView(bounce_read[i], bounce_read[i] == m_light.Get() ? &shine : nullptr,
                descriptor);
        for (u32 i = 0; i < BOUNCE_WRITTEN; ++i, descriptor.ptr += step)
            HW12.pDevice->CreateUnorderedAccessView(bounce_written[i], nullptr, nullptr, descriptor);
    }
}

//////////////////////////////////////////////////////////////////////////
// The scene

struct CRayTracer::SLoading
{
    xr_vector<u32> uvs;     // three for every triangle of a mesh with holes
    xr_vector<u32> normals; // one for every triangle
    xr_vector<shared_str> textures;
    resources temporary; // until the GPU is done with the building
    u32 triangles;
    u32 memory;
};

// Where the texture stands among the textures of the scene, u32(-1) if it cannot be read. Only its transparency is
// taken.
u32 CRayTracer::GetTexture(const shared_str& name, SLoading& loading)
{
    const xr_vector<shared_str>::iterator known = std::find(loading.textures.begin(), loading.textures.end(), name);
    if (known != loading.textures.end())
        return u32(known - loading.textures.begin());

    string_path path;
    if (loading.textures.size() == MAX_TEXTURES ||
        (!FS.exist(path, "$game_textures$", name.c_str(), ".dds") && !FS.exist(path, "$level$", name.c_str(), ".dds")))
        return u32(-1);
    DirectX::ScratchImage file, plain;
    IReader* reader = FS.r_open(path);
    const HRESULT loaded =
        DirectX::LoadFromDDSMemory((const u8*)reader->pointer(), reader->length(), DirectX::DDS_FLAGS_NONE, nullptr,
            file);
    FS.r_close(reader);
    if (FAILED(loaded))
        return u32(-1);

    // half a thousand pixels are enough for leaves
    size_t mip = 0;
    while (mip + 1 < file.GetMetadata().mipLevels && file.GetImage(mip, 0, 0)->width > 512)
        ++mip;
    if (FAILED(CTextureFile::Unpack(*file.GetImage(mip, 0, 0), plain)))
        return u32(-1);

    const DirectX::Image& pixels = *plain.GetImage(0, 0, 0);
    DirectX::ScratchImage alpha;
    if (FAILED(alpha.Initialize2D(DXGI_FORMAT_R8_UNORM, pixels.width, pixels.height, 1, 1)))
        return u32(-1);
    for (size_t y = 0; y < pixels.height; ++y)
        for (size_t x = 0; x < pixels.width; ++x)
            alpha.GetPixels()[y * alpha.GetImage(0, 0, 0)->rowPitch + x] =
                pixels.pixels[y * pixels.rowPitch + x * 4 + 3];

    ComPtr<ID3D12Resource> texture;
    if (!HW12.CreateTexture(alpha.GetImage(0, 0, 0), 1, 1, loading.temporary, texture))
        return u32(-1);

    const u32 index = loading.textures.size();
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
    descriptor.ptr += (FIRST_TEXTURE + index) *
        HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pDevice->CreateShaderResourceView(texture.Get(), nullptr, descriptor);
    loading.textures.push_back(name);
    m_textures.push_back(texture);
    loading.memory += u32(alpha.GetPixelsSize());
    return index;
}

// Where the texture the visual is painted with stands among the colours of the scene, 0 for one that is not known. Not
// more than 256 pixels wide: that is enough for what is seen in a mirror.
u32 CRayTracer::GetColor(const dxRender_Visual* visual, resources& temporary)
{
    const ShaderElement* element = visual->shader ? visual->shader->E[SE_R2_NORMAL_HQ]._get() : nullptr;
    if (!element || element->passes.empty())
        return 0;
    const shared_str name = CTextureFile::GetName(*element->passes[0], "s_base");
    return name.size() ? LoadColor(name, temporary) : 0;
}

u32 CRayTracer::LoadColor(const shared_str& name, resources& temporary)
{
    if (m_colors.empty())
    {
        u8 grey[4] = { 77, 71, 64, 255 };
        const DirectX::Image image = { 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, grey };
        m_colors.push_back(ComPtr<ID3D12Resource>());
        m_albedos.push_back(Fvector().set(grey[0] / 255.f, grey[1] / 255.f, grey[2] / 255.f));
        m_opacities.push_back(SOpacity());
        m_films.push_back(ref_texture());
        if (HW12.CreateTexture(&image, 1, 1, temporary, m_colors.back()))
        {
            D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
            descriptor.ptr +=
                FIRST_COLOR * HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            HW12.pDevice->CreateShaderResourceView(m_colors.back().Get(), nullptr, descriptor);
        }
    }

    const xr_map<shared_str, u32>::const_iterator known = m_color_indices.find(name);
    if (known != m_color_indices.end())
        return known->second;
    m_color_indices[name] = 0;

    // a film has only one picture, so a mirror shows what the wall shows
    const ref_texture film = CFilm::Find(name);
    CTextureFile file;
    if (m_colors.size() == MAX_COLORS || (!film && !file.Open(name, 256)))
        return 0;
    ComPtr<ID3D12Resource> texture;
    Fvector albedo = m_albedos.front();
    SOpacity opacity = SOpacity();
    if (film)
        texture = film->GetFilm()->Update();
    else if (HW12.CreateTexture(file.levels, file.count, 1, temporary, texture))
    {
        CTextureFile::GetColor(file.levels[file.count - 1], albedo);
        DirectX::ScratchImage smallest;
        size_t level = 0;
        while (level + 1 < file.count && file.levels[level].width > 64)
            ++level;
        if (DirectX::HasAlpha(file.levels[level].format) &&
            SUCCEEDED(CTextureFile::Unpack(file.levels[level], smallest)))
        {
            const DirectX::Image& pixels = *smallest.GetImage(0, 0, 0);
            opacity.width = u32(pixels.width);
            for (size_t y = 0; y < pixels.height; ++y)
                for (size_t x = 0; x < pixels.width; ++x)
                    opacity.pixels.push_back(pixels.pixels[y * pixels.rowPitch + x * 4 + 3]);
        }
    }
    if (!texture)
        return 0;

    const u32 index = m_colors.size();
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
    descriptor.ptr +=
        (FIRST_COLOR + index) * HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pDevice->CreateShaderResourceView(texture.Get(), nullptr, descriptor);
    m_colors.push_back(texture);
    m_albedos.push_back(albedo);
    m_opacities.push_back(opacity);
    m_films.push_back(film);
    m_color_indices[name] = index;
    return index;
}

const Fvector& CRayTracer::GetAlbedo(u32 color) const
{
    return m_films[color] ? m_films[color]->GetFilm()->GetColor() : m_albedos[color];
}

float CRayTracer::GetOpacity(u32 color, const Fvector2& from, const Fvector2& to) const
{
    const SOpacity& opacity = m_opacities[color];
    if (opacity.pixels.empty())
        return 1.f;
    const int width = opacity.width, height = opacity.pixels.size() / opacity.width;
    const int x0 = clampr(iFloor(_min(from.x, to.x) * width), 0, width - 1),
              x1 = clampr(iCeil(_max(from.x, to.x) * width), x0 + 1, width);
    const int y0 = clampr(iFloor(_min(from.y, to.y) * height), 0, height - 1),
              y1 = clampr(iCeil(_max(from.y, to.y) * height), y0 + 1, height);
    u32 sum = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            sum += opacity.pixels[y * width + x];
    return sum / (255.f * (x1 - x0) * (y1 - y0));
}

// The index of a sky among the skies of the shaders, 0 if it cannot be read.
u32 CRayTracer::GetSky(const shared_str& name)
{
    const xr_map<shared_str, u32>::const_iterator known = m_sky_indices.find(name);
    if (known != m_sky_indices.end())
        return known->second;
    m_sky_indices[name] = 0;

    string_path path;
    if (m_skies.size() == MAX_SKIES || !name.size() || !FS.exist(path, "$game_textures$", name.c_str(), ".dds"))
        return 0;
    DirectX::ScratchImage file;
    IReader* reader = FS.r_open(path);
    const HRESULT loaded =
        DirectX::LoadFromDDSMemory((const u8*)reader->pointer(), reader->length(), DirectX::DDS_FLAGS_NONE, nullptr,
            file);
    FS.r_close(reader);
    if (FAILED(loaded) || file.GetMetadata().arraySize != 6)
    {
        Msg("! rays: the sky %s cannot be read", name.c_str());
        return 0;
    }

    // as it is packed in the file, not more than 1024 pixels wide
    size_t level = 0;
    while (level + 1 < file.GetMetadata().mipLevels && file.GetImage(level, 0, 0)->width > 1024)
        ++level;
    DirectX::Image faces[6];
    for (u32 i = 0; i < 6; ++i)
        faces[i] = *file.GetImage(level, i, 0);
    ComPtr<ID3D12Resource> texture;
    if (!HW12.CreateTexture(faces, 6, 6, HW12.GetTemporary(), texture))
        return 0;

    const u32 index = m_skies.size();
    D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
    view.Format = faces[0].format;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.TextureCube.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
    descriptor.ptr +=
        (FIRST_SKY + index) * HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pDevice->CreateShaderResourceView(texture.Get(), &view, descriptor);
    // the box stands on the horizon with the lowest row of its four sides
    Fvector horizon = { 0.f, 0.f, 0.f };
    u32 count = 0;
    static const u32 sides[4] = { 0, 1, 4, 5 };
    for (u32 i = 0; i < 4; ++i)
    {
        DirectX::ScratchImage plain;
        if (faces[0].width > 128 || FAILED(CTextureFile::Unpack(faces[sides[i]], plain)))
            continue; // only the small ones give light
        const DirectX::Image& pixels = *plain.GetImage(0, 0, 0);
        for (size_t y = pixels.height * 3 / 4; y < pixels.height; ++y)
            for (size_t x = 0; x < pixels.width; ++x, ++count)
            {
                const u8* pixel = pixels.pixels + y * pixels.rowPitch + x * 4;
                horizon.add(Fvector().set(_sqr(pixel[0] / 255.f), _sqr(pixel[1] / 255.f), _sqr(pixel[2] / 255.f)));
            }
    }
    m_horizons.push_back(horizon.div(_max(float(count), 1.f)));
    m_skies.push_back(texture);
    m_sky_indices[name] = index;
    return index;
}

// The triangles the shadow map would draw for the visual, in full detail. False if it casts no shadow or the rays
// cannot take it.
bool CRayTracer::GetMesh(const dxRender_Visual* visual, SLoading& loading, D3D12_RAYTRACING_GEOMETRY_DESC& mesh,
    SSurface& surface)
{
    SLevelTriangles t;
    if (!visual->shader || !visual->shader->E[SE_R2_SHADOW] || visual->shader->E[SE_R2_SHADOW]->passes.empty() ||
        !t.Find(visual))
        return false;
    ID3D12Resource* vertices = RImplementation.Deferred.GetVertices(t.vb);
    ID3D12Resource* indices = RImplementation.Deferred.GetIndices(t.ib);
    if (!vertices || !indices)
        return false;

    const VertexElement* uv = nullptr;
    bool position = false;
    for (const VertexElement* e = t.format; e->Stream != 0xff; ++e)
    {
        position = position || (e->Usage == D3DDECLUSAGE_POSITION && e->Type == D3DDECLTYPE_FLOAT3 && !e->Offset);
        if (e->Usage == D3DDECLUSAGE_TEXCOORD && !e->UsageIndex &&
            (e->Type == D3DDECLTYPE_SHORT2 || e->Type == D3DDECLTYPE_SHORT4))
            uv = e;
    }
    if (!position)
        return false;

    ZeroMemory(&surface, sizeof(surface));
    mesh = GetTriangles(vertices->GetGPUVirtualAddress() + t.first_vertex * t.stride, t.stride, t.vertex_count,
        indices->GetGPUVirtualAddress() + t.first * sizeof(u16), t.count);

    // whether it has holes knows the shader of the shadow map
    const SPass& pass = *visual->shader->E[SE_R2_SHADOW]->passes[0];
    if (pass.ps && strstr(pass.ps->cName.c_str(), "aref"))
    {
        if (!uv || !pass.T || pass.T->empty())
            return false;
        surface.texture = GetTexture(pass.T->front().second->cName, loading);
        if (surface.texture == u32(-1))
            return false;
        mesh.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;
    }

    surface.color = uv ? GetColor(visual, loading.temporary) : 0;
    surface.albedo = GetAlbedo(surface.color);
    surface.first_uv = loading.uvs.size();
    surface.uv_scale = dynamic_cast<const FTreeVisual*>(visual) ? 1.f / float(FTreeVisual_quant) : 32.f / 32768.f;
    surface.first_normal = loading.normals.size();
    const u16* corners = t.indices;
    const u8* positions = t.corners;
    for (u32 i = 0; i < t.count; ++i)
        loading.uvs.push_back(uv ? *(const u32*)(positions + corners[i] * t.stride + uv->Offset) : 0);
    for (u32 i = 0; i + 2 < t.count; i += 3)
    {
        Fvector normal;
        normal.mknormal_non_normalized(*(const Fvector*)(positions + corners[i] * t.stride),
            *(const Fvector*)(positions + corners[i + 1] * t.stride),
            *(const Fvector*)(positions + corners[i + 2] * t.stride));
        loading.normals.push_back(PackNormal(normal));
    }
    loading.triangles += t.count / 3;
    return true;
}

bool CRayTracer::GetMesh(const CDetail& grass, SLoading& loading, D3D12_RAYTRACING_GEOMETRY_DESC& mesh,
    SSurface& surface)
{
    const ShaderElement* drawn = grass.shader ? grass.shader->E[SE_R2_NORMAL_HQ]._get() : nullptr;
    if (!drawn || drawn->passes.empty() || !drawn->passes[0]->T || drawn->passes[0]->T->empty() ||
        !grass.number_indices)
        return false;
    const shared_str& name = drawn->passes[0]->T->front().second->cName;
    ZeroMemory(&surface, sizeof(surface));
    surface.texture = GetTexture(name, loading);
    if (surface.texture == u32(-1))
        return false;

    ComPtr<ID3D12Resource> vertices, indices;
    if (!HW12.CreateCopy(grass.vertices, grass.number_vertices * sizeof(*grass.vertices), loading.temporary,
        vertices) ||
        !HW12.CreateCopy(grass.indices, grass.number_indices * sizeof(u16), loading.temporary, indices))
        return false;
    loading.temporary.push_back(vertices); // the structure has its own copy of the triangles
    loading.temporary.push_back(indices);
    mesh = GetTriangles(vertices->GetGPUVirtualAddress(), sizeof(*grass.vertices), grass.number_vertices,
        indices->GetGPUVirtualAddress(), grass.number_indices);
    mesh.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;

    const float quant = 16384.f;
    surface.color = LoadColor(name, loading.temporary);
    surface.albedo = GetAlbedo(surface.color);
    surface.first_uv = loading.uvs.size();
    surface.uv_scale = 1.f / quant;
    surface.first_normal = loading.normals.size();
    for (u32 i = 0; i < grass.number_indices; ++i)
    {
        const CDetail::fvfVertexIn& corner = grass.vertices[grass.indices[i]];
        loading.uvs.push_back(PackShorts(corner.u * quant, corner.v * quant));
    }
    for (u32 i = 0; i + 2 < grass.number_indices; i += 3)
    {
        Fvector normal;
        normal.mknormal_non_normalized(grass.vertices[grass.indices[i]].P, grass.vertices[grass.indices[i + 1]].P,
            grass.vertices[grass.indices[i + 2]].P);
        loading.normals.push_back(PackNormal(normal));
    }
    return true;
}

bool CRayTracer::BuildStructure(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs,
    resources& temporary, SStructure& structure)
{
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info = {};
    HW12.pDevice->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
    if (!HW12.ReserveBuffer(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
            temporary, structure.resource))
        return false;
    if (!HW12.ReserveBuffer(info.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON, temporary, structure.scratch))
        return false;

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build = {};
    build.DestAccelerationStructureData = structure.resource->GetGPUVirtualAddress();
    build.Inputs = inputs;
    build.ScratchAccelerationStructureData = structure.scratch->GetGPUVirtualAddress();
    HW12.pList->BuildRaytracingAccelerationStructure(&build, 0, nullptr);

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = structure.resource.Get();
    HW12.pList->ResourceBarrier(1, &barrier);
    return true;
}

// Meshes that never change their shape: built once, and well.
bool CRayTracer::BuildMeshes(const D3D12_RAYTRACING_GEOMETRY_DESC* meshes, u32 count, resources& temporary,
    ComPtr<ID3D12Resource>& structure)
{
    SStructure built;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = {};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.NumDescs = count;
    inputs.pGeometryDescs = meshes;
    if (!BuildStructure(inputs, temporary, built))
        return false;
    temporary.push_back(built.scratch);
    structure = built.resource;
    return true;
}

// The panes of the lamps that are a part of the level. A mesh may hold several: what does not touch is another lamp.
void CRayTracer::LoadGlows(const SLevelTriangles& triangles)
{
    xr_vector<vertRender> corners(triangles.vertex_count);
    for (u32 i = 0; i < corners.size(); ++i)
    {
        // all the formats of a level begin alike: the point, then the normal
        const u8* vertex = triangles.corners + i * triangles.stride;
        corners[i].P = *(const Fvector*)vertex;
        corners[i].N = GetNormal(*(const u32*)(vertex + sizeof(Fvector)));
    }
    xr_vector<u16> rest(triangles.indices, triangles.indices + triangles.count);
    while (!rest.empty())
    {
        xr_vector<u16> lamp(rest.end() - 3, rest.end());
        rest.erase(rest.end() - 3, rest.end());
        for (u32 i = 0; i < lamp.size(); ++i)
        {
            const Fvector place = corners[lamp[i]].P;
            for (u32 k = 0; k < rest.size();)
            {
                const xr_vector<u16>::iterator face = rest.begin() + k;
                if (place.similar(corners[face[0]].P) || place.similar(corners[face[1]].P) ||
                    place.similar(corners[face[2]].P))
                {
                    lamp.insert(lamp.end(), face, face + 3);
                    rest.erase(face, face + 3);
                }
                else
                    k += 3;
            }
        }
        SGlow glow = {};
        if (glow.SetBody(corners, &lamp.front(), lamp.size()) > 0.f)
            m_level_glows.push_back(glow);
    }
}

bool CRayTracer::BuildScene(SLoading& loading)
{
    // a tree is a mesh put into many places, everything else stands where it was modelled
    typedef std::pair<std::pair<u32, u32>, std::pair<const Shader*, u32>> tree_kind;
    xr_map<tree_kind, u32> kinds;
    xr_vector<D3D12_RAYTRACING_GEOMETRY_DESC> solid, holes, trees;
    xr_vector<SSurface> solid_surfaces, holes_surfaces, trees_surfaces;
    xr_vector<std::pair<u32, const CWind::STree*>> places;
    D3D12_RAYTRACING_GEOMETRY_DESC mesh;
    SSurface surface;
    for (u32 i = 0; i < RImplementation.Visuals.size(); ++i)
    {
        dxRender_Visual* visual = RImplementation.Visuals[i];
        SLevelTriangles triangles;
        if (!triangles.Find(visual))
            continue;
        // CForward gets what CDeferred has not taken, but it could not put a tree in its place
        const CWind::STree* tree = RImplementation.Wind.FindTree(visual);
        if (visual->shader && (CForward::IsLate(*visual) || (!tree && !RImplementation.Deferred.HasMesh(visual))))
            RImplementation.Forward.LoadMesh(visual, triangles);
        if (CForward::IsNothing(*visual))
            LoadGlows(triangles);
        if (tree)
        {
            const tree_kind kind(std::make_pair(triangles.vb, triangles.first_vertex),
                std::make_pair(visual->shader._get(), triangles.first));
            xr_map<tree_kind, u32>::iterator known = kinds.find(kind);
            if (known == kinds.end())
            {
                const bool taken = GetMesh(visual, loading, mesh, surface);
                known = kinds.insert(std::make_pair(kind, taken ? u32(trees.size()) : u32(-1))).first;
                if (taken)
                {
                    trees.push_back(mesh);
                    trees_surfaces.push_back(surface);
                }
            }
            if (known->second != u32(-1))
                places.push_back(std::make_pair(known->second, tree));
        }
        else if (GetMesh(visual, loading, mesh, surface))
        {
            const bool opaque = mesh.Flags == D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
            (opaque ? solid : holes).push_back(mesh);
            (opaque ? solid_surfaces : holes_surfaces).push_back(surface);
        }
    }
    if (solid.empty() && holes.empty() && trees.empty())
        return false;

    const u32 first_tree = (solid.empty() ? 0 : 1) + (holes.empty() ? 0 : 1);
    m_structures.resize(first_tree + trees.size());
    if (!solid.empty())
    {
        if (!BuildMeshes(&solid.front(), solid.size(), loading.temporary, m_structures.front()))
            return false;
        m_instances.push_back(GetInstance(m_structures.front().Get(), Fidentity));
    }
    if (!holes.empty())
    {
        if (!BuildMeshes(&holes.front(), holes.size(), loading.temporary, m_structures[first_tree - 1]))
            return false;
        m_instances.push_back(GetInstance(m_structures[first_tree - 1].Get(), Fidentity));
        m_instances.back().InstanceID = solid.size(); // where its surfaces start
    }
    for (u32 i = 0; i < trees.size(); ++i)
        if (!BuildMeshes(&trees[i], 1, loading.temporary, m_structures[first_tree + i]))
            return false;
    for (u32 i = 0; i < places.size(); ++i)
    {
        if (places[i].second->height > 0.f)
            m_swaying.push_back(std::make_pair(u32(m_instances.size()), places[i].second));
        m_instances.push_back(GetInstance(m_structures[first_tree + places[i].first].Get(), places[i].second->place));
        m_instances.back().InstanceID = solid.size() + holes.size() + places[i].first;
    }
    m_static_instances = m_instances.size();

    // a tuft of every kind of grass, AddGrass puts them where they grow
    const CDetailManager& details = *RImplementation.Details;
    xr_vector<SSurface> grass_surfaces(details.objects.size(), SSurface());
    m_grass.resize(details.objects.size());
    m_first_grass = solid.size() + holes.size() + trees.size();
    for (u32 i = 0; i < m_grass.size(); ++i)
        if (GetMesh(*details.objects[i], loading, mesh, grass_surfaces[i]) &&
            !BuildMeshes(&mesh, 1, loading.temporary, m_grass[i]))
            return false;

    // never empty, a view of nothing is not allowed
    xr_vector<SSurface>& surfaces = solid_surfaces;
    surfaces.insert(surfaces.end(), holes_surfaces.begin(), holes_surfaces.end());
    surfaces.insert(surfaces.end(), trees_surfaces.begin(), trees_surfaces.end());
    surfaces.insert(surfaces.end(), grass_surfaces.begin(), grass_surfaces.end());
    surfaces.push_back(SSurface());
    loading.uvs.push_back(0);
    loading.normals.push_back(0);
    if (!HW12.CreateCopy(&loading.uvs.front(), loading.uvs.size() * sizeof(u32), loading.temporary, m_uvs) ||
        !HW12.CreateCopy(&loading.normals.front(), loading.normals.size() * sizeof(u32), loading.temporary,
            m_normals) ||
        !HW12.CreateCopy(&surfaces.front(), surfaces.size() * sizeof(SSurface), loading.temporary, m_surfaces) ||
        !HW12.CreateBuffer(MAX_FACES * sizeof(SFace), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
            D3D12_RESOURCE_STATE_COMMON, m_faces))
        return false;
    for (u32 i = 0; i < m_structures.size(); ++i)
        loading.memory += u32(m_structures[i]->GetDesc().Width);
    loading.memory +=
        u32(m_uvs->GetDesc().Width + m_normals->GetDesc().Width + m_surfaces->GetDesc().Width +
            m_faces->GetDesc().Width);
    Msg("* rays: %zu solid meshes, %zu with holes, %zu trees of %zu kinds, %zu textures with holes, %zu colours, "
        "%zu lamps",
        solid.size(), holes.size(), places.size(), trees.size(), loading.textures.size(), m_colors.size(),
        m_level_glows.size());
    return true;
}

void CRayTracer::Load()
{
    CTimer timer;
    timer.Start();

    SLoading loading;
    loading.triangles = 0;
    loading.memory = 0;
    HW12.BeginPass();
    const bool built = BuildScene(loading);
    HW12.EndPass();
    HW12.WaitIdle();
    if (built)
        Msg("* rays: %u triangles, %u MB, built in %u ms", loading.triangles, loading.memory >> 20,
            u32(timer.GetElapsed_ms()));
    else
    {
        Msg("! rays: no scene for this level, it stays without light");
        Unload();
    }
}

void CRayTracer::Unload()
{
    if (m_root)
        HW12.WaitIdle();
    ReleaseModels();
    if (m_face_count)
        Msg("* rays: %zu meshes of models came near, %u triangles of %u; in one frame %u meshes at most, of %u",
            m_models.size(), m_face_count, u32(MAX_FACES), m_most_models, u32(MAX_MODELS));
    m_models.clear();
    for (SStructure& structure : m_bent_structures)
        structure = SStructure();
    m_bent_vertices.Reset();
    m_faces.Reset();
    m_face_count = 0;
    m_new_faces.clear();
    m_most_models = 0;

    m_scene = SStructure();
    m_instances.clear();
    m_swaying.clear();
    m_grass.clear();
    m_static_instances = 0;
    m_structures.clear();
    m_uvs.Reset();
    m_surfaces.Reset();
    m_normals.Reset();
    m_textures.clear();
    m_skies.clear();
    m_colors.clear();
    m_albedos.clear();
    m_opacities.clear();
    m_films.clear();
    m_color_indices.clear();
    m_sky_indices.clear();
    m_horizons.clear();
    m_level_glows.clear();
    m_history_frame = u32(-1);
    m_flood_made.set(flt_max, flt_max);
}

//////////////////////////////////////////////////////////////////////////
// The models

// Uploads the mesh the way the shader of skinning reads it.
bool CRayTracer::LoadModel(const SModelTriangles& triangles, SModel& model)
{
    xr_vector<SModelTriangles::SCorner> corners;
    triangles.GetCorners(corners);
    xr_vector<SVertex> vertices(corners.size());
    for (u32 i = 0; i < vertices.size(); ++i)
    {
        const SVertex vertex = { corners[i].P, corners[i].bones, corners[i].weights };
        vertices[i] = vertex;
    }
    const u32 count = triangles.count;

    resources& temporary = HW12.GetTemporary();
    if (!HW12.CreateCopy(&vertices.front(), vertices.size() * sizeof(SVertex), temporary, model.vertices) ||
        !HW12.CreateCopy(triangles.indices + triangles.first, count * sizeof(u16), temporary, model.indices))
        return false;
    if (triangles.is_rigid)
    {
        const D3D12_RAYTRACING_GEOMETRY_DESC mesh = GetTriangles(model.vertices->GetGPUVirtualAddress(),
            sizeof(SVertex), vertices.size(), model.indices->GetGPUVirtualAddress(), count);
        if (!BuildMeshes(&mesh, 1, temporary, model.structure))
            return false;
        // the structure has its own copy of the triangles
        temporary.push_back(model.vertices);
        temporary.push_back(model.indices);
        model.vertices.Reset();
        model.indices.Reset();

        xr_vector<vertRender> straight(corners.size());
        for (u32 i = 0; i < straight.size(); ++i)
        {
            straight[i].P = corners[i].P;
            straight[i].N = GetNormal(corners[i].N);
        }
        model.area = model.body.SetBody(straight, triangles.indices + triangles.first, count);
    }
    model.vertex_count = vertices.size();
    model.index_count = count;

    model.first_face = NO_FACES;
    if (m_face_count + count / 3 > MAX_FACES)
    {
        Msg("! rays: no room for the %u triangles of a model, it gets one colour", count / 3);
        return true;
    }
    model.first_face = m_face_count;
    m_face_count += count / 3;
    for (const u16 *index = triangles.indices + triangles.first, *end = index + count; index != end; index += 3)
    {
        SFace face = {};
        for (u32 i = 0; i < 3; ++i)
        {
            const Fvector2& place = corners[index[i]].place;
            face.uv[i] = PackShorts(place.x * FACE_QUANT, place.y * FACE_QUANT);
            face.corners[i] = index[i];
        }
        Fvector normal;
        normal.mknormal_non_normalized(corners[index[0]].P, corners[index[1]].P, corners[index[2]].P);
        face.normal = PackNormal(normal);
        m_new_faces.push_back(face);
    }
    return true;
}

const CRayTracer::SModel& CRayTracer::GetModel(const SModelTriangles& triangles)
{
    const xr_map<u32, SModel>::const_iterator known = m_models.find(triangles.key);
    if (known != m_models.end())
        return known->second;
    SModel& model = m_models[triangles.key];
    if (!LoadModel(triangles, model))
        model.index_count = 0;
    return model;
}

void CRayTracer::AddModel(dxRender_Visual* visual, const Fmatrix& transform)
{
    SModelTriangles triangles;
    if (m_taken.count(visual) || !triangles.Find(visual))
        return;

    // what the shadow map would not draw either, but for what shines
    if (!visual->shader)
        return;
    const ShaderElement* drawn = visual->shader->E[SE_R2_NORMAL_HQ]._get();
    const ShaderElement* shader = visual->shader->E[SE_R2_SHADOW]._get();
    const float shine = drawn ? CDeferred::GetShine(visual, drawn) : 0.f;
    const bool has_shadow =
        shader && !shader->passes.empty() && !(shader->flags.iPriority / 2) && !shader->flags.bStrictB2F;
    if (!has_shadow && shine <= 0.f)
        return;
    // the holes of a model are the edges of feathers and teeth, it is taken as solid; but the glow around a lamp is
    // nothing but a hole
    const SPass* pass = has_shadow ? shader->passes[0]._get() : nullptr;
    if (pass && pass->ps && strstr(pass->ps->cName.c_str(), "aref") && pass->T && !pass->T->empty() &&
        !strncmp(pass->T->front().second->cName.c_str(), "glow\\", 5))
        return;

    const SModel& model = GetModel(triangles);
    if (!model.index_count)
        return;
    const u32 color = GetColor(visual, HW12.GetTemporary());
    if (shine > 0.f)
        AddGlow(model, triangles, transform, color, shine);
    if (model.structure)
    {
        const Fmatrix place = triangles.GetBone(0, transform);
        if (_abs(place.i.dotproduct(Fvector().crossproduct(place.j, place.k))) < EPS)
            return; // a hidden bone is shrunk to a point
        m_instances.push_back(GetInstance(model.structure.Get(), place));
        m_instances.back().InstanceID = MODEL + m_rigid_surfaces.size();
        m_instances.back().InstanceMask = has_shadow ? m_collecting : SHINING;
        const SModelSurface surface = { color, model.first_face, NOT_BENT, shine };
        m_rigid_surfaces.push_back(surface);
    }
    else
    {
        const SBentModel bent = { &model, u32(m_bones.size()), m_bent_count };
        triangles.GetBones(transform, m_bones);
        const SModelSurface surface = { color, model.first_face, m_bent_count, shine };
        const u32 structure = !has_shadow ? BENT_SHINING : m_collecting == PLAYER ? BENT_PLAYER : BENT_MODELS;
        const u32 at = m_bent_ends[structure];
        m_bent.insert(m_bent.begin() + at, bent);
        m_bent_surfaces.insert(m_bent_surfaces.begin() + at, surface);
        for (u32 i = structure; i < BENT_STRUCTURES; ++i)
            ++m_bent_ends[i];
        m_bent_count += model.vertex_count;
    }
    m_taken.insert(visual);
}

void CRayTracer::ReleaseModels()
{
    m_taken.clear();
    m_instances.resize(m_static_instances);
    m_bent.clear();
    ZeroMemory(m_bent_ends, sizeof(m_bent_ends));
    m_rigid_surfaces.clear();
    m_bent_surfaces.clear();
    m_bones.clear();
    m_bent_count = 0;

    // for the next frame this one is the last
    m_history_view = Device.mFullTransform;
    m_history_eye = Device.vCameraPosition;
}

// The particles that add their colour to what is behind them give light; smoke and dust only cover it, RenderSmoke has
// to know of them.
void CRayTracer::AddGlow(dxRender_Visual* visual)
{
    xr_vector<dxRender_Visual*> effects;
    if (visual->Type == MT_PARTICLE_GROUP)
    {
        PS::CParticleGroup& group = *(PS::CParticleGroup*)visual;
        for (u32 i = 0; i < group.items.size(); ++i)
            group.items[i].GetVisuals(effects);
    }
    else
        effects.push_back(visual);

    Fvector light = { 0.f, 0.f, 0.f }, centre = { 0.f, 0.f, 0.f };
    float area = 0.f, sum = 0.f;
    for (u32 i = 0; i < effects.size(); ++i)
    {
        PS::CParticleEffect* effect = (PS::CParticleEffect*)effects[i];
        const PS::CPEDef* about = effect ? effect->GetDefinition() : nullptr;
        if (!about || !about->m_ShaderName.size())
            continue;
        m_has_smoke = m_has_smoke || effect->ParticlesCount();
        // as in CBlender_Particle: smoke does not shine even where it is added to the picture
        string_path texture; // some name a second one, for the distortion
        _GetItem(about->m_TextureName.c_str(), 0, texture);
        const bool is_smoke = strstr(texture, "smoke") || strstr(texture, "puff") || strstr(texture, "explosion");
        const bool covers = IsSmokeEnabled() && is_smoke && strstr(about->m_ShaderName.c_str(), "blend");
        const bool shines = strstr(about->m_ShaderName.c_str(), "add") && !strstr(texture, "smoke") &&
            !strstr(texture, "distort") && !strstr(effect->Name().c_str(), "smoke");
        if (!covers && !shines)
            continue;
        const u32 color = LoadColor(texture, HW12.GetTemporary());
        const Fvector picture = GetAlbedo(color);
        PAPI::Particle* particles = nullptr;
        u32 count = 0;
        PAPI::ParticleManager()->GetParticles(effect->GetHandleEffect(), particles, count);
        for (u32 k = 0; k < count; ++k)
        {
            const PAPI::Particle& it = particles[k];
            const float size = _abs(it.size.x * it.size.y) * color_get_A(it.color) / 255.f;
            Fvector place = Fvector().set(it.pos.x, it.pos.y, it.pos.z);
            if (effect->m_RT_Flags.is(PS::CParticleEffect::flRT_XFORM))
                effect->m_XFORM.transform_tiny(place);
            if (covers)
            {
                Fvector2 from = { 0.f, 0.f }, to = { 1.f, 1.f };
                if (about->m_Flags.is(PS::CPEDef::dfFramed))
                    about->m_Frame.CalculateTC(iFloor(float(it.frame) / 255.f), from, to);
                // the picture fades out to its corners, on the average only a third of what covers in the middle is
                // left
                const float opacity = _min(.95f, GetOpacity(color, from, to) / .36f) * color_get_A(it.color) / 255.f;
                const SPuff puff = { place, .25f * (_abs(it.size.x) + _abs(it.size.y)), -logf(1.f - opacity) };
                if (puff.radius > .2f && puff.thickness > .02f)
                    m_puffs.push_back(puff);
                continue;
            }
            light.add(Fvector()
                    .set(color_get_R(it.color) * picture.x, color_get_G(it.color) * picture.y,
                        color_get_B(it.color) * picture.z)
                    .mul(size / 255.f));
            centre.mad(place, size);
            sum += size;
            area = _max(area, _abs(it.size.x * it.size.y));
        }
    }
    const float bright = _max(light.x, _max(light.y, light.z));
    if (bright < 0.05f || sum < EPS)
        return;
    centre.div(sum);
    centre.y += 0.25f; // what creeps over the ground must not light it from below

    SGlow glow = {};
    glow.name = effects.empty() ? shared_str() : ((PS::CParticleEffect*)effects.front())->Name();
    glow.position = centre;
    // the mean of a texture is paler than what the eye sees burn in it
    const float grey = (light.x + light.y + light.z) / 3.f;
    glow.color.set(_max(0.f, grey + (light.x - grey) * 2.2f), _max(0.f, grey + (light.y - grey) * 2.2f),
        _max(0.f, grey + (light.z - grey) * 2.2f));
    glow.color.mul(_min(1.5f, 0.9f * _sqrt(bright)) / _max(glow.color.x, _max(glow.color.y, glow.color.z)));
    glow.core = clampr(1.2f + 1.2f * _sqrt(bright), 1.f, 6.f);
    glow.radius = clampr(0.3f * _sqrt(area), 0.05f, 0.6f);
    AddGlow(glow);
}

float CRayTracer::SGlow::SetBody(const xr_vector<vertRender>& corners, const u16* indices, u32 count)
{
    const Fvector first = corners[indices[0]].P; // far from the middle of the level the squares would be too coarse
    float area = 0.f;
    Fvector squares[3] = {}; // how far its parts lie from there, each way by each way
    position.set(0.f, 0.f, 0.f);
    axis.set(0.f, 0.f, 0.f);
    for (const u16 *index = indices, *end = index + count; index != end; index += 3)
    {
        Fvector p[4], normal = {};
        for (u32 i = 0; i < 3; ++i)
        {
            p[i].sub(corners[index[i]].P, first);
            normal.add(corners[index[i]].N);
        }
        p[3].add(p[0], p[1]).add(p[2]);
        const float part =
            .5f * Fvector().crossproduct(Fvector().sub(p[1], p[0]), Fvector().sub(p[2], p[0])).magnitude();
        position.mad(p[3], part / 3.f);
        axis.mad(normal, part / 3.f);
        area += part;
        for (const Fvector& it : p)
        {
            squares[0].mad(it, it.x * part / 12.f);
            squares[1].mad(it, it.y * part / 12.f);
            squares[2].mad(it, it.z * part / 12.f);
        }
    }
    if (area < EPS_S)
        return 0.f;
    position.div(area);
    axis.div(area);
    float all = 0.f;
    for (u32 i = 0; i < 3; ++i)
    {
        squares[i].div(area).mad(position, -position[i]);
        all += squares[i][i];
    }
    // the way that it is the longest: whatever is multiplied by them turns to it
    Fvector along = { 1.f, .9f, .8f };
    float most = 0.f;
    for (u32 i = 0; i < 16; ++i)
    {
        const Fvector next = { squares[0].dotproduct(along), squares[1].dotproduct(along),
            squares[2].dotproduct(along) };
        most = next.magnitude();
        if (most < EPS_S)
            break;
        along.div(next, most);
    }
    arm.mul(along, _sqrt(3.f * most));
    radius = clampr(_sqrt(3.f * _max(all - most, 0.f)), .02f, .6f);
    if (arm.magnitude() < 2.f * radius)
        arm.set(0.f, 0.f, 0.f);
    position.add(first);
    return area;
}

// The panes of a lamp, a screen: they shine by as much as they are large. The small light on a device is seen, but it
// lights nothing.
void CRayTracer::AddGlow(const SModel& model, const SModelTriangles& triangles, const Fmatrix& transform, u32 color,
    float shine)
{
    SGlow glow = model.body;
    float area = model.area;
    if (model.structure)
    {
        const Fmatrix place = triangles.GetBone(0, transform);
        place.transform_tiny(glow.position);
        place.transform_dir(glow.arm);
        place.transform_dir(glow.axis);
        area *= place.i.square_magnitude(); // a hidden bone is shrunk to a point
    }
    else
    {
        xr_vector<vertRender> corners;
        triangles.GetBent(transform, corners);
        area = glow.SetBody(corners, triangles.indices + triangles.first, triangles.count);
    }
    glow.name = "shine";
    glow.is_model = true;
    glow.core = _min(_sqrt(area * shine), 4.f);
    if (glow.core < .3f)
        return;
    const Fvector& picture = GetAlbedo(color);
    const float least = m_films[color] ? .25f : .01f; // a film goes dark at times, and its light with it
    glow.color.div(picture, _max(_max(picture.x, _max(picture.y, picture.z)), least));
    AddGlow(glow);
}

void CRayTracer::AddGlow(SGlow glow)
{
    const lamps& around = GetLampsAround();
    for (u32 i = 0; i < around.size(); ++i)
        if (around[i].second->position.distance_to(glow.position) < 1.5f && !IsFill(*around[i].second))
            glow.core = 0.f; // the game has a lamp for it already: only the water shows it then
    m_glows.push_back(glow);
}

// The grass around the camera, seen or not, as high and as bent as the picture has it. Farther away its shadow is too
// small to see. A task, while CollectModels runs: it writes nothing but m_tufts.
void CRayTracer::AddGrass()
{
    const float distance = 25.f;
    const CDetailManager& details = *RImplementation.Details;
    m_tufts.clear();
    if (!details.dtFS || !psDeviceFlags.is(rsDrawDetails))
        return;
    for (u32 i = 0; i < dm_cache_line * dm_cache_line; ++i)
    {
        const CDetailManager::Slot& slot = *details.cache[i / dm_cache_line][i % dm_cache_line];
        if (slot.empty || slot.type != CDetailManager::stReady)
            continue;
        const float away = Device.vCameraPosition.distance_to(slot.vis.sphere.P);
        if (away >= distance)
            continue;
        // they get smaller up to the end of the grass, UpdateVisibleM, and their shadows earlier
        const float size = (1.f - _sqr(away) / _sqr(dm_fade)) * _min(1.f, (distance - away) / 5.f);
        const Fvector2 lean = RImplementation.Wind.GetLean(slot.vis.sphere.P, .5f);
        for (u32 part = 0; part < dm_obj_in_slot; ++part)
        {
            const CDetailManager::SlotPart& tufts = slot.G[part];
            if (tufts.id >= m_grass.size() || !m_grass[tufts.id])
                continue;
            for (u32 k = 0; k < tufts.items.size(); ++k)
            {
                const CDetailManager::SlotItem& tuft = *tufts.items[k];
                Fmatrix place = tuft.mRotY;
                place.i.mul(tuft.scale * size);
                place.j.mul(tuft.scale * size);
                place.k.mul(tuft.scale * size);
                m_tufts.push_back(GetInstance(m_grass[tufts.id].Get(),
                    tuft.vis_ID ? GetLeaningPlace(place, lean, place.c.y) : place));
                m_tufts.back().InstanceID = m_first_grass + tufts.id;
                m_tufts.back().InstanceMask = GRASS;
            }
        }
    }
}

// Every object whose shadow may reach the picture: the sun, if there is one, throws it there, or a lamp in the picture
// shines on it.
void CRayTracer::CollectModels(const Fvector* sun_direction)
{
    const float distance = 150.f; // from the camera, as far as the last shadow map goes
    const float shadow_length = 100.f;
    const CFrustum& view = RImplementation.ViewBase;
    const lamps lights = GetLampsAround();

    // as for a map of shadows: the picture has asked for the marks on the bodies already, and those on the player's own
    // would hang in the air before him
    auto& dsgraph = RImplementation.get_imm_context();
    dsgraph.o.phase = CRender::PHASE_SMAP;
    m_collecting = MODELS;
    g_pGamePersistent->SpatialSpace.q_sphere(m_objects, 0, STYPE_RENDERABLE, Device.vCameraPosition, distance);
    m_glows.clear();
    m_has_smoke = false;
    m_puffs.clear();
    m_object_count = {};
    for (u32 i = 0; i < m_objects.size(); ++i)
    {
        ISpatial& object = *m_objects[i];
        const Fsphere& sphere = object.GetSpatialData().sphere;
        if (object.GetSpatialData().sector_id == IRender_Sector::INVALID_SECTOR_ID)
            continue;

        IRenderable* renderable = object.dcast_Renderable();
        if (!renderable)
            continue;
        dxRender_Visual* visual = static_cast<dxRender_Visual*>(renderable->GetRenderData().visual);
        if (visual && (visual->Type == MT_PARTICLE_GROUP || visual->Type == MT_PARTICLE_EFFECT))
        {
            AddGlow(visual);
            continue;
        }

        const float away = sphere.P.distance_to(Device.vCameraPosition);
        bool needed = away < 12.f; // behind the back as well: it may shine
        if (!needed && sun_direction)
        {
            needed = true;
            Fvector end;
            end.mad(sphere.P, *sun_direction, shadow_length);
            for (int plane = 0; needed && plane < view.p_count; ++plane)
                needed = _min(view.planes[plane].classify(sphere.P), view.planes[plane].classify(end)) <= sphere.R;
        }
        for (u32 k = 0; !needed && k < lights.size(); ++k)
            needed = lights[k].second->position.distance_to_sqr(sphere.P) <
                _sqr(GetReach(lights[k].second->range) + sphere.R);
        if (!needed)
            continue;

        ++m_object_count.all;
        if (visual && visual->vis.hom_frame != Device.dwFrame) // renderable_Render writes the frame down
        {
            ++m_object_count.unseen;
            // what is nearer the game updates in any case, CGameObject::UpdateCL, and what lies at rest in none
            IGameObject* game_object = object.dcast_GameObject();
            if (away >= CROW_RADIUS && game_object && game_object->processing_enabled())
                ++m_object_count.updated;
        }
        renderable->renderable_Render(dsgraph.context_id, renderable);
    }
    // the player is not among them while he looks out of his own eyes: Render_First draws him then, and only then
    if (ps_r__common_flags.test(RFLAG_ACTOR_SHADOW) && g_pGameLevel->pHUD)
    {
        m_collecting = PLAYER;
        g_pGameLevel->pHUD->Render_First(dsgraph.context_id);
    }
    m_collecting = 0;
}

// In a pass of its own: nothing in it waits for the surfaces of CDeferred.
void CRayTracer::BuildModels(const Fvector* sun_direction)
{
    if (!m_static_instances)
        return;
    HW12.BeginPass();
    HW12.BeginTime(CHW12::TIME_SCENE);
    const Task& grass = TaskScheduler->AddTask([this] { AddGrass(); });
    CollectModels(sun_direction);
    const bool built = DoBuildModels(grass);
    HW12.EndTime();
    HW12.EndPass();
    if (built)
        return;
    Msg("! rays: no scene for this frame, the level stays without light");
    TaskScheduler->Wait(grass); // DoBuildModels may have left before it did, and Unload takes away what it reads
    Unload();
}

// Bends the collected models and builds the scene of the frame: the level and the models in it.
bool CRayTracer::DoBuildModels(const Task& grass)
{
    SFrame& frame = m_frames[HW12.GetFrame()];
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    HW12.pList->ResourceBarrier(1, &barrier); // the rays of the last frame are done with what is written here

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs = {};
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    m_most_models = _max(m_most_models, u32(m_rigid_surfaces.size() + m_bent_surfaces.size()));
    if (!m_new_faces.empty())
    {
        // behind those that the last frames may still be reading
        const u64 size = m_new_faces.size() * sizeof(SFace);
        ComPtr<ID3D12Resource> upload;
        if (!HW12.CreateUpload(&m_new_faces.front(), size, upload))
            return false;
        HW12.pList->CopyBufferRegion(m_faces.Get(), (m_face_count - m_new_faces.size()) * sizeof(SFace), upload.Get(),
            0, size);
        const D3D12_RESOURCE_BARRIER readable = CHW12::GetTransition(m_faces.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        HW12.pList->ResourceBarrier(1, &readable);
        HW12.GetTemporary().push_back(upload);
        m_new_faces.clear();
    }
    if (!m_bent.empty())
    {
        if (!HW12.FillUpload(&m_bones.front(), m_bones.size() * sizeof(Fvector4), HW12.GetTemporary(), frame.bones) ||
            !HW12.ReserveBuffer(m_bent_count * sizeof(Fvector), D3D12_HEAP_TYPE_DEFAULT,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON, HW12.GetTemporary(),
                m_bent_vertices))
            return false;

        const D3D12_GPU_VIRTUAL_ADDRESS bent = m_bent_vertices->GetGPUVirtualAddress();
        xr_vector<D3D12_RAYTRACING_GEOMETRY_DESC> meshes;
        HW12.pList->SetPipelineState(m_skinning.Get());
        HW12.pList->SetComputeRootSignature(m_skinning_root.Get());
        HW12.pList->SetComputeRootShaderResourceView(2, frame.bones->GetGPUVirtualAddress());
        HW12.pList->SetComputeRootUnorderedAccessView(3, bent);
        for (u32 i = 0; i < m_bent.size(); ++i)
        {
            const SModel& model = *m_bent[i].model;
            const u32 params[3] = { model.vertex_count, m_bent[i].first_bone, m_bent[i].first_vertex };
            HW12.pList->SetComputeRoot32BitConstants(0, 3, params, 0);
            HW12.pList->SetComputeRootShaderResourceView(1, model.vertices->GetGPUVirtualAddress());
            HW12.pList->Dispatch((model.vertex_count + 63) / 64, 1, 1);
            meshes.push_back(GetTriangles(bent + m_bent[i].first_vertex * sizeof(Fvector), sizeof(Fvector),
                model.vertex_count, model.indices->GetGPUVirtualAddress(), model.index_count));
        }
        barrier = CHW12::GetTransition(m_bent_vertices.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        HW12.pList->ResourceBarrier(1, &barrier);

        inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        const u32 masks[BENT_STRUCTURES] = { MODELS, PLAYER, SHINING };
        for (u32 i = 0; i < BENT_STRUCTURES; ++i)
        {
            const u32 first = i ? m_bent_ends[i - 1] : 0;
            if (first == m_bent_ends[i])
                continue;
            inputs.NumDescs = m_bent_ends[i] - first;
            inputs.pGeometryDescs = &meshes[first];
            if (!BuildStructure(inputs, HW12.GetTemporary(), m_bent_structures[i]))
                return false;
            m_instances.push_back(GetInstance(m_bent_structures[i].resource.Get(), Fidentity));
            m_instances.back().InstanceID = MODEL + m_rigid_surfaces.size() + first;
            m_instances.back().InstanceMask = masks[i];
        }
    }

    for (u32 i = 0; i < m_swaying.size(); ++i)
    {
        const CWind::STree& tree = *m_swaying[i].second;
        SetPlace(m_instances[m_swaying[i].first],
            GetLeaningPlace(tree.place, RImplementation.Wind.GetLean(tree), tree.ground));
    }
    TaskScheduler->Wait(grass);
    m_instances.insert(m_instances.end(), m_tufts.begin(), m_tufts.end());
    if (!HW12.FillUpload(&m_instances.front(), m_instances.size() * sizeof(m_instances.front()), HW12.GetTemporary(),
            frame.instances))
        return false;
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.NumDescs = m_instances.size();
    inputs.InstanceDescs = frame.instances->GetGPUVirtualAddress();
    return BuildStructure(inputs, HW12.GetTemporary(), m_scene);
}

//////////////////////////////////////////////////////////////////////////
// The frame

bool CRayTracer::IsBounceEnabled() const
{
    return m_static_instances && ps_r5_flags.test(R5FLAG_BOUNCE_RAYS);
}

bool CRayTracer::IsMirrorEnabled() const
{
    return m_static_instances && ps_r5_flags.test(R5FLAG_MIRROR_RAYS);
}

bool CRayTracer::IsAirEnabled() const
{
    return m_static_instances && ps_r5_air_haze > 0.f && ps_r5_flags.test(R5FLAG_AIR_RAYS);
}

bool CRayTracer::IsSmokeEnabled() const
{
    return m_static_instances && ps_r5_flags.test(R5FLAG_SMOKE_RAYS);
}

bool CRayTracer::HasAir() const
{
    return m_air_frame == Device.dwFrame;
}

// Opens the list for a pass and binds what all of them read. The first pass in a frame also draws the waves.
bool CRayTracer::BeginPass()
{
    if (!m_static_instances)
        return false;
    HW12.BeginPass();
    if (m_water_frame != Device.dwFrame)
    {
        RImplementation.Forward.RenderWaves(m_water.Get(), m_depth.Get());
        m_water_frame = Device.dwFrame;
    }

    ID3D12DescriptorHeap* heap = m_descriptors.Get();
    HW12.pList->SetDescriptorHeaps(1, &heap);
    HW12.pList->SetComputeRootSignature(m_root.Get());
    HW12.pList->SetComputeRootShaderResourceView(1, m_scene.resource->GetGPUVirtualAddress());
    HW12.pList->SetComputeRootShaderResourceView(2, m_uvs->GetGPUVirtualAddress());
    HW12.pList->SetComputeRootShaderResourceView(3, m_surfaces->GetGPUVirtualAddress());
    HW12.pList->SetComputeRootShaderResourceView(7, m_normals->GetGPUVirtualAddress());
    HW12.pList->SetComputeRootShaderResourceView(11, m_faces->GetGPUVirtualAddress());
    HW12.pList->SetComputeRootShaderResourceView(12,
        // nobody reads it as long as nothing bends
        (m_bent_vertices ? m_bent_vertices : m_faces)->GetGPUVirtualAddress());
    D3D12_GPU_DESCRIPTOR_HANDLE views = m_descriptors->GetGPUDescriptorHandleForHeapStart();
    HW12.pList->SetComputeRootDescriptorTable(4, views);
    views.ptr += FIRST_TEXTURE * HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pList->SetComputeRootDescriptorTable(5, views);
    views.ptr += (FIRST_SKY - FIRST_TEXTURE) *
        HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pList->SetComputeRootDescriptorTable(9, views);
    views.ptr += (FIRST_COLOR - FIRST_SKY) *
        HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pList->SetComputeRootDescriptorTable(10, views);

    const D3D12_RESOURCE_BARRIER readable[2] = {
        CHW12::GetTransition(m_depth.Get(), D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        CHW12::GetTransition(m_surface.Get(), D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
    };
    HW12.pList->ResourceBarrier(2, readable);
    return true;
}

void CRayTracer::EndPass()
{
    const D3D12_RESOURCE_BARRIER idle[2] = {
        CHW12::GetTransition(m_depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COMMON),
        CHW12::GetTransition(m_surface.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
            D3D12_RESOURCE_STATE_COMMON),
    };
    HW12.pList->ResourceBarrier(2, idle);
    HW12.EndPass();
}

// What is the same for the sun and the lamps: all of the frame, all sides.
void CRayTracer::FillRays(SRays& rays) const
{
    ZeroMemory(&rays, sizeof(rays));
    rays.unproject = RImplementation.Post.GetUnproject();
    rays.eye = Device.vCameraPosition;
    rays.pixel_size = 2.f * tanf(deg2rad(Device.fFOV) * 0.5f) / float(m_height);
    rays.cone = -2.f;
    rays.extent[0] = m_width;
    rays.extent[1] = m_height;
    // what the frames are gathered from needs few rays in each of them
    const bool smooth = RImplementation.Post.IsSmoothEnabled();
    rays.ray_count = smooth ? 2 : 8;
    rays.moment = smooth ? Device.dwFrame % 1024 : 0;
}

// The first rays, the others, then the filter twice; each step writes what the next one reads.
void CRayTracer::Trace(const SRays& rays, u32 pass, u32 last_filter)
{
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const D3D12_RESOURCE_BARRIER barriers[4][2] = {
        { CHW12::GetTransition(m_between[0].Get(), read, write) },
        { CHW12::GetTransition(m_between[0].Get(), write, read),
            CHW12::GetTransition(m_between[1].Get(), read, write) },
        { CHW12::GetTransition(m_between[1].Get(), write, read),
            CHW12::GetTransition(m_between[0].Get(), read, write) },
        { CHW12::GetTransition(m_between[0].Get(), write, read) },
    };
    const u32 counts[4] = { 1, 2, 2, 1 };
    const u32 steps[4] = { pass, pass + 1, PASS_FILTER, last_filter };
    HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
    for (u32 i = 0; i < 4; ++i)
    {
        HW12.pList->ResourceBarrier(counts[i], barriers[i]);
        HW12.pList->SetPipelineState(m_passes[steps[i]].Get());
        HW12.pList->Dispatch((rays.extent[0] + 7) / 8, (rays.extent[1] + 7) / 8, 1);
    }
}

void CRayTracer::RenderSun(const Fvector& direction)
{
    PIX_EVENT(RAYS_SUN);
    if (!BeginPass())
        return;
    if (!FillBounce())
    {
        EndPass();
        return;
    }

    SRays rays;
    FillRays(rays);
    rays.source.invert(direction).normalize();
    rays.source_size = tanf(deg2rad(ps_r5_sun_size));
    rays.range = 1000.f;

    const D3D12_RESOURCE_BARRIER writable = CHW12::GetTransition(m_shadow.Get(),
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const D3D12_RESOURCE_BARRIER readable = CHW12::GetTransition(m_shadow.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    HW12.BeginTime(CHW12::TIME_SUN);
    HW12.pList->ResourceBarrier(1, &writable);
    Trace(rays, PASS_SUN, PASS_FILTER_SUN);
    HW12.pList->ResourceBarrier(1, &readable);
    HW12.EndTime();
    EndPass();
    m_sun_frame = Device.dwFrame;
}

void CRayTracer::RenderLamps()
{
    PIX_EVENT(RAYS_LAMPS);
    if (!BeginPass())
        return;
    if (!FillBounce())
    {
        EndPass();
        return;
    }

    const u32 now = Device.dwFrame % 2;
    const D3D12_RESOURCE_STATES idle = D3D12_RESOURCE_STATE_COMMON;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12Resource* sum = m_lamp_sum.Get();
    ID3D12Resource* share = m_lamp_share.Get();
    ID3D12Resource* history = m_lamp_history[now].Get();
    const struct
    {
        u32 pass;
        u32 count;
        D3D12_RESOURCE_BARRIER barriers[3];
    } steps[3] = {
        { PASS_LAMPS, 3,
            { CHW12::GetTransition(m_position.Get(), idle, read), CHW12::GetTransition(sum, read, write),
                CHW12::GetTransition(share, read, write) } },
        { PASS_LAMPS_GATHER, 3,
            { CHW12::GetTransition(sum, write, read), CHW12::GetTransition(share, write, read),
                CHW12::GetTransition(history, read, write) } },
        { PASS_LAMPS_FILTER, 2,
            { CHW12::GetTransition(history, write, read), CHW12::GetTransition(share, read, write) } },
    };
    const D3D12_RESOURCE_BARRIER after[2] = { CHW12::GetTransition(share, write, read),
        CHW12::GetTransition(m_position.Get(), read, idle) };
    SRays rays;
    FillRays(rays);
    rays.source_size = ps_r5_light_size;
    HW12.BeginTime(CHW12::TIME_LIGHTS);
    HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
    for (u32 i = 0; i < 3; ++i)
    {
        HW12.pList->ResourceBarrier(steps[i].count, steps[i].barriers);
        HW12.pList->SetPipelineState(m_passes[steps[i].pass].Get());
        HW12.pList->Dispatch((m_width + 7) / 8, (m_height + 7) / 8, 1);
    }
    HW12.pList->ResourceBarrier(2, after);
    HW12.EndTime();
    EndPass();
    m_lit_frame = Device.dwFrame;
}

// The lamps around the camera, the nearest ones if there are too many. Also those out of sight: their light may come
// round the corner.
const float CRayTracer::LAMP_DISTANCE = 120.f;

float CRayTracer::GetReach(float range)
{
    return range * (1.f + 2.4f * expf(-range / 14.f));
}

// Some lamps of the game have hardly any blue or green at all: thrown from wall to wall, that would dye the whole room.
static Fvector GetLampColor(const light& lamp)
{
    const float grey = (lamp.color.r + lamp.color.g + lamp.color.b) / 3.f;
    return Fvector().set(lamp.color.r, lamp.color.g, lamp.color.b).sub(grey).mul(.65f).add(grey);
}

const CRayTracer::lamps& CRayTracer::GetLampsAround()
{
    if (m_lamps_frame == Device.dwFrame)
        return m_lamps;
    m_lamps_frame = Device.dwFrame;
    m_lamps.clear();
    xr_vector<ISpatial*> found;
    g_pGamePersistent->SpatialSpace.q_sphere(found, 0, STYPE_LIGHTSOURCE, Device.vCameraPosition, LAMP_DISTANCE);
    for (u32 i = 0; i < found.size(); ++i)
    {
        light* lamp = (light*)found[i]->dcast_Light();
        if (!lamp || !lamp->flags.bActive || lamp->flags.type == IRender_Light::DIRECT || lamp->flags.bHudMode)
            continue;
        if (lamp->flags.bStatic &&
            !ps_r2_ls_flags.test(R2FLAG_R1LIGHTS)) // those of R1, CLight_DB::add_light leaves them out too
            continue;
        m_lamps.push_back(
            std::make_pair(lamp->position.distance_to(Device.vCameraPosition) - GetReach(lamp->range), lamp));
    }
    std::sort(m_lamps.begin(), m_lamps.end());
    return m_lamps;
}

bool CRayTracer::IsFill(const light& lamp)
{
    if (lamp.flags.type != IRender_Light::POINT || lamp.flags.bShadow)
        return false;
    const Fvector color = GetLampColor(lamp);
    if (_max(color.x, _max(color.y, color.z)) < 0.2f)
        return true;
    const lamps& around = GetLampsAround();
    for (u32 i = 0; i < around.size(); ++i)
    {
        const light& other = *around[i].second;
        if ((other.flags.type != IRender_Light::POINT || other.flags.bShadow) && other.range > lamp.range &&
            other.position.distance_to(lamp.position) < 1.5f)
            return true;
    }
    return false;
}

bool CRayTracer::IsHanging(const light& lamp)
{
    const float A_WHILE = 0.5f; // seconds, the flash of a shot is over by then
    if (lamp.flags.type != IRender_Light::POINT || Device.fTimeGlobal < lamp.time_start + A_WHILE)
        return false;
    CDB::COLLIDER ray;
    const CDB::MODEL* level = g_pGameLevel->ObjectSpace.GetStaticModel();
    ray.ray_query(CDB::OPT_ONLYNEAREST, level, lamp.position, Fvector().set(0.f, 1.f, 0.f), 1.5f);
    if (!ray.r_count())
        return false;
    // a bulb on a wall has the wall nearer than the ceiling, it shines all around
    const float above = ray.r_begin()->range;
    for (u32 i = 0; i < 8; ++i)
    {
        const float angle = PI_DIV_4 * i;
        ray.ray_query(CDB::OPT_ONLYFIRST, level, lamp.position, Fvector().set(_cos(angle), 0.f, _sin(angle)), above);
        if (ray.r_count())
            return false;
    }
    return true;
}

const CRayTracer::SGlow* CRayTracer::FindBody(const light& lamp) const
{
    // the game makes a tube under a ceiling out of a very wide beam
    if (lamp.flags.type != IRender_Light::POINT && lamp.cone <= deg2rad(100.f))
        return nullptr;
    const SGlow* body = nullptr;
    float nearest = 1.5f;
    const auto compare = [&](const SGlow& glow)
    {
        const float away = glow.position.distance_to(lamp.position);
        if (away > nearest)
            return;
        nearest = away;
        body = &glow;
    };
    for (const SGlow& glow : m_glows)
        if (glow.is_model)
            compare(glow);
    // most of the lamps have the same panes in the model and in the level, but only those of the model are seen
    if (!body)
        for (const SGlow& glow : m_level_glows)
            compare(glow);
    return body;
}

void CRayTracer::GetLamps(SBounce& bounce)
{
    lamps found = GetLampsAround();
    for (u32 i = 0; i < found.size(); ++i)
        if (IsFill(*found[i].second))
            found.erase(found.begin() + i--);
    bounce.lamp_count = _min(u32(found.size()), u32(MAX_LAMPS));
    for (u32 i = 0; i < bounce.lamp_count; ++i)
    {
        const light& lamp = *found[i].second;
        const bool round = lamp.flags.type == IRender_Light::POINT; // shines to all sides
        bounce.lamps[i].position = lamp.position;
        bounce.lamps[i].range = GetReach(lamp.range);
        bounce.lamps[i].core = lamp.range;
        bounce.lamps[i].color = GetLampColor(lamp);
        bounce.lamps[i]
            .color.mul(clampr((LAMP_DISTANCE - found[i].first) / 20.f, 0.f, 1.f)); // comes up slowly from afar
        bounce.lamps[i].axis.set(lamp.direction).normalize();
        bounce.lamps[i].cone = -2.f;
        bounce.lamps[i].pattern = u32(-1);
        bounce.lamps[i].right.set(ps_r5_light_size, 0.f, 0.f); // without a pattern it holds the radius
        const SGlow* body = FindBody(lamp);
        if (body)
        {
            bounce.lamps[i].SetBody(*body);
            // the game has it a little before the pane, only along a tube its middle counts
            if (body->arm.square_magnitude() > EPS)
                bounce.lamps[i].position.mad(body->arm,
                    Fvector().sub(body->position, lamp.position).dotproduct(body->arm) / body->arm.square_magnitude());
        }
        // a tube shines all around, but it lies in a case: the most goes where the game points it to, or down from the
        // ceiling
        if (body && !round)
        {
            bounce.lamps[i].axis.set(lamp.direction).normalize();
            bounce.lamps[i].right.y = 1.f;
        }
        else if (bounce.lamps[i].right.y < .5f && IsHanging(lamp))
        {
            bounce.lamps[i].axis.set(0.f, -1.f, 0.f);
            bounce.lamps[i].right.y = 1.f;
        }
        if (!round && !body)
        {
            // the cone goes round the corners of the square that carries the pattern: compute_xf_spot
            const float half = _min(lamp.cone * 0.5f + deg2rad(2.5f), deg2rad(80.f));
            Fvector up;
            bounce.lamps[i].cone = _cos(atanf(tanf(half) * 1.4143f));
            up.crossproduct(bounce.lamps[i].axis, lamp.right);
            if (up.square_magnitude() < EPS)
                up.set(0.f, 0.f, 1.f);
            bounce.lamps[i].right.crossproduct(up, bounce.lamps[i].axis).normalize();
            bounce.lamps[i].pattern = LoadColor(lamp.pattern, HW12.GetTemporary());
        }
    }
    for (u32 i = 0; i < m_glows.size() && bounce.lamp_count < MAX_LAMPS; ++i)
    {
        if (m_glows[i].is_model && m_glows[i].core <= 0.f)
            continue;
        SBounce::SLamp& lamp = bounce.lamps[bounce.lamp_count++];
        lamp.position = m_glows[i].position;
        lamp.color = m_glows[i].color;
        lamp.core = m_glows[i].core;
        lamp.range = GetReach(lamp.core);
        lamp.cone = -2.f;
        lamp.axis.set(0.f, 1.f, 0.f);
        lamp.right.set(m_glows[i].radius, 0.f, 0.f);
        lamp.pattern = u32(-1);
        if (m_glows[i].is_model)
            lamp.SetBody(m_glows[i]);
    }
}

// What flies close together becomes one puff that casts the same shadow, until there are so few that every pixel can
// ask all of them.
void CRayTracer::GetPuffs(SBounce& bounce)
{
    xr_vector<SPuff> puffs = m_puffs;
    for (float cell = .5f; puffs.size() > MAX_PUFFS; cell *= 1.5f)
    {
        struct SSum
        {
            Fvector first, offset;
            float weight, radius, spread;
        };
        typedef std::pair<int, std::pair<int, int>> key;
        xr_map<key, SSum> sums;
        for (u32 i = 0; i < puffs.size(); ++i)
        {
            const SPuff& puff = puffs[i];
            SSum& sum = sums[key(iFloor(puff.position.x / cell),
                std::make_pair(iFloor(puff.position.y / cell), iFloor(puff.position.z / cell)))];
            if (!sum.weight)
                sum.first = puff.position;
            const float weight = puff.thickness * _sqr(puff.radius);
            const Fvector offset = Fvector().sub(puff.position, sum.first);
            sum.offset.mad(offset, weight);
            sum.weight += weight;
            sum.radius += weight * _sqr(puff.radius);
            sum.spread += weight * offset.square_magnitude();
        }
        puffs.clear();
        for (xr_map<key, SSum>::iterator it = sums.begin(); it != sums.end(); ++it)
        {
            SSum& sum = it->second;
            sum.offset.div(sum.weight);
            // their size, and how far they lie from each other along one of the three ways
            const float squared =
                sum.radius / sum.weight + 4.f / 3.f *
                _max(0.f, sum.spread / sum.weight - sum.offset.square_magnitude());
            const SPuff puff = { sum.first.add(sum.offset), _sqrt(squared), sum.weight / squared };
            puffs.push_back(puff);
        }
    }
    bounce.puff_count = puffs.size();
    for (u32 i = 0; i < puffs.size(); ++i)
        bounce.puffs[i].puff = puffs[i];
}

void CRayTracer::RenderBounce()
{
    if (!IsBounceEnabled())
        return;
    PIX_EVENT(RAYS_BOUNCE);
    if (!BeginPass())
        return;
    if (!FillBounce())
    {
        EndPass();
        return;
    }

    const u32 now = Device.dwFrame % 2;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12Resource* a = m_gathered[0].Get();
    ID3D12Resource* b = m_gathered[1].Get();
    ID3D12Resource* ways_a = m_ways[0].Get();
    ID3D12Resource* ways_b = m_ways[1].Get();
    ID3D12Resource* history[3] = { m_history[now].Get(), m_history_distance[now].Get(), m_ways_history[now].Get() };
    const D3D12_RESOURCE_BARRIER to_a[4] = { CHW12::GetTransition(b, write, read),
        CHW12::GetTransition(ways_b, write, read), CHW12::GetTransition(a, read, write),
        CHW12::GetTransition(ways_a, read, write) };
    const D3D12_RESOURCE_BARRIER to_b[4] = { CHW12::GetTransition(a, write, read),
        CHW12::GetTransition(ways_a, write, read), CHW12::GetTransition(b, read, write),
        CHW12::GetTransition(ways_b, read, write) };
    const D3D12_RESOURCE_BARRIER keep[3] = { CHW12::GetTransition(history[0], read, write),
        CHW12::GetTransition(history[1], read, write), CHW12::GetTransition(history[2], read, write) };
    const D3D12_RESOURCE_BARRIER kept[3] = { CHW12::GetTransition(history[0], write, read),
        CHW12::GetTransition(history[1], write, read), CHW12::GetTransition(history[2], write, read) };
    const D3D12_RESOURCE_BARRIER last[3] = { to_a[0], to_a[1], CHW12::GetTransition(m_bounce.Get(), read, write) };
    const struct
    {
        u32 pass;
        u32 step;
        u32 count;
        const D3D12_RESOURCE_BARRIER* barriers;
    } steps[9] = {
        {             PASS_BOUNCE, 0, 2, to_a + 2 },
        {      PASS_BOUNCE_GATHER, 0, 4,     to_b },
        {      PASS_BOUNCE_FILTER, 0, 4,     to_a },
        { PASS_BOUNCE_FILTER_BACK, 1, 4,     to_b },
        {      PASS_BOUNCE_FILTER, 2, 4,     to_a },
        { PASS_BOUNCE_FILTER_BACK, 3, 4,     to_b },
        {      PASS_BOUNCE_FILTER, 4, 4,     to_a },
        { PASS_BOUNCE_FILTER_BACK, 5, 4,     to_b },
        {      PASS_BOUNCE_SPREAD, 0, 3,     last },
    };
    SRays rays;
    FillRays(rays);
    rays.extent[0] = m_width / 2;
    rays.extent[1] = m_height / 2;
    HW12.BeginTime(CHW12::TIME_BOUNCE);
    for (u32 i = 0; i < 9; ++i)
    {
        const u32 part = steps[i].pass == PASS_BOUNCE_SPREAD ? 1 : 2;
        if (steps[i].pass == PASS_BOUNCE_GATHER)
            HW12.pList->ResourceBarrier(3, keep);
        else if (steps[i].pass == PASS_BOUNCE_FILTER && !steps[i].step)
            HW12.pList->ResourceBarrier(3, kept);
        rays.layer = steps[i].step;
        HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
        HW12.pList->ResourceBarrier(steps[i].count, steps[i].barriers);
        HW12.pList->SetPipelineState(m_passes[steps[i].pass].Get());
        HW12.pList->Dispatch((m_width / part + 7) / 8, (m_height / part + 7) / 8, 1);
    }
    const D3D12_RESOURCE_BARRIER done = CHW12::GetTransition(m_bounce.Get(), write, read);
    HW12.pList->ResourceBarrier(1, &done);
    HW12.EndTime();
    EndPass();

    m_history_frame = Device.dwFrame;
}

// The list and the bindings of RenderMirror are open. Enough steps for the water to run fifteen metres.
void CRayTracer::Flood()
{
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const D3D12_RESOURCE_BARRIER before[2] = { CHW12::GetTransition(m_ground.Get(), read, write),
        CHW12::GetTransition(m_flood.Get(), read, write) };
    const D3D12_RESOURCE_BARRIER after[2] = { CHW12::GetTransition(m_ground.Get(), write, read),
        CHW12::GetTransition(m_flood.Get(), write, read) };
    D3D12_RESOURCE_BARRIER written = {}; // what one step writes the next one reads
    written.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    HW12.pList->ResourceBarrier(2, before);
    HW12.pList->SetPipelineState(m_passes[PASS_FLOOD_GROUND].Get());
    HW12.pList->Dispatch(FLOOD_SIZE / 8, FLOOD_SIZE / 8, 1);
    HW12.pList->SetPipelineState(m_passes[PASS_FLOOD].Get());
    for (u32 i = 0; i < 100; ++i)
    {
        HW12.pList->ResourceBarrier(1, &written);
        HW12.pList->Dispatch(FLOOD_SIZE / 8, FLOOD_SIZE / 8, 1);
    }
    HW12.pList->ResourceBarrier(2, after);
    m_flood_made = m_flood_corner;
}

void CRayTracer::RenderMirror()
{
    PIX_EVENT(RAYS_MIRROR);
    if (!BeginPass())
        return;
    if (!FillBounce())
    {
        EndPass();
        return;
    }

    const D3D12_RESOURCE_STATES idle = D3D12_RESOURCE_STATE_COMMON;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12Resource* history = m_mirror_history[Device.dwFrame % 2].Get();
    ID3D12Resource* exposure = RImplementation.Post.GetExposure();
    const D3D12_RESOURCE_BARRIER before[2] = { CHW12::GetTransition(m_seen.Get(), read, write),
        CHW12::GetTransition(exposure, idle, read) };
    const D3D12_RESOURCE_BARRIER between[3] = { CHW12::GetTransition(m_seen.Get(), write, read),
        CHW12::GetTransition(history, read, write), CHW12::GetTransition(m_mirror.Get(), read, write) };
    const D3D12_RESOURCE_BARRIER after[3] = { CHW12::GetTransition(history, write, read),
        CHW12::GetTransition(m_mirror.Get(), write, read), CHW12::GetTransition(exposure, read, idle) };
    SRays rays;
    FillRays(rays);
    rays.layer = IsMirrorEnabled() ? 1 : 0; // TRACED of mirror_rays.cs
    rays.extent[0] = m_width / 2;           // of the history of the bounce, the mirrors look into it
    rays.extent[1] = m_height / 2;
    HW12.BeginTime(CHW12::TIME_MIRROR);
    HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
    if (!m_flood_made.similar(m_flood_corner))
        Flood();
    HW12.pList->ResourceBarrier(2, before);
    HW12.pList->SetPipelineState(m_passes[PASS_MIRROR].Get());
    HW12.pList->Dispatch((m_width + 7) / 8, (m_height + 7) / 8, 1);
    HW12.pList->ResourceBarrier(3, between);
    HW12.pList->SetPipelineState(m_passes[PASS_MIRROR_GATHER].Get());
    HW12.pList->Dispatch((m_width + 7) / 8, (m_height + 7) / 8, 1);
    HW12.pList->ResourceBarrier(3, after);
    HW12.EndTime();
    EndPass();
}

void CRayTracer::Combine()
{
    PIX_EVENT(RAYS_COMBINE);
    if (!BeginPass())
        return;
    if (!FillBounce())
    {
        EndPass();
        return;
    }
    const D3D12_RESOURCE_STATES idle = D3D12_RESOURCE_STATE_COMMON;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12Resource* exposure = RImplementation.Post.GetExposure();
    ID3D12Resource* image = RImplementation.Post.GetImage();
    const D3D12_RESOURCE_BARRIER before[5] = {
        CHW12::GetTransition(m_albedo.Get(), idle, read),
        CHW12::GetTransition(m_position.Get(), idle, read),
        CHW12::GetTransition(m_light.Get(), idle, read),
        CHW12::GetTransition(exposure, idle, read),
        CHW12::GetTransition(image, idle, write),
    };
    const D3D12_RESOURCE_BARRIER after[5] = {
        CHW12::GetTransition(m_albedo.Get(), read, idle),
        CHW12::GetTransition(m_position.Get(), read, idle),
        CHW12::GetTransition(m_light.Get(), read, idle),
        CHW12::GetTransition(exposure, read, idle),
        CHW12::GetTransition(image, write, idle),
    };
    SRays rays;
    FillRays(rays);
    rays.layer = (m_lit_frame == Device.dwFrame ? 1 : 0) | (m_sun_frame == Device.dwFrame ? 2 : 0) |
        (m_history_frame == Device.dwFrame ? 4 : 0); // LAMPS, SUN and BOUNCE of combine.cs
    HW12.BeginTime(CHW12::TIME_COMBINE);
    HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
    HW12.pList->ResourceBarrier(5, before);
    HW12.pList->SetPipelineState(m_passes[PASS_COMBINE].Get());
    HW12.pList->Dispatch((m_width + 7) / 8, (m_height + 7) / 8, 1);
    HW12.pList->ResourceBarrier(5, after);
    HW12.EndTime();
    EndPass();
}

void CRayTracer::RenderAir()
{
    if (!IsAirEnabled())
        return;
    PIX_EVENT(RAYS_AIR);
    if (!BeginPass())
        return;
    if (!FillBounce())
    {
        EndPass();
        return;
    }

    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12Resource* history = m_air_history[Device.dwFrame % 2].Get();
    const D3D12_RESOURCE_BARRIER before = CHW12::GetTransition(m_air.Get(), read, write);
    const D3D12_RESOURCE_BARRIER between[2] = { CHW12::GetTransition(m_air.Get(), write, read),
        CHW12::GetTransition(history, read, write) };
    const D3D12_RESOURCE_BARRIER after = CHW12::GetTransition(history, write, read);
    SRays rays;
    FillRays(rays);
    rays.extent[0] = m_width / AIR;
    rays.extent[1] = m_height / AIR;
    HW12.BeginTime(CHW12::TIME_AIR);
    HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
    HW12.pList->ResourceBarrier(1, &before);
    HW12.pList->SetPipelineState(m_passes[PASS_AIR].Get());
    HW12.pList->Dispatch((rays.extent[0] + 7) / 8, (rays.extent[1] + 7) / 8, 1);
    HW12.pList->ResourceBarrier(2, between);
    HW12.pList->SetPipelineState(m_passes[PASS_AIR_GATHER].Get());
    HW12.pList->Dispatch((rays.extent[0] + 7) / 8, (rays.extent[1] + 7) / 8, 1);
    HW12.pList->ResourceBarrier(1, &after);
    HW12.EndTime();
    EndPass();
    m_air_frame = Device.dwFrame;
}

void CRayTracer::RenderSmoke()
{
    const CEnvironment& environment = g_pGamePersistent->Environment();
    if (!IsSmokeEnabled() ||
        !(m_has_smoke || RImplementation.Forward.HasMeshes() || environment.CurrentEnv.rain_density > 0.f))
        return;
    PIX_EVENT(RAYS_SMOKE);
    if (!BeginPass())
        return;
    if (!FillBounce())
    {
        EndPass();
        return;
    }

    const D3D12_RESOURCE_STATES idle = D3D12_RESOURCE_STATE_COMMON;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12Resource* history = m_smoke_history[Device.dwFrame % 2].Get();
    ID3D12Resource* exposure = RImplementation.Post.GetExposure();
    const D3D12_RESOURCE_BARRIER before[3] = { CHW12::GetTransition(history, read, write),
        CHW12::GetTransition(m_smoke.Get(), read, write), CHW12::GetTransition(exposure, idle, read) };
    const D3D12_RESOURCE_BARRIER after[3] = { CHW12::GetTransition(history, write, read),
        CHW12::GetTransition(m_smoke.Get(), write, read), CHW12::GetTransition(exposure, read, idle) };
    const D3D12_RESOURCE_DESC size = m_smoke->GetDesc();
    // a shot or a lightning is over before the frames that the smoke gathers could tell of it
    Fvector to_lightning;
    if (environment.eff_Thunderbolt->GetLightning(to_lightning))
        m_flash_time = Device.fTimeGlobal;
    const lamps& around = GetLampsAround();
    for (u32 i = 0; i < around.size(); ++i)
        if (around[i].first < 5.f && around[i].second->time_start > 0.f &&
            Device.fTimeGlobal < around[i].second->time_start + .1f)
            m_flash_time = Device.fTimeGlobal;
    SRays rays;
    FillRays(rays);
    rays.layer = (m_smoke_frame + 1 == Device.dwFrame ? 0 : 1) |
        (Device.fTimeGlobal < m_flash_time + .12f ? 2 : 0); // FRESH and FLASH of smoke_rays.cs
    HW12.BeginTime(CHW12::TIME_SMOKE);
    HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
    HW12.pList->ResourceBarrier(3, before);
    HW12.pList->SetPipelineState(m_passes[PASS_SMOKE].Get());
    HW12.pList->Dispatch((u32(size.Width) + 7) / 8, (size.Height + 7) / 8, 1);
    HW12.pList->ResourceBarrier(3, after);
    HW12.EndTime();
    EndPass();
    m_smoke_frame = Device.dwFrame;
}

Fvector CRayTracer::GetHorizon()
{
    const CEnvironment& environment = g_pGamePersistent->Environment();
    const u32 first = GetSky(environment.Current[0]->sky_texture_env_name);
    const u32 second = GetSky(environment.Current[1]->sky_texture_env_name);
    Fvector horizon = { 0.f, 0.f, 0.f };
    if (!m_horizons.empty())
        horizon.lerp(m_horizons[first], m_horizons[second], environment.CurrentEnv.weight);
    return horizon;
}

// The constants that the bounce and the mirrors share, once in a frame, and binds them with their textures.
bool CRayTracer::FillBounce()
{
    const bool is_first = m_bounce_frame != Device.dwFrame;
    if (!DoFillBounce())
        return false;
    if (!is_first)
        return true;
    const D3D12_RESOURCE_STATES idle = D3D12_RESOURCE_STATE_COMMON,
                                read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const D3D12_RESOURCE_BARRIER before[3] = { CHW12::GetTransition(m_albedo.Get(), idle, read),
        CHW12::GetTransition(m_position.Get(), idle, read), CHW12::GetTransition(m_surface.Get(), read, write) };
    const D3D12_RESOURCE_BARRIER after[3] = { CHW12::GetTransition(m_albedo.Get(), read, idle),
        CHW12::GetTransition(m_position.Get(), read, idle), CHW12::GetTransition(m_surface.Get(), write, read) };
    SRays rays;
    FillRays(rays);
    HW12.pList->SetComputeRoot32BitConstants(0, sizeof(rays) / 4, &rays, 0);
    HW12.pList->ResourceBarrier(3, before);
    HW12.pList->SetPipelineState(m_passes[PASS_SURFACES].Get());
    HW12.pList->Dispatch((m_width + 7) / 8, (m_height + 7) / 8, 1);
    HW12.pList->ResourceBarrier(3, after);
    return true;
}

bool CRayTracer::DoFillBounce()
{
    SFrame& frame = m_frames[HW12.GetFrame()];
    D3D12_GPU_DESCRIPTOR_HANDLE views = m_descriptors->GetGPUDescriptorHandleForHeapStart();
    views.ptr += (VIEWS + BOUNCE_VIEWS * (Device.dwFrame % 2)) *
        HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pList->SetComputeRootDescriptorTable(8, views);
    if (m_bounce_frame == Device.dwFrame)
    {
        HW12.pList->SetComputeRootConstantBufferView(6, frame.bounce->GetGPUVirtualAddress());
        return true;
    }

    const CEnvironment& environment = g_pGamePersistent->Environment();
    const CEnvDescriptorMixer& env = environment.CurrentEnv;
    const light& sun = *static_cast<light*>(RImplementation.Lights.sun._get());
    SBounce bounce;
    ZeroMemory(&bounce, sizeof(bounce));
    bounce.previous =
        RImplementation.Post.GetJittered(m_history_view); // as this frame: what does not move keeps its pixel
    bounce.eye_previous = m_history_eye;
    bounce.frame = Device.dwFrame;
    bounce.is_fresh = m_history_frame + 1 != Device.dwFrame;
    bounce.has_motion = RImplementation.Deferred.HasMotion();
    bounce.to_sun.invert(sun.direction).normalize();
    bounce.sun_color.set(sun.color.r, sun.color.g, sun.color.b)
        .mul(1.65f); // the rays bring more light into the shade than R4 has there: the sun keeps its distance
    // the weathers make the light of the sky warm and strong, for R4 it is most of the light there is. Under the rays
    // the shade would be as bright and as red as the sun beside it: while that shines the sky gets half of it (it is
    // squared twice), and more of its own colour, in the rain all
    const Fvector hemi = { env.hemi_color.x, env.hemi_color.y, env.hemi_color.z };
    const float grey = (hemi.x + hemi.y + hemi.z) / 3.f;
    const float sunny = _min(_max(env.sun_color.x, _max(env.sun_color.y, env.sun_color.z)) * 1.3f, 1.f);
    bounce.sky_color.lerp(hemi, Fvector().set(grey, grey, grey), _max(.6f, _min(env.rain_density * 3.f, 1.f)))
        .mul(4.f * ps_r2_sun_lumscale_hemi * (1.f - .16f * sunny)); // env_color of phase_combine
    bounce.sky_weight = env.weight;
    bounce.ground.set(env.fog_color).mul(0.5f);
    bounce.lumscale = ps_r5_bounce_lumscale;
    float rest[2]; // quarters turn the picture, the rest turns the box: RenderSky
    for (u32 i = 0; i < 2; ++i)
    {
        const CEnvDescriptor& weather = *environment.Current[i];
        const int quarters = iFloor(weather.sky_rotation / PI_DIV_2 + 0.5f);
        rest[i] = weather.sky_rotation - PI_DIV_2 * quarters;
        bounce.sky[i] = weather.sky_texture_env_name.size() ? GetSky(weather.sky_texture_env_name) : 0;
        bounce.sky[2 + i] = u32(quarters) & 3;
        bounce.sky_large[i] = weather.sky_texture_name.size() ? GetSky(weather.sky_texture_name) : 0;
        bounce.clouds[i] =
            weather.clouds_texture_name.size() ? LoadColor(weather.clouds_texture_name, HW12.GetTemporary()) : 0;
    }
    bounce.sky_turn = rest[0] + (rest[1] - rest[0]) * env.weight;
    bounce.clouds_turn = env.clouds_rotation;
    bounce.horizon = GetHorizon();
    bounce.clouds_color = env.clouds_color;
    const CWind& wind = RImplementation.Wind;
    bounce.clouds_way = wind.GetTravelled();
    bounce.cloud_shade = ps_r5_cloud_shade;
    bounce.cloud_cover =
        _min(0.15f + 0.4f * wind.GetStrength() + env.rain_density, 1.f); // a storm brings more of them
    bounce.fog.set(env.fog_color);
    bounce.fog_near = env.fog_near;
    bounce.fog_far = env.fog_far;
    bounce.ambient.set(env.ambient).mul(2.f * ps_r2_sun_lumscale_amb); // L_ambient of phase_combine
    bounce.sky_view.set(env.sky_color).mul(0.66f);                     // sky2.vs and sky2.ps
    bounce.time = Device.fTimeGlobal;
    bounce.rain = _min(env.rain_density * 3.f, 1.f);
    bounce.wind.set(wind.GetDirection().x, wind.GetDirection().z, wind.GetStrength(), 0.f);
    m_wetness += (env.rain_density > .05f ? 1.f / 30.f : -1.f / 240.f) * Device.fTimeDelta;
    clamp(m_wetness, 0.f, 1.f);
    bounce.wetness = m_wetness;
    // the map of the water goes with the eye, in large steps
    const float half = float(FLOOD_SIZE) * FLOOD_STEP / 2.f;
    const Fvector2 centre = { m_flood_corner.x + half, m_flood_corner.y + half };
    if (bounce.wetness > 0.f &&
        _max(_abs(centre.x - Device.vCameraPosition.x), _abs(centre.y - Device.vCameraPosition.z)) > 8.f)
        m_flood_corner.set(floorf(Device.vCameraPosition.x / FLOOD_STEP - FLOOD_SIZE / 2) * FLOOD_STEP,
            floorf(Device.vCameraPosition.z / FLOOD_STEP - FLOOD_SIZE / 2) * FLOOD_STEP);
    bounce.flood_corner = m_flood_corner;
    bounce.is_lightning = environment.eff_Thunderbolt->GetLightning(bounce.to_lightning) ? 1.f : 0.f;
    bounce.to_lightning.sub(Device.vCameraPosition).normalize_safe();
    bounce.haze =
        // where the fog of the weather is near, the air is thick
        1.05f * ps_r5_air_haze * (1.f + 4.f * env.m_fSunShaftsIntensity) / _max(env.fog_far, 10.f);
    bounce.gloss_factor = ps_r2_gloss_factor / 4.f; // the other renderers begin with 4, for the rays that is 1
    for (u32 i = 0; i < MAX_MODELS && i < m_rigid_surfaces.size() + m_bent_surfaces.size(); ++i)
        bounce.models[i] =
            i < m_rigid_surfaces.size() ? m_rigid_surfaces[i] : m_bent_surfaces[i - m_rigid_surfaces.size()];
    GetLamps(bounce);
    GetPuffs(bounce);

    if (!HW12.FillUpload(&bounce, sizeof(bounce), HW12.GetTemporary(), frame.bounce))
        return false;
    HW12.pList->SetComputeRootConstantBufferView(6, frame.bounce->GetGPUVirtualAddress());
    m_bounce_frame = Device.dwFrame;
    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
