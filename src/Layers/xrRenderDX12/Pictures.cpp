#include "stdafx.h"
#include "Pictures.h"
#include "Film.h"
#include "TextureFile.h"

namespace xray::render::RENDER_NAMESPACE
{
CPictures::CPictures()
{
    m_first = 0;
    m_room = 0;
}

void CPictures::Create(ID3D12DescriptorHeap* heap, u32 first, u32 room)
{
    m_heap = heap;
    m_first = first;
    m_room = room;
}

// The game writes these files anew under the same name.
u32 CPictures::GetAge(const shared_str& name)
{
    string_path path;
    return !FS.exist(path, "$game_textures$", name.c_str(), ".dds") &&
        FS.exist(path, "$game_saves$", name.c_str(), ".dds") ?
        FS.get_file_age(path) :
        0;
}

bool CPictures::IsLoaded(const shared_str& name) const
{
    const xr_map<shared_str, STexture>::const_iterator known = m_textures.find(name);
    return known != m_textures.end() && (!known->second.age || known->second.age == GetAge(name));
}

void CPictures::Load(const shared_str& name)
{
    if (IsLoaded(name))
        return;

    STexture& texture = m_textures[name];
    texture = { u32(-1), GetAge(name), CFilm::Find(name) };
    CTextureFile file;
    CHW12::ComPtr<ID3D12Resource> picture;
    if (texture.film)
        picture = texture.film->GetFilm()->Update();
    else if (file.Open(name, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION))
        HW12.CreateTexture(file.levels, file.count, 1, HW12.GetTemporary(), picture);
    if (!picture || m_pictures.size() == m_room)
    {
        Msg("! DX12: the texture %s cannot be read", name.c_str());
        return;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_heap->GetCPUDescriptorHandleForHeapStart();
    descriptor.ptr += (m_first + m_pictures.size()) *
        HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    HW12.pDevice->CreateShaderResourceView(picture.Get(), nullptr, descriptor);
    texture.number = u32(m_pictures.size());
    m_pictures.push_back(picture);
}

u32 CPictures::Get(const shared_str& name)
{
    Load(name);
    const STexture& texture = m_textures[name];
    if (texture.film)
        texture.film->GetFilm()->Update();
    return texture.number;
}

u64 CPictures::GetSize() const
{
    u64 size = 0;
    for (u32 i = 0; i < m_pictures.size(); ++i)
    {
        const D3D12_RESOURCE_DESC desc = m_pictures[i]->GetDesc();
        size += HW12.pDevice->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    }
    return size;
}
} // namespace xray::render::RENDER_NAMESPACE
