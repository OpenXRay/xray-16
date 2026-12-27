#include "stdafx.h"
#include "fgFontRender.h"
#include "Layers/xrRender/fgUIRender.h"
#include "Layers/xrRender/r_FrameGraphRenderer.h"
#include "xrCore/Text/StringConversion.hpp"
#include "xrEngine/xr_level_controller.h"

extern ENGINE_API Fvector2 g_current_font_scale;

namespace xray::render::fg
{
namespace
{
    constexpr u32 kMaxChunkQuads = 1024;

    void ExpandActionTokens(pcstr src, string1024& dst)
    {
        size_t out = 0;
        const size_t cap = sizeof(dst) - 1;
        for (size_t i = 0; src[i] != '\0' && out < cap; ++i)
        {
            if (src[i] == GAME_ACTION_MARK && src[i + 1] != '\0')
            {
                const EGameActions actionId = static_cast<EGameActions>(static_cast<u8>(src[++i]));
                cpcstr binding = GetActionBinding(actionId);
                for (size_t k = 0; binding && binding[k] != '\0' && out < cap; ++k)
                    dst[out++] = binding[k];
            }
            else
            {
                dst[out++] = src[i];
            }
        }
        dst[out] = '\0';
    }
}

void FGFontRender::Initialize(cpcstr cShader, cpcstr cTexture)
{
    m_textureSize.set(0.f, 0.f);
    m_formatResolved = false;
    m_invertAlpha = (cShader && strstr(cShader, "font2") != nullptr);
    m_shader.destroy();

    if (!cTexture)
        return;

    m_shader.create((cShader && cShader[0]) ? cShader : "hud\\font", cTexture);
    EnsureShaderReady();
}

bool FGFontRender::EnsureShaderReady()
{
    if (!m_shader.inited())
        return false;
    if (m_formatResolved)
        return true;

    if (!m_shader.GetBaseTextureResolution(m_textureSize))
        return false;

    u32 fontFlags = UI_FLAG_FONT_R;
    if (CTexture* tex = m_shader.GetBaseTexture())
    {
        if (nvrhi::ITexture* native = tex->surface_get_native())
        {
            const nvrhi::Format fmt = native->getDesc().format;
            if (fmt != nvrhi::Format::R8_UNORM && fmt != nvrhi::Format::R8_SNORM && fmt != nvrhi::Format::R8_UINT)
                fontFlags = UI_FLAG_FONT_A;
        }
    }
    if (m_invertAlpha)
        fontFlags |= UI_FLAG_FONT_INV_A;

    m_shader.m_extraFlags = (m_shader.m_extraFlags & ~(UI_FLAG_FONT_R | UI_FLAG_FONT_A | UI_FLAG_FONT_INV_A)) | fontFlags;
    m_shader.m_blendMode = UIBlendMode::AlphaBlend;
    m_shader.m_clamp = true;
    m_formatResolved = true;
    return true;
}

void FGFontRender::OnRender(CGameFont& owner)
{
    if (owner.strings.empty())
        return;

    auto* fgRenderer = static_cast<FrameGraphRenderer*>(GEnv.Render);
    FGUIRender* uiRender = fgRenderer ? fgRenderer->GetUIRender() : nullptr;
    if (!uiRender || !EnsureShaderReady())
    {
        owner.strings.clear();
        return;
    }

    if (!(owner.uFlags & CGameFont::fsValid) && m_textureSize.x > 0.f)
    {
        owner.vTS.set(int(m_textureSize.x), int(m_textureSize.y));
        owner.fTCHeight = owner.fHeight / m_textureSize.y;
        owner.uFlags |= CGameFont::fsValid;
    }

    IUIShader* prevShader = uiRender->GetCurrentUIShader();
    const int prevAlphaRef = uiRender->GetCurrentAlphaRef();

    uiRender->SetShader(m_shader);
    uiRender->SetAlphaRef(0);

    u32 chunkQuads = 0;
    auto beginChunk = [&]() {
        if (chunkQuads == 0)
            uiRender->StartPrimitive(kMaxChunkQuads * 6, IUIRender::ptTriList, IUIRender::pttTL);
    };
    auto flushChunk = [&]() {
        if (chunkQuads > 0)
        {
            uiRender->FlushPrimitive();
            chunkQuads = 0;
        }
    };

    const bool isMB = owner.IsMultibyte();
    string1024 expanded;

    for (const auto& str : owner.strings)
    {
        ExpandActionTokens(str.string, expanded);

        xr_wide_char wsStr[MAX_MB_CHARS];
        const u16 len = isMB
            ? mbhMulti2Wide(wsStr, nullptr, MAX_MB_CHARS, expanded)
            : u16(xr_strlen(expanded));
        if (len == 0)
            continue;

        const float strScale = owner.fHeight > 0.f ? (str.height / owner.fHeight) : 1.f;
        const float scaleX = strScale * g_current_font_scale.x;

        float X = float(iFloor(str.x));
        float Y = float(iFloor(str.y));
        const float S = str.height * g_current_font_scale.y;
        float Y2 = Y + S;

        if (str.align)
        {
            const float prevHeight = owner.fCurrentHeight;
            owner.fCurrentHeight = str.height;
            const float fSize = isMB ? owner.SizeOf_(wsStr) : owner.SizeOf_(expanded);
            owner.fCurrentHeight = prevHeight;

            switch (str.align)
            {
            case CGameFont::alCenter: X -= iFloor(fSize * 0.5f * g_current_font_scale.x); break;
            case CGameFont::alRight:  X -= iFloor(fSize * g_current_font_scale.x); break;
            default: break;
            }
        }

        const u32 clr = str.c;
        u32 clr2 = clr;
        if (owner.uFlags & CGameFont::fsGradient)
            clr2 = color_rgba(color_get_R(clr) / 2, color_get_G(clr) / 2, color_get_B(clr) / 2, color_get_A(clr));

        X  -= 0.5f;
        Y  -= 0.5f;
        Y2 -= 0.5f;

        for (u16 j = 0; j < len; ++j)
        {
            const u16 wc = isMB ? wsStr[1 + j] : u16(u8(expanded[j]));
            const Fvector charTC = owner.GetCharTC(wc);
            const float scw = charTC.z * scaleX;

            if (!fis_zero(charTC.z))
            {
                if (chunkQuads >= kMaxChunkQuads)
                    flushChunk();
                beginChunk();

                const float fTCWidth = charTC.z / owner.vTS.x;
                const float tu = charTC.x / owner.vTS.x;
                const float tv = charTC.y / owner.vTS.y;
                const float tv2 = tv + owner.fTCHeight;
                const float tu2 = tu + fTCWidth;

                uiRender->PushPoint(X,       Y2, 0.f, clr2, tu,  tv2);
                uiRender->PushPoint(X,       Y,  0.f, clr,  tu,  tv);
                uiRender->PushPoint(X + scw, Y2, 0.f, clr2, tu2, tv2);

                uiRender->PushPoint(X,       Y,  0.f, clr,  tu,  tv);
                uiRender->PushPoint(X + scw, Y,  0.f, clr,  tu2, tv);
                uiRender->PushPoint(X + scw, Y2, 0.f, clr2, tu2, tv2);
                ++chunkQuads;
            }

            if (isMB)
            {
                float adv = charTC.z - 2.f;
                if (IsNeedSpaceCharacter(wsStr[1 + j]))
                    adv += owner.fXStep;
                X += adv * scaleX * owner.vInterval.x;
            }
            else
            {
                X += scw * owner.vInterval.x;
            }
        }
    }

    flushChunk();
    if (prevShader)
        uiRender->SetShader(*prevShader);
    uiRender->SetAlphaRef(prevAlphaRef);
    owner.strings.clear();
}
}
