#include "stdafx.h"
#include "fgFlareRender.h"
#include "r_FrameGraphRenderer.h"
#include "FrameGraph/ShaderLoader.h"

namespace xray::render::fg
{
void FGFlareRender::Copy(IFlareRender& _in)
{
    *this = *static_cast<FGFlareRender*>(&_in);
}

void FGFlareRender::CreateShader(LPCSTR sh_name, LPCSTR tex_name)
{
    if (!tex_name || !tex_name[0])
        return;

    m_shaderName = sh_name;
    m_textureName = tex_name;
    // FGLensFlareRender and FGThunderboltRender render flares with their own FrameGraph pipelines
    // (effects_world_textured / effects_flare) using m_textureName directly, so legacy R1-R4 flare
    // shader names (effects\sun, effects\moon, effects\flare) do not need separate shader compilation.
}

void FGFlareRender::DestroyShader()
{
    m_vsHandle = nullptr;
    m_psHandle = nullptr;
    m_shaderName = nullptr;
    m_textureName = nullptr;
}
}
