#pragma once

#include "Include/xrRender/FontRender.h"
#include "Layers/xrRender/fgUIShader.h"
#include "xrEngine/GameFont.h"

namespace xray::render::fg
{
class FGFontRender : public IFontRender
{
public:
    FGFontRender() = default;
    ~FGFontRender() override = default;

    void Initialize(cpcstr cShader, cpcstr cTexture) override;
    void OnRender(CGameFont& owner) override;

private:
    bool EnsureShaderReady();

    fgUIShader m_shader;
    Fvector2   m_textureSize{ 0.f, 0.f };
    bool       m_invertAlpha = false;
    bool       m_formatResolved = false;
};
}
