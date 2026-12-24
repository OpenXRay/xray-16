#include "stdafx.h"
#pragma hdrstop

#include "Film.h"
#include "Layers/xrRender/ResourceManager.h"

#include "xrEngine/tntQAVI.h"
#include "xrEngine/xrTheora_Surface.h"

namespace xray::render::RENDER_NAMESPACE
{
// CTexture of R5, instead of dx11SH_Texture.cpp: the name of a picture and what the game asks about it. The picture
// itself is loaded by CTextureFile for whoever draws it, and if something plays there, CFilm has it.

void resptrcode_texture::create(LPCSTR _name)
{
    _set(RImplementation.Resources->_CreateTexture(_name));
}

// Most textures are never asked for their size, so it is read when somebody does: desc_valid() is false until then.
static ID3DBaseTexture* const SIZE_UNKNOWN = reinterpret_cast<ID3DBaseTexture*>(1);

CTexture::CTexture()
{
    pAVI = nullptr;
    pTheora = nullptr;
    m_play_time = u32(-1);
    m_material = 1.0f;
    ZeroMemory(&flags, sizeof(flags));
    m_width = 0;
    m_height = 0;
    desc_cache = nullptr;
    bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_load);
}

CTexture::~CTexture()
{
    Unload();

    // release external reference
    RImplementation.Resources->_DeleteTexture(this);
}

// There is no surface of D3D11 behind any texture.
void CTexture::surface_set(ID3DBaseTexture* /*surf*/) {}

ID3DBaseTexture* CTexture::surface_get() const
{
    return nullptr;
}

void CTexture::set_slice(int slice)
{
    curr_slice = slice;
}

void CTexture::PostLoad()
{
    bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_normal);
}

void CTexture::apply_load(CBackend& cmd_list, u32 stage)
{
    if (!flags.bLoaded)
        Load();
    PostLoad();
    bind(cmd_list, stage);
}

void CTexture::apply_normal(CBackend& /*cmd_list*/, u32 /*stage*/) const {}

void CTexture::Preload()
{
    m_bumpmap = RImplementation.Resources->m_textures_description.GetBumpName(cName);
    m_material = RImplementation.Resources->m_textures_description.GetMaterial(cName);
}

void CTexture::Load()
{
    if (flags.bLoaded)
        return;
    flags.bLoaded = true;
    if (0 == xr_stricmp(cName.c_str(), "$null"))
        return;
    if (0 == strncmp(cName.c_str(), "$user$", sizeof("$user$") - 1))
    {
        flags.bUser = true;
        return;
    }

    Preload();

    string_path fn;
    if (FS.exist(fn, "$game_textures$", cName.c_str(), ".ogm"))
    {
        pTheora = xr_new<CTheoraSurface>();
        if (!pTheora->Load(fn))
        {
            xr_delete(pTheora);
            FATAL("Can't open video stream");
        }
        m_play_time = u32(-1);
        pTheora->Play(TRUE, Device.dwTimeContinual);
        m_width = pTheora->Width(false);
        m_height = pTheora->Height(false);
        flags.MemoryUsage = pTheora->Width(true) * pTheora->Height(true) * 4;
        pFilm = xr_new<CFilm>(*this);
    }
    else if (FS.exist(fn, "$game_textures$", cName.c_str(), ".avi"))
    {
        pAVI = xr_new<CAviPlayerCustom>();
        if (!pAVI->Load(fn))
        {
            xr_delete(pAVI);
            FATAL("Can't open video stream");
        }
        m_width = pAVI->m_dwWidth;
        m_height = pAVI->m_dwHeight;
        flags.MemoryUsage = pAVI->m_dwWidth * pAVI->m_dwHeight * 4;
        pFilm = xr_new<CFilm>(*this);
    }
    else if (FS.exist(fn, "$game_textures$", cName.c_str(), ".seq"))
    {
        // how many in a second, with "cycled" before it if they go there and back; then their names
        string256 line;
        u32 memory = 0;
        IReader* reader = FS.r_open(fn);
        reader->r_string(line, sizeof(line));
        flags.seqCycles = !xr_stricmp(line, "cycled");
        if (flags.seqCycles)
            reader->r_string(line, sizeof(line));
        seqMSPF = 1000 / _max(atoi(line), 1);
        pFilm = xr_new<CFilm>(*this);
        while (!reader->eof())
        {
            reader->r_string(line, sizeof(line));
            _Trim(line);
            if (!line[0])
                continue;
            pFilm->AddPicture(line);
            const bool is_first = !memory;
            memory += RImplementation.texture_find(line, fn);
            if (is_first)
                RImplementation.texture_size(fn, m_width, m_height);
        }
        FS.r_close(reader);
        flags.MemoryUsage = memory;
    }
    else
    {
        flags.MemoryUsage = RImplementation.texture_find(cName.c_str(), fn);
        desc_cache = SIZE_UNKNOWN;
    }
}

void CTexture::Unload()
{
    flags.bLoaded = false;
    flags.MemoryUsage = 0;
    m_width = 0;
    m_height = 0;
    desc_cache = nullptr;
    xr_delete(pFilm);
    xr_delete(pAVI);
    xr_delete(pTheora);

    bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_load);
}

void CTexture::desc_update()
{
    desc_cache = nullptr;
    string_path fn;
    RImplementation.texture_find(cName.c_str(), fn);
    RImplementation.texture_size(fn, m_width, m_height);
}

void CTexture::video_Play(BOOL looped, u32 _time)
{
    if (pTheora)
        pTheora->Play(looped, (_time != 0xFFFFFFFF) ? (m_play_time = _time) : Device.dwTimeContinual);
}

void CTexture::video_Pause(BOOL state) const
{
    if (pTheora)
        pTheora->Pause(state);
}

void CTexture::video_Stop() const
{
    if (pTheora)
        pTheora->Stop();
}

BOOL CTexture::video_IsPlaying() const
{
    return pTheora ? pTheora->IsPlaying() : FALSE;
}
} // namespace xray::render::RENDER_NAMESPACE
