#include "stdafx.h"
#include "Layers/xrRender/fgUIShader.h"
#include "Layers/xrRender/xrRender_console.h"
#include "Layers/xrRender/FrameGraph/ShaderCache.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/ResourceManager/TextureManager.h"
#include "Layers/xrRender/Blender_CLSID.h"
#include "Layers/xrRender/blenders/Blender_Screen_SET.h"
#include "Layers/xrRender/blenders/Blender_Particle.h"
#include "xrEngine/IRenderBackend.h"
#include <algorithm>
#include <cctype>

namespace xray::render::fg
{
namespace
{
xr_shared_ptr<const framegraph::ExtractedReflection> ShareReflection(framegraph::ExtractedReflection*& reflection)
{
    if (!reflection)
        return {};
    xr_shared_ptr<const framegraph::ExtractedReflection> shared(reflection, xr_custom_deleter<framegraph::ExtractedReflection>());
    reflection = nullptr;
    return shared;
}

UIBlendMode ScreenSetTokenToUIBlend(u32 tokenID)
{
    switch (tokenID)
    {
    case 0: // SET
    case 7: // SET (2r)
        return UIBlendMode::Opaque;
    case 1: // BLEND
    case 8: // BLEND (2r)
    case 9: // BLEND (4r)
        return UIBlendMode::AlphaBlend;
    case 2: // ADD
        return UIBlendMode::Additive;
    case 3: // MUL
        return UIBlendMode::Multiply;
    case 4: // MUL_2X
    case 6: // MUL_2X (B^D)
        return UIBlendMode::Multiply2X;
    case 5: // ALPHA-ADD
        return UIBlendMode::AlphaAdd;
    default:
        return UIBlendMode::AlphaBlend;
    }
}

void ResolveUIShaderState(LPCSTR sh, UIBlendMode& outBlend, u8& outAlphaRef, bool& outClamp, u32& outFlags)
{
    outBlend = UIBlendMode::AlphaBlend;
    outAlphaRef = 0;
    outClamp = true;
    outFlags = 0;

    if (!sh || !sh[0])
        return;

    xr_string lower(sh);
    for (char& c : lower)
    {
        if (c == '\\')
            c = '/';
        else
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    if (lower == "hud/p3d")
        outFlags |= UI_FLAG_NO_VTX_COLOR;

    if (RImplementation.Resources)
    {
        if (IBlender* B = RImplementation.Resources->_FindBlender(sh))
        {
            const CLASS_ID cls = B->getDescription().CLS;
            if (cls == B_SCREEN_SET)
            {
                auto* b = static_cast<CBlender_Screen_SET*>(B);
                outBlend = ScreenSetTokenToUIBlend(b->oBlend.IDselected);
                outAlphaRef = static_cast<u8>(std::clamp<int>(b->oAREF.value, 0, 255));
                outClamp = (b->oClamp.value != 0);
                if (b->oBlend.IDselected == 7 || b->oBlend.IDselected == 8)
                    outFlags |= UI_FLAG_MUL_2X;
                else if (b->oBlend.IDselected == 9)
                    outFlags |= UI_FLAG_MUL_4X;
                return;
            }
            if (cls == B_PARTICLE)
            {
                auto* b = static_cast<CBlender_Particle*>(B);
                outBlend = ScreenSetTokenToUIBlend(b->oBlend.IDselected);
                outAlphaRef = static_cast<u8>(std::clamp<int>(b->oAREF.value, 0, 255));
                outClamp = (b->oClamp.value != 0);
                if (b->oBlend.IDselected == 7 || b->oBlend.IDselected == 8)
                    outFlags |= UI_FLAG_MUL_2X;
                else if (b->oBlend.IDselected == 9)
                    outFlags |= UI_FLAG_MUL_4X;
                return;
            }

            CResourceManager::BlenderProperties props;
            if (RImplementation.Resources->GetBlenderProperties(sh, props))
            {
                switch (props.blendMode)
                {
                case CResourceManager::BlendMode::Opaque:
                case CResourceManager::BlendMode::AlphaTest:
                    outBlend = UIBlendMode::Opaque;
                    break;
                case CResourceManager::BlendMode::AlphaBlend:
                    outBlend = UIBlendMode::AlphaBlend;
                    break;
                case CResourceManager::BlendMode::Additive:
                    outBlend = UIBlendMode::AlphaAdd;
                    break;
                case CResourceManager::BlendMode::Multiply:
                    outBlend = UIBlendMode::Multiply;
                    break;
                case CResourceManager::BlendMode::Multiply2X:
                    outBlend = UIBlendMode::Multiply2X;
                    break;
                }
                outAlphaRef = static_cast<u8>(std::clamp<u32>(props.alphaRef, 0u, 255u));
                return;
            }
        }
    }

    if (lower.find("fog_of_war") != xr_string::npos || lower.find("screen_noise") != xr_string::npos)
        outClamp = false;

    if (lower == "set" || (lower.size() > 4 && lower.compare(lower.size() - 4, 4, "/set") == 0))
    {
        outBlend = UIBlendMode::Opaque;
    }
    else if (lower == "seta" || (lower.size() > 5 && lower.compare(lower.size() - 5, 5, "/seta") == 0))
    {
        outBlend = UIBlendMode::Opaque;
        outFlags |= UI_FLAG_MUL_2X;
    }
    else if (lower.find("add-alpha") != xr_string::npos || lower.find("reddotsight") != xr_string::npos || lower.find("bullet_tracer") != xr_string::npos)
    {
        outBlend = UIBlendMode::AlphaAdd;
    }
    else if (lower == "add" || (lower.size() > 4 && lower.compare(lower.size() - 4, 4, "/add") == 0))
    {
        outBlend = UIBlendMode::Additive;
    }
    else if (lower.find("mul_2x") != xr_string::npos)
    {
        outBlend = UIBlendMode::Multiply2X;
    }
    else if (lower == "mul" || (lower.size() > 4 && lower.compare(lower.size() - 4, 4, "/mul") == 0))
    {
        outBlend = UIBlendMode::Multiply;
    }
}
}

fgUIShader::~fgUIShader()
{
    destroy();
    m_aliveSentinel = DEAD_SENTINEL;
}

void fgUIShader::Copy(IUIShader& _in)
{
    auto& source = static_cast<fgUIShader&>(_in);
    if (&source == this)
        return;

    destroy();
    m_vsHandle = source.m_vsHandle;
    m_psHandle = source.m_psHandle;
    m_vsReflection = source.m_vsReflection;
    m_psReflection = source.m_psReflection;
    m_baseTexture = source.m_baseTexture;
    m_blendMode = source.m_blendMode;
    m_defaultAlphaRef = source.m_defaultAlphaRef;
    m_clamp = source.m_clamp;
    m_extraFlags = source.m_extraFlags;
}

void fgUIShader::create(LPCSTR sh, LPCSTR tex)
{
    auto* shaderLoader = RImplementation.GetShaderLoader();
    if (!shaderLoader)
    {
        Msg("! [fgUIShader] ShaderLoader is NULL for shader: %s", sh);
        destroy();
        return;
    }

    ref_texture texture;
    if (tex)
    {
        bool prevDeferredLoad = RImplementation.Resources->bDeferredLoad;
        RImplementation.Resources->bDeferredLoad = true;
        texture.create(tex);
        RImplementation.Resources->bDeferredLoad = prevDeferredLoad;
    }

    UIBlendMode blendMode = UIBlendMode::AlphaBlend;
    u8 defaultAlphaRef = 0;
    bool clamp = true;
    u32 extraFlags = 0;
    ResolveUIShaderState(sh, blendMode, defaultAlphaRef, clamp, extraFlags);

    auto vsResult = shaderLoader->LoadVertexShader(sh, "main");
    auto psResult = shaderLoader->LoadPixelShader(sh, "main");

    if (!vsResult.handle || !psResult.handle)
    {
        vsResult = shaderLoader->LoadVertexShader("stub_notransform_t", "main");
        psResult = shaderLoader->LoadPixelShader("stub_default", "main");
    }

    destroy();
    m_baseTexture = texture;
    m_blendMode = blendMode;
    m_defaultAlphaRef = defaultAlphaRef;
    m_clamp = clamp;
    m_extraFlags = extraFlags;

    if (vsResult.handle && psResult.handle)
    {
        m_vsHandle = vsResult.handle;
        m_psHandle = psResult.handle;
        m_vsReflection = ShareReflection(vsResult.reflection);
        m_psReflection = ShareReflection(psResult.reflection);
    }
    else
    {
        Msg("! [fgUIShader] Failed to compile UI shader: %s (VS=%s, PS=%s)",
            sh,
            vsResult.handle ? "OK" : "FAILED",
            psResult.handle ? "OK" : "FAILED");
    }
}

u32 fgUIShader::GetBindlessIndex()
{
    nvrhi::ITexture* texture = LoadBaseTexture();
    if (texture && texture == m_bindlessTexture)
        return m_bindlessTextureIndex;

    ReleaseBindlessIndex();
    if (!texture || !GEnv.Backend)
        return UINT32_MAX;

    const u32 index = GEnv.Backend->RegisterBindlessTexture(texture);
    if (index == UINT32_MAX)
        return UINT32_MAX;

    m_bindlessTexture = texture;
    m_bindlessTextureIndex = index;
    return index;
}

void fgUIShader::ReleaseBindlessIndex()
{
    if (m_bindlessTextureIndex != UINT32_MAX && GEnv.Backend)
        GEnv.Backend->UnregisterBindlessTexture(m_bindlessTextureIndex);
    m_bindlessTextureIndex = UINT32_MAX;
    m_bindlessTexture = nullptr;
}

nvrhi::ITexture* fgUIShader::LoadBaseTexture()
{
    if (!m_baseTexture)
        return nullptr;
    if (!m_baseTexture->flags.bLoaded)
        m_baseTexture->Load();
    else if (resources::TextureManager* textures = resources::GetActiveTextureManager())
        textures->Touch(m_baseTexture->managed_handle());
    return m_baseTexture->surface_get_native();
}

void fgUIShader::destroy()
{
    ReleaseBindlessIndex();
    m_vsHandle = nullptr;
    m_psHandle = nullptr;
    m_vsReflection.reset();
    m_psReflection.reset();
    m_baseTexture.destroy();
    m_blendMode = UIBlendMode::AlphaBlend;
    m_defaultAlphaRef = 0;
    m_clamp = true;
    m_extraFlags = 0;
}

CTexture* fgUIShader::GetBaseTexture() const
{
    return m_baseTexture._get();
}

xrImTextureData fgUIShader::GetImGuiTextureId()
{
    const auto texture = GetBaseTexture();
    if (!texture)
        return {};

    return
    {
        texture->GetImTextureID(),
        {
            (float)texture->get_Width(),
            (float)texture->get_Height()
        }
    };
}

bool fgUIShader::GetBaseTextureResolution(Fvector2& res)
{
    res = { 1.0f, 1.0f };
    nvrhi::ITexture* texture = LoadBaseTexture();
    if (!texture)
        return false;

    const auto& desc = texture->getDesc();
    res = { float(desc.width), float(desc.height) };
    return true;
}
}
