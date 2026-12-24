#pragma once

#include "Layers/xrRender/FBasicVisual.h"

namespace xray::render::RENDER_NAMESPACE
{
// A box of fog that the level brings in level.fog_vol. It hangs in its sector as all the visuals of the level do, the
// culling finds it there. CForward draws it.
class CFogVolume final : public dxRender_Visual
{
public:
    void Load(LPCSTR name, IReader* data, u32 flags) override;
};
} // namespace xray::render::RENDER_NAMESPACE
