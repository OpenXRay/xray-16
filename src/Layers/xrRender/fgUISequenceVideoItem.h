#pragma once

#include "Include/xrRender/UISequenceVideoItem.h"
#include "Layers/xrRender/SH_Texture.h"

namespace xray::render::fg
{
class fgUISequenceVideoItem : public IUISequenceVideoItem
{
public:
    fgUISequenceVideoItem();
    virtual void Copy(IUISequenceVideoItem& _in);

    virtual bool HasTexture();
    virtual void CaptureTexture();
    virtual void ResetTexture();
    virtual BOOL video_IsPlaying();
    virtual void video_Sync(u32 _time);
    virtual void video_Play(BOOL looped, u32 _time = 0xFFFFFFFF);
    virtual void video_Stop();
private:
    ref_texture m_texture;
};
}
