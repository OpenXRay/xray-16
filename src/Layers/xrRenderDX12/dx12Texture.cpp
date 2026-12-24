#include "stdafx.h"

#include <DirectXTex.h>

// Instead of dx11Texture.cpp: CTextureFile loads the pictures for DX12, here the engine only learns about them.
namespace xray::render::RENDER_NAMESPACE
{
void fix_texture_name(pstr fn)
{
    pstr _ext = strext(fn);
    if (_ext && (!xr_stricmp(_ext, ".tga") || !xr_stricmp(_ext, ".dds") || !xr_stricmp(_ext, ".bmp") ||
        !xr_stricmp(_ext, ".ogm")))
    {
        *_ext = 0;
    }
}

int get_texture_load_lod(LPCSTR fn)
{
    // "reduce_lod_texture_list" of system.ltx names those that may lose their finest level first
    bool is_reduced = false;
    for (const auto& item : pSettings->r_section("reduce_lod_texture_list").Data)
        is_reduced = is_reduced || strstr(fn, item.first.c_str());

    if (is_reduced)
        return psTextureLOD < 1 ? 0 : psTextureLOD < 3 ? 1 : 2;
    return psTextureLOD < 2 ? 0 : psTextureLOD < 4 ? 1 : 2;
}

u32 CRender::texture_find(pcstr fname, string_path& path)
{
    string_path name;
    xr_strcpy(name, fname);
    fix_texture_name(name);

    // what the level and the saved games have goes before those of the game, and what is missing gets a stand-in
    bool is_found = false;
    for (cpcstr folder : { "$level$", "$game_saves$", "$game_textures$" })
        is_found = is_found || FS.exist(path, folder, name, ".dds");
    if (!is_found)
    {
        const bool is_bump = strstr(name, "_bump");
        Msg(is_bump ? "! Fallback to default bump map: %s" : "! Can't find texture '%s'", name);
        cpcstr stand_in = !is_bump ? "ed\\ed_not_existing_texture" :
            strstr(name, "_bump#") ? "ed\\ed_dummy_bump#" :
                                     "ed\\ed_dummy_bump";
        is_found = FS.exist(path, "$game_textures$", stand_in, ".dds");
    }
    const CLocatorAPI::file* file = is_found ? FS.GetFileDesc(path) : nullptr;
    if (!file)
        return 0;
    // each level has four times as much as the next one, and all that follow together a third of it
    return file->size_real >> (get_texture_load_lod(path) * 2);
}

void CRender::texture_size(pcstr path, u32& width, u32& height)
{
    width = 0;
    height = 0;
    IReader* S = path[0] ? FS.r_open(path) : nullptr;
    if (!S)
        return;
    DirectX::TexMetadata IMG;
    if (SUCCEEDED(DirectX::GetMetadataFromDDSMemory(
            static_cast<const u8*>(S->pointer()), S->length(), DirectX::DDS_FLAGS_PERMISSIVE, IMG)))
    {
        const int lod = IMG.IsCubemap() ? 0 : _min(get_texture_load_lod(path), int(IMG.mipLevels) - 1);
        width = _max(u32(IMG.width) >> lod, 1u);
        height = _max(u32(IMG.height) >> lod, 1u);
    }
    FS.r_close(S);
}
} // namespace xray::render::RENDER_NAMESPACE
