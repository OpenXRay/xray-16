#include "stdafx.h"
#include "fgUISequenceVideoItem.h"
#include "fgUIRender.h"
#include "fgUIShader.h"
#include "r_FrameGraphRenderer.h"
#include "ResourceManager/TextureManager.h"

namespace xray::render::fg
{
namespace
{
resources::TextureManager* ResolveVideoTexture(const ref_texture& texture, TextureHandle& outHandle)
{
    if (!texture || !texture->managed_handle().IsValid())
        return nullptr;
    outHandle = texture->managed_handle();
    return resources::GetActiveTextureManager();
}
}

fgUISequenceVideoItem::fgUISequenceVideoItem()
    : m_texture(nullptr)
{
}

void fgUISequenceVideoItem::Copy(IUISequenceVideoItem& _in)
{
    m_texture = static_cast<fgUISequenceVideoItem&>(_in).m_texture;
}

bool fgUISequenceVideoItem::HasTexture()
{
    return m_texture != nullptr && m_texture->managed_handle().IsValid();
}

void fgUISequenceVideoItem::CaptureTexture()
{
    FGUIRender* uiRender = RImplementation.GetUIRender();
    IUIShader* currentShader = uiRender ? uiRender->GetCurrentUIShader() : nullptr;
    if (!currentShader)
        return;

    auto* uiShader = static_cast<fgUIShader*>(currentShader);
    if (!uiShader->IsAlive())
        return;

    CTexture* baseTex = uiShader->GetBaseTexture();
    if (!baseTex)
        return;

    if (!baseTex->flags.bLoaded)
        baseTex->Load();

    m_texture = baseTex;
}

void fgUISequenceVideoItem::ResetTexture()
{
    video_Stop();
    m_texture = nullptr;
}

BOOL fgUISequenceVideoItem::video_IsPlaying()
{
    TextureHandle handle;
    if (auto* textures = ResolveVideoTexture(m_texture, handle))
        return textures->IsVideoPlaying(handle) ? TRUE : FALSE;
    return FALSE;
}

void fgUISequenceVideoItem::video_Sync(u32 _time)
{
    TextureHandle handle;
    if (auto* textures = ResolveVideoTexture(m_texture, handle))
        textures->VideoSync(handle, _time);
}

void fgUISequenceVideoItem::video_Play(BOOL looped, u32 _time)
{
    TextureHandle handle;
    if (auto* textures = ResolveVideoTexture(m_texture, handle))
        textures->VideoPlay(handle, looped != FALSE, _time);
}

void fgUISequenceVideoItem::video_Stop()
{
    TextureHandle handle;
    if (auto* textures = ResolveVideoTexture(m_texture, handle))
        textures->VideoStop(handle);
}

}
